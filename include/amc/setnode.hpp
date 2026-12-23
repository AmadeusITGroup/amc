#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

#include "config.hpp"
#include "type_traits.hpp"

namespace amc {

template <class T, class Compare, class Alloc, class VecType>
class FlatSet;

template <class T, std::uintmax_t N, class Compare, class Alloc, class SetType>
class SmallSet;

/// Declared in the inline namespace of the hash tables (see AMC_HASHTABLE_ABI_NAMESPACE in config.hpp): outside it,
/// this declaration would declare another class template. The node handles below do not depend on the layout of the
/// tables, and stay outside.
inline namespace AMC_HASHTABLE_ABI_NAMESPACE {
template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N, bool Flat>
class HashTable;
}  // namespace AMC_HASHTABLE_ABI_NAMESPACE

namespace set_details {

/// Result of the insertion of a node handle in a set, like the 'insert_return_type' of the standard sets.
template <class Iterator, class NodeType>
struct InsertReturnType {
  Iterator position;
  bool inserted;
  NodeType node;
};

/// Node handle of FlatSet, SmallSet, HashSet and SmallHashSet ('node_type'), owning at most one element extracted from
/// a set. Like the node handles of the standard sets, it only depends on the value and allocator types: nodes can be
/// moved between sets of different comparators, hash functions and underlying containers. It holds an allocator only
/// when it holds an element, so the allocator type does not need to be default constructible nor assignable
/// (std::pmr::polymorphic_allocator, for instance). Its element is built and destroyed with this allocator
/// (uses-allocator construction for std::pmr).
template <class T, class Alloc>
class NodeHandle {
 private:
  using AllocTraits = std::allocator_traits<Alloc>;

  /// The element of a node moves with the allocator of the node (equal to the one it was built with): like a move
  /// constructor, the construction is assumed not to throw if the move constructor of the element does not.
  static constexpr bool kNothrowMove = std::is_nothrow_move_constructible<T>::value;

 public:
  using value_type = T;
  using allocator_type = Alloc;

  NodeHandle() noexcept {}

  NodeHandle(const NodeHandle&) = delete;

  /// Like the standard node handles, a moved from node is empty.
  NodeHandle(NodeHandle&& o) noexcept(kNothrowMove) : _alloc(o._alloc) {
    if (_alloc) {
      moveFrom(o);
    }
  }

  NodeHandle& operator=(const NodeHandle&) = delete;

  /// Like the standard node handles, the allocator is replaced only if this node is empty or if the allocators
  /// propagate on move assignment (otherwise they should be equal). If the move of the element throws, this node is
  /// left empty and 'o' is unchanged.
  NodeHandle& operator=(NodeHandle&& o) noexcept(kNothrowMove) {
    if (this != &o) {
      if (o._alloc) {
        if (_alloc) {
          AllocTraits::destroy(*_alloc, std::addressof(_s.v));
          if constexpr (AllocTraits::propagate_on_container_move_assignment::value) {
            // copy constructed rather than assigned (only the move assignment must not throw): if the copy throws, this
            // node is left empty, not with an allocator and no element
            _alloc.reset();
            _alloc.emplace(*o._alloc);
          }
        } else {
          _alloc.emplace(*o._alloc);
        }
        moveFrom(o);
      } else {
        reset();
      }
    }
    return *this;
  }

  ~NodeHandle() { reset(); }

  bool empty() const noexcept { return !_alloc.has_value(); }

  explicit operator bool() const noexcept { return _alloc.has_value(); }

  /// The node must not be empty.
  allocator_type get_allocator() const { return *_alloc; }

  /// Like the standard node handles, the value of a const node can be modified. The node must not be empty.
  value_type& value() const { return _s.v; }

  /// Like the standard node handles, the allocators are exchanged only if one of the nodes is empty or if they
  /// propagate on swap (otherwise they should be equal).
  void swap(NodeHandle& o) noexcept(kNothrowMove && amc::is_nothrow_swappable<T>::value) {
    if (!o._alloc) {
      o = std::move(*this);
    } else if (!_alloc) {
      *this = std::move(o);
    } else {
      using std::swap;
      swap(_s.v, o._s.v);
      if constexpr (AllocTraits::propagate_on_container_swap::value) {
        swap(*_alloc, *o._alloc);
      }
    }
  }

  friend void swap(NodeHandle& lhs, NodeHandle& rhs) noexcept(noexcept(lhs.swap(rhs))) { lhs.swap(rhs); }

 private:
  template <class, class, class, class>
  friend class amc::FlatSet;

  template <class, std::uintmax_t, class, class, class>
  friend class amc::SmallSet;

  template <class, class, class, class, class, class, std::uintmax_t, bool>
  friend class amc::HashTable;

  /// Node holding 'v', extracted from a container of allocator 'alloc'.
  NodeHandle(value_type&& v, const Alloc& alloc) { emplace(alloc, std::move(v)); }

  struct InPlace {};

  /// Node filled by 'fill' (an extraction of a hash set): built in the object returned by 'extract', it is never
  /// moved, which would copy an element whose move may throw after the element left its table.
  template <class Fill>
  NodeHandle(InPlace, Fill&& fill) {
    std::forward<Fill>(fill)(*this);
  }

  /// Builds the element of this empty node from 'args' with (a copy of) 'alloc'. If this throws, the node stays empty.
  template <class... Args>
  void emplace(const Alloc& alloc, Args&&... args) {
    _alloc.emplace(alloc);
    construct(std::forward<Args>(args)...);
  }

  /// Builds the element with the allocator of this node, which is left empty if this throws: the 'construct' of the
  /// allocator may, whatever the constructor of the element (std::pmr allocates for a string of another resource).
  template <class... Args>
  void construct(Args&&... args) {
    AMC_TRY {
      AllocTraits::construct(*_alloc, std::addressof(_s.v), std::forward<Args>(args)...);
    } AMC_CATCH_ALL {
      _alloc.reset();
      AMC_RETHROW;
    }
  }

  /// Whether the element of a map (its allocator has a const key) may throw after the move of its key, then copied
  /// instead. 'Traits' is AllocTraits, dependent: MSVC would otherwise require the value_type which EmptyAlloc lacks.
  template <class U, class Traits>
  struct CopiesKey : std::false_type {};

  template <class Key, class M, class Traits>
  struct CopiesKey<std::pair<Key, M>, Traits>
      : std::bool_constant<!std::is_same<typename Traits::value_type, std::pair<Key, M>>::value &&
                           !std::is_nothrow_move_constructible<M>::value && std::is_copy_constructible<Key>::value> {};

  /// Moves the element of 'o' (left intact if it throws, for a map also if its key can be copied) into this node, which
  /// holds its allocator.
  void moveFrom(NodeHandle& o) noexcept(kNothrowMove) {
    if constexpr (CopiesKey<T, AllocTraits>::value) {
      construct(std::piecewise_construct, std::forward_as_tuple(std::as_const(o._s.v.first)),
                std::forward_as_tuple(std::move(o._s.v.second)));
    } else {
      construct(std::move(o._s.v));
    }
    o.reset();
  }

  void reset() noexcept {
    if (_alloc) {
      AllocTraits::destroy(*_alloc, std::addressof(_s.v));
      _alloc.reset();
    }
  }

  /// Implementation of 'insert(node_type&& nh)' of 'set', a FlatSet or a SmallSet.
  template <class Set>
  static typename Set::insert_return_type InsertInto(Set& set, NodeHandle&& nh) {
    using InsertReturnType = typename Set::insert_return_type;
    if (!nh) {
      return InsertReturnType{set.end(), false, NodeHandle()};
    }
    // the value is only moved from if it is inserted: it stays in 'nh' until the insertion succeeds or fails
    const auto ret = set.insert(std::move(nh._s.v));
    if (ret.second) {
      nh.reset();
      return InsertReturnType{ret.first, true, NodeHandle()};
    }
    return InsertReturnType{ret.first, false, std::move(nh)};
  }

  /// Implementation of 'insert(const_iterator hint, node_type&& nh)' of 'set', a FlatSet or a SmallSet.
  template <class Set>
  static typename Set::iterator InsertInto(Set& set, typename Set::const_iterator hint, NodeHandle&& nh) {
    if (!nh) {
      return set.end();
    }
    // the value is only moved from if it is inserted
    const auto oldSize = set.size();
    const typename Set::iterator it = set.insert(hint, std::move(nh._s.v));
    if (set.size() != oldSize) {
      nh.reset();
    }
    return it;
  }

  /// Storage of the element, alive if and only if the node holds an allocator.
  union Storage {
    Storage() noexcept {}

    Storage(const Storage&) = delete;
    Storage(Storage&&) noexcept = delete;
    Storage& operator=(const Storage&) = delete;
    Storage& operator=(Storage&&) noexcept = delete;

    ~Storage() {}

    T v;
  };

  /// Mutable, as the value of a const node can be modified (see 'value').
  mutable Storage _s;
  std::optional<Alloc> _alloc;
};

}  // namespace set_details
}  // namespace amc
