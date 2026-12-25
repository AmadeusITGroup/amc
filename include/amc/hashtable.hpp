#pragma once

#include "config.hpp"

#ifndef AMC_CXX17
#error "The amc hash containers (HashMap, HashSet, FlatHashMap, FlatHashSet, SmallHashMap, SmallHashSet) need C++17"
#endif

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef AMC_ASAN_ANNOTATIONS
#include <exception>
#endif
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#ifdef AMC_CXX23
#include <ranges>
#endif
#include <tuple>
#include <type_traits>
#include <utility>

#include "algorithm.hpp"
#include "hashtabledetails.hpp"
#include "istransparent.hpp"
#include "memory.hpp"
#include "setnode.hpp"
#include "type_traits.hpp"

namespace amc {

inline namespace AMC_HASHTABLE_ABI_NAMESPACE {

/**
 * Open addressing hash table implementing HashMap, HashSet (T = void), FlatHashMap, FlatHashSet, SmallHashMap and
 * SmallHashSet (see docs/containers.md and docs/compatibility.md).
 *
 * Uses a power-of-two array of 12-slot groups probed at triangular offsets (hash_details::NextGroup) with 8-bit
 * fingerprints and 4-bit overflow counters (no tombstones). 'Flat' selects storage layout:
 * - Dense (Flat = false): group buckets index elements stored in a dense array in allocation order (deterministic
 *   iteration, holes reused LIFO, index growth never moves elements). Up to N elements are stored inline.
 * - Flat (Flat = true): trivially relocatable elements live directly in index slots grouped into cache-line blocks.
 */
template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N,
          bool Flat = false>
class AMC_EMPTY_BASES HashTable
    : private hash_details::HashHolder<Hash>,
      private hash_details::KeyEqualHolder<KeyEqual>,
      private hash_details::AllocHolder<Alloc>,
      public hash_details::MappedType<T>,
      private hash_details::TableBase,
      private hash_details::TableSizing<SizeType>,
      private hash_details::TableTraits<Key, T, Hash, KeyEqual, Alloc, SizeType, N, Flat>::Dense {
 private:
  static_assert(!Flat || N == 0, "The flat storage has no inline elements (FlatHashMap and FlatHashSet)");
  static_assert(
      std::disjunction<std::bool_constant<!Flat>, hash_details::FlatElements<Key, T>>::value,
      "The elements of FlatHashMap and FlatHashSet must be trivially relocatable, aligned on at most 64 bytes");

  static constexpr bool kIsMap = !std::is_void<T>::value;

  using Traits = hash_details::TableTraits<Key, T, Hash, KeyEqual, Alloc, SizeType, N, Flat>;
  using Types = typename Traits::Types;
  /// Deferred templates so mapped types may remain incomplete until member functions are instantiated.
  template <class K = Key>
  using MutableT = typename hash_details::MutableOf<K, T>::type;
  template <class K = Key>
  static constexpr bool Relocatable() noexcept {
    return hash_details::ElementsRelocatable<K, T>::value;
  }
  using ValueType = typename Types::value_type;

  static constexpr bool kFlat = Traits::kFlat;
  static constexpr bool kCacheHash = Traits::kCacheHash;
  static constexpr bool kSaltsHash = hash_details::kSaltsHash<Hash, kFlat>;

  using SlotT = typename Traits::SlotT;
  using Dense = typename Traits::Dense;

  using HeapT = typename Dense::HeapT;
  using Group = hash_details::Group;
  using LaneMask = hash_details::LaneMask;
  using HashBase = hash_details::HashHolder<Hash>;
  using KeyEqualBase = hash_details::KeyEqualHolder<KeyEqual>;
  using AllocBase = hash_details::AllocHolder<Alloc>;
  using TableBase = hash_details::TableBase;
  using SizeBase = hash_details::TableSizing<SizeType>;
  using SizeBase::kBucketBytes;
  using SizeBase::kMaxPositions;
  using SizeBase::kNone;
  using SizeBase::MaxSizeFor;
  using SizeBase::NextCapacity;
  using SizeBase::PositionsOf;
  using typename SizeBase::FreePosition;
#ifdef AMC_ASAN_ANNOTATIONS
  using SizeBase::LinkOf;
  using SizeBase::SetLink;
#endif
  using HashedKey = hash_details::HashedKey<Key>;
  using Placement = hash_details::Placement<SlotT>;
  using AllocTraits = std::allocator_traits<Alloc>;
  using LineAlloc = typename AllocTraits::template rebind_alloc<hash_details::CacheLine>;
  using SlotAlloc = typename AllocTraits::template rebind_alloc<SlotT>;
  using SlotAllocTraits = std::allocator_traits<SlotAlloc>;

  static constexpr bool kIsTransparent = has_is_transparent<Hash>::value && has_is_transparent<KeyEqual>::value;

  template <class M>
  using EnableIfMap = std::enable_if_t<!std::is_void_v<M>, bool>;

  template <class M>
  using EnableIfSet = std::enable_if_t<std::is_void_v<M>, bool>;

  template <class K>
  using EnableIfTransparent = std::enable_if_t<kIsTransparent && !std::is_same_v<K, Key>, bool>;

#ifdef AMC_NONSTD_FEATURES
  using HashResult = std::decay_t<std::invoke_result_t<const Hash&, const Key&>>;
#endif

 public:
  using key_type = Key;
  using value_type = ValueType;
  using size_type = SizeType;
  using difference_type = std::ptrdiff_t;
  using hasher = Hash;
  using key_equal = KeyEqual;
  using allocator_type = Alloc;
  using reference = value_type&;
  using const_reference = const value_type&;
  using pointer = value_type*;
  using const_pointer = const value_type*;
  using iterator = hash_details::HashIterator<SlotT, value_type, kFlat, !kIsMap>;
  using const_iterator = hash_details::HashIterator<SlotT, value_type, kFlat, true>;
  using node_type = typename hash_details::NodeHandleOf<Key, T, Alloc>::type;
  using insert_return_type = set_details::InsertReturnType<iterator, node_type>;

 private:
  template <class K>
  using IsNotIterator = std::conjunction<std::negation<std::is_convertible<K, iterator>>,
                                         std::negation<std::is_convertible<K, const_iterator>>>;

  template <class K>
  using EnableIfTransparentErase = std::enable_if_t<
      std::conjunction_v<std::bool_constant<kIsTransparent && !std::is_same_v<K, Key>>, IsNotIterator<K>>, bool>;

  template <class K>
  using EnableIfTransparentInsert =
      std::enable_if_t<kIsTransparent && !std::is_same_v<hash_details::RemoveCvRefT<K>, Key>, bool>;

  template <class K>
  using EnableIfTransparentInsertNoIterator = std::enable_if_t<
      std::conjunction_v<std::bool_constant<kIsTransparent && !std::is_same_v<hash_details::RemoveCvRefT<K>, Key>>,
                         IsNotIterator<K&&>>,
      bool>;

 public:
  using trivially_relocatable =
      std::bool_constant<hash_details::TableRelocatable<Key, T, Hash, KeyEqual, Alloc, N>::value>;

  static_assert(std::is_same<typename Alloc::value_type, value_type>::value,
                "The value type of the allocator must be the value type of the hash table");

  static_assert(N < std::numeric_limits<SizeType>::max(), "The inline capacity must be smaller than the size type");

  static constexpr SizeType kInlineCapacity = static_cast<SizeType>(N);

  HashTable() noexcept(std::is_nothrow_default_constructible<Hash>::value &&
                       std::is_nothrow_default_constructible<KeyEqual>::value &&
                       std::is_nothrow_default_constructible<Alloc>::value)
      : HashTable(Alloc()) {}

  explicit HashTable(size_type bucketCount, const Hash& hash = Hash(), const KeyEqual& equal = KeyEqual(),
                     const Alloc& alloc = Alloc())
      : HashBase(hash), KeyEqualBase(equal), AllocBase(alloc) {
    if (bucketCount != 0) {
      rehash(bucketCount);
    }
  }

  HashTable(size_type bucketCount, const Alloc& alloc) : HashTable(bucketCount, Hash(), KeyEqual(), alloc) {}

  HashTable(size_type bucketCount, const Hash& hash, const Alloc& alloc)
      : HashTable(bucketCount, hash, KeyEqual(), alloc) {}

  explicit HashTable(const Alloc& alloc) noexcept(std::is_nothrow_default_constructible<Hash>::value &&
                                                  std::is_nothrow_default_constructible<KeyEqual>::value)
      : HashBase(), KeyEqualBase(), AllocBase(alloc) {}

  template <class InputIt, typename std::enable_if<hash_details::IsInputIterator<InputIt>::value, bool>::type = true>
  HashTable(InputIt first, InputIt last, size_type bucketCount = 0, const Hash& hash = Hash(),
            const KeyEqual& equal = KeyEqual(), const Alloc& alloc = Alloc())
      : HashTable(hash_details::kSizedIterator<InputIt> ? size_type{0} : bucketCount, hash, equal, alloc) {
    if constexpr (hash_details::kSizedIterator<InputIt>) {
      if (bucketCount != 0) {
        constructFromSized(first, last, hash_details::IteratorDistance(first, last), bucketCount);
        return;
      }
    }
    insert(first, last);
  }

  template <class InputIt, typename std::enable_if<hash_details::IsInputIterator<InputIt>::value, bool>::type = true>
  HashTable(InputIt first, InputIt last, size_type bucketCount, const Alloc& alloc)
      : HashTable(first, last, bucketCount, Hash(), KeyEqual(), alloc) {}

  template <class InputIt, typename std::enable_if<hash_details::IsInputIterator<InputIt>::value, bool>::type = true>
  HashTable(InputIt first, InputIt last, size_type bucketCount, const Hash& hash, const Alloc& alloc)
      : HashTable(first, last, bucketCount, hash, KeyEqual(), alloc) {}

  template <class InputIt, typename std::enable_if<hash_details::IsInputIterator<InputIt>::value, bool>::type = true>
  HashTable(InputIt first, InputIt last, const Alloc& alloc) : HashTable(first, last, 0, Hash(), KeyEqual(), alloc) {}

  HashTable(std::initializer_list<value_type> list, size_type bucketCount = 0, const Hash& hash = Hash(),
            const KeyEqual& equal = KeyEqual(), const Alloc& alloc = Alloc())
      : HashTable(list.begin(), list.end(), bucketCount, hash, equal, alloc) {}

  HashTable(std::initializer_list<value_type> list, size_type bucketCount, const Alloc& alloc)
      : HashTable(list, bucketCount, Hash(), KeyEqual(), alloc) {}

  HashTable(std::initializer_list<value_type> list, size_type bucketCount, const Hash& hash, const Alloc& alloc)
      : HashTable(list, bucketCount, hash, KeyEqual(), alloc) {}

  HashTable(std::initializer_list<value_type> list, const Alloc& alloc)
      : HashTable(list, 0, Hash(), KeyEqual(), alloc) {}

#if defined(AMC_CXX23) && defined(__cpp_lib_ranges_to_container)
  template <class R>
  HashTable(std::from_range_t, R&& rg, size_type bucketCount = 0, const Hash& hash = Hash(),
            const KeyEqual& equal = KeyEqual(), const Alloc& alloc = Alloc())
      : HashTable(std::ranges::sized_range<R> ? size_type{0} : bucketCount, hash, equal, alloc) {
    if constexpr (std::ranges::sized_range<R>) {
      if (bucketCount != 0) {
        const auto count = std::ranges::distance(rg);
        constructFromSized(std::ranges::begin(rg), std::ranges::end(rg), count, bucketCount);
        return;
      }
    }
    insert_range(std::forward<R>(rg));
  }

  template <class R>
  HashTable(std::from_range_t, R&& rg, size_type bucketCount, const Alloc& alloc)
      : HashTable(std::from_range, std::forward<R>(rg), bucketCount, Hash(), KeyEqual(), alloc) {}

  template <class R>
  HashTable(std::from_range_t, R&& rg, size_type bucketCount, const Hash& hash, const Alloc& alloc)
      : HashTable(std::from_range, std::forward<R>(rg), bucketCount, hash, KeyEqual(), alloc) {}

  template <class R>
  HashTable(std::from_range_t, R&& rg, const Alloc& alloc)
      : HashTable(std::from_range, std::forward<R>(rg), 0, Hash(), KeyEqual(), alloc) {}
#endif

  /// Copies the table preserving layout, compacting dense tables when holes exceed half the positions.
  HashTable(const HashTable& o) : HashTable(o, AllocTraits::select_on_container_copy_construction(o.alloc())) {}

  /// Out of line: inlined in a std::optional, GCC 13 warns that its members may be used uninitialized.
  AMC_HASHTABLE_NOINLINE HashTable(const HashTable& o, const Alloc& alloc) : HashTable(EmptyLike{}, o, alloc) {
    copyElementsFrom(o, [](const SlotT& s) -> const value_type& { return s.value(); });
  }

  /// Copies Hash and KeyEqual so the moved-from table stays usable.
  HashTable(HashTable&& o) noexcept(std::is_nothrow_copy_constructible<Hash>::value &&
                                    std::is_nothrow_copy_constructible<KeyEqual>::value &&
                                    hash_details::InlineMovesNothrow<Key, T, N>::value)
      : HashBase(o.hashFn()), KeyEqualBase(o.keyEq()), AllocBase(o.alloc()), _maxLoad(o._maxLoad), _salt(0) {
    stealOrMoveFrom(o);
    AMC_HASHTABLE_CHECKS(takeReservationFrom(o));
  }

  HashTable(HashTable&& o, const Alloc& alloc) : HashTable(EmptyLike{}, o, alloc) {
    if (AllocatorsEqual(this->alloc(), o.alloc())) {
      stealOrMoveFrom(o);
      AMC_HASHTABLE_CHECKS(takeReservationFrom(o));
    } else if constexpr (!AllocTraits::is_always_equal::value) {
      moveElementsFrom(o);
    }
  }

  HashTable& operator=(const HashTable& o) {
    if (this != &o) {
      copyAssign(o);
    }
    return *this;
  }

  HashTable& operator=(HashTable&& o) noexcept(
      (AllocTraits::propagate_on_container_move_assignment::value || AllocTraits::is_always_equal::value) &&
      std::is_nothrow_copy_constructible<Hash>::value && std::is_nothrow_copy_assignable<Hash>::value &&
      std::is_nothrow_copy_constructible<KeyEqual>::value && std::is_nothrow_copy_assignable<KeyEqual>::value &&
      hash_details::InlineMovesNothrow<Key, T, N>::value) {
    if (this != &o) {
      moveAssign(o);
    }
    return *this;
  }

  ~HashTable() { destroyAndDeallocate(); }

  /// Changes nothing if it throws. Keeps the buckets and the capacity.
  HashTable& operator=(std::initializer_list<value_type> list) {
    if (list.size() == 0 || insertsNothrowInRoom(list.size())) {
      clear();
      insert(list.begin(), list.end());
    } else {
      assignAside(list);
    }
    return *this;
  }

  [[nodiscard]] allocator_type get_allocator() const { return this->alloc(); }

  [[nodiscard]] hasher hash_function() const { return this->hashFn(); }

  [[nodiscard]] key_equal key_eq() const { return this->keyEq(); }

  // Iterators

  [[nodiscard]] iterator begin() noexcept { return static_cast<const HashTable&>(*this).begin().toMutable(); }

  [[nodiscard]] const_iterator begin() const noexcept {
    if (_size == 0) {
      return end();
    }
    if constexpr (kFlat) {
      const Group* pGroup = _pGroups;
      const SlotT* pRow = heap().pSlots;

      LaneMask full = pGroup->matchFull();
      while (full == 0) {
        ++pGroup;
        pRow += kLanes;
        full = pGroup->matchFull();
      }
      const unsigned int lane = hash_details::FirstLane(full);
      return const_iterator(typename const_iterator::Access{}, pRow + lane, pGroup->bytes + lane, full);
    } else {
      if (isSmall()) {
        const_iterator it(typename const_iterator::Access{}, elems(), aliveBytes());
        if (*it._pByte != hash_details::kAliveByte) {
          ++it;
        }
        return it;
      }

      const SizeType first = heap().first;
      return const_iterator(typename const_iterator::Access{}, elems() + first, storageAliveBytes() + first);
    }
  }

  [[nodiscard]] const_iterator cbegin() const noexcept { return begin(); }

  [[nodiscard]] iterator end() noexcept { return static_cast<const HashTable&>(*this).end().toMutable(); }

  [[nodiscard]] const_iterator end() const noexcept {
    if constexpr (kFlat) {
      return const_iterator(typename const_iterator::Access{}, nullptr, _pGroups[groupCount()].bytes);
    } else {
      return const_iterator(typename const_iterator::Access{}, nullptr, nullptr);
    }
  }

  [[nodiscard]] const_iterator cend() const noexcept { return end(); }

  // Capacity

  [[nodiscard]] bool empty() const noexcept { return _size == 0; }
  [[nodiscard]] size_type size() const noexcept { return _size; }

  [[nodiscard]] size_type max_size() const noexcept { return std::max(indexedMaxSize(), kInlineCapacity); }

  // Modifiers

  AMC_HASHTABLE_NOINLINE void clear() noexcept {
    if (_size == 0 && (!hasIndex() || heap().maxSize == MaxSizeFor(groupCount(), _maxLoad))) {
      return;
    }
    bool cleared = false;
    if constexpr (kClearsByElement) {
      cleared = hasIndex() && clearElementByElement();
    }
    if (!cleared) {
      destroyElements();
      AMC_ASAN_ANNOTATE(poisonStorage());  // clearElementByElement poisons each slot it removes
      if (hasIndex()) {
        // Preserves the flat sentinel group past groupCount() and restores maxSize after any lost decrements.
        std::memset(_pGroups, 0, groupCount() * (kFlat ? sizeof(Group) : kBucketBytes));
        heap().maxSize = MaxSizeFor(groupCount(), _maxLoad);
      }
    }
    if constexpr (!kFlat) {
      // past the early return, the table has elements or an index, hence its array
      assert(elems() != nullptr);
      if (!cleared) {  // clearElementByElement resets them itself
        std::uint8_t* pAlive = aliveBytes();
        pAlive[0] = hash_details::kEndByte;
        std::memset(pAlive + 1U, 0, static_cast<std::size_t>(this->_end));
      }
      if (!isSmall()) {
        heap().first = 0;
      }
      this->_end = 0;
      this->_freeHead = kNone;
    }
    _size = 0;
  }

  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert(const value_type& v) { return insertValue(v); }
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert(value_type&& v) { return insertValue(std::move(v)); }

  template <class P,
            typename std::enable_if<kIsMap && std::is_constructible<value_type, P&&>::value, bool>::type = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert(P&& v) {
    return emplace(std::forward<P>(v));
  }

  AMC_HASHTABLE_INLINE iterator insert(const_iterator, const value_type& v) { return insert(v).first; }
  AMC_HASHTABLE_INLINE iterator insert(const_iterator, value_type&& v) { return insert(std::move(v)).first; }

  template <class P,
            typename std::enable_if<kIsMap && std::is_constructible<value_type, P&&>::value, bool>::type = true>
  AMC_HASHTABLE_INLINE iterator insert(const_iterator, P&& v) {
    return emplace(std::forward<P>(v)).first;
  }

  template <class K, class M = T, EnableIfSet<M> = true, EnableIfTransparentInsert<K> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert(K&& k) {
    return insertKeyFrom(std::forward<K>(k));
  }

  template <class K, class M = T, EnableIfSet<M> = true, EnableIfTransparentInsertNoIterator<K> = true>
  AMC_HASHTABLE_INLINE iterator insert(const_iterator, K&& k) {
    return insertKeyFrom(std::forward<K>(k)).first;
  }

  template <class InputIt, typename std::enable_if<hash_details::IsInputIterator<InputIt>::value, bool>::type = true>
  void insert(InputIt first, InputIt last) {
    if constexpr (hash_details::kUnwrapsToPointer<InputIt>) {
      const auto count = last - first;
      const auto pFirst = hash_details::FirstAddress(first, count);
      insert(pFirst, pFirst + count);
    } else {
      if constexpr (hash_details::kSizedIterator<InputIt>) {
        if (!hasIndex()) {
          insertEstimating(first, last, hash_details::IteratorDistance(first, last));
          return;
        }
      }
      if constexpr (hash_details::IsFlatTableIterator<InputIt>::value) {
        reserveForFlatRange(first, last);
      }
      insertEach(first, last, std::numeric_limits<std::uintmax_t>::max());
    }
  }

  void insert(std::initializer_list<value_type> list) { insert(list.begin(), list.end()); }

  insert_return_type insert(node_type&& nh) {
    if (nh.empty()) {
      return insert_return_type{end(), false, node_type()};
    }
    const std::pair<iterator, bool> ret = insertNode(nh);
    if (ret.second) {
      return insert_return_type{ret.first, true, node_type()};
    }
    return insert_return_type{ret.first, false, std::move(nh)};
  }

  iterator insert(const_iterator, node_type&& nh) { return nh.empty() ? end() : insertNode(nh).first; }

#ifdef AMC_CXX23
  template <class R>
  void insert_range(R&& rg) {
    if constexpr (std::ranges::sized_range<R> && hash_details::kUnwrapsToPointer<std::ranges::iterator_t<R>>) {
      const auto count = std::ranges::distance(rg);
      const auto pFirst = hash_details::FirstAddress(std::ranges::begin(rg), count);
      insert(pFirst, pFirst + count);
    } else {
      if constexpr (std::ranges::sized_range<R>) {
        if (!hasIndex()) {
          const auto count = std::ranges::distance(rg);
          insertEstimating(std::ranges::begin(rg), std::ranges::end(rg), count);
          return;
        }
      }
      auto first = std::ranges::begin(rg);
      auto last = std::ranges::end(rg);
      if constexpr (hash_details::IsFlatTableIterator<decltype(first)>::value &&
                    std::is_same<decltype(first), decltype(last)>::value) {
        reserveForFlatRange(first, last);
      }
      insertEach(std::move(first), std::move(last), std::numeric_limits<std::uintmax_t>::max());
    }
  }
#endif

  /// Avoids constructing the element when the key is passed directly; otherwise builds aside before lookup.
  template <class... Args>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> emplace(Args&&... args) {
    if constexpr (kIsMap && hash_details::IsKeyAndMapped<Key, Args...>::value) {
      return tryEmplace(std::forward<Args>(args)...);
    } else if constexpr (kIsMap && sizeof...(Args) == 1 &&
                         std::conjunction<hash_details::IsPairWithKeyArg<Key, Args>...>::value) {
      return insertValue(std::forward<Args>(args)...);
    } else if constexpr (!kIsMap && hash_details::IsSingleKey<Key, Args...>::value) {
      return insertValue(std::forward<Args>(args)...);
    } else {
      return emplaceGeneral(std::forward<Args>(args)...);
    }
  }

  template <class... Args>
  AMC_HASHTABLE_INLINE iterator emplace_hint(const_iterator, Args&&... args) {
    return emplace(std::forward<Args>(args)...).first;
  }

  // Map only modifiers

  template <class... Args, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> try_emplace(const key_type& k, Args&&... args) {
    return tryEmplace(k, std::forward<Args>(args)...);
  }

  template <class... Args, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> try_emplace(key_type&& k, Args&&... args) {
    return tryEmplace(std::move(k), std::forward<Args>(args)...);
  }

  template <class... Args, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE iterator try_emplace(const_iterator, const key_type& k, Args&&... args) {
    return tryEmplace(k, std::forward<Args>(args)...).first;
  }

  template <class... Args, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE iterator try_emplace(const_iterator, key_type&& k, Args&&... args) {
    return tryEmplace(std::move(k), std::forward<Args>(args)...).first;
  }

  template <class K, class... Args, class M = T, EnableIfMap<M> = true, EnableIfTransparentInsertNoIterator<K> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> try_emplace(K&& k, Args&&... args) {
    return tryEmplaceFrom(std::forward<K>(k), std::forward<Args>(args)...);
  }

  template <class K, class... Args, class M = T, EnableIfMap<M> = true, EnableIfTransparentInsert<K> = true>
  AMC_HASHTABLE_INLINE iterator try_emplace(const_iterator, K&& k, Args&&... args) {
    return tryEmplaceFrom(std::forward<K>(k), std::forward<Args>(args)...).first;
  }

#ifdef AMC_NONSTD_FEATURES
  /// try_emplace using a precomputed hash_function()(k) (checked by assert in debug builds).
  template <class... Args, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> try_emplace_hashed(HashResult hash, const key_type& k,
                                                                    Args&&... args) {
    return tryEmplaceHashed(hash, k, std::forward<Args>(args)...);
  }

  template <class... Args, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> try_emplace_hashed(HashResult hash, key_type&& k, Args&&... args) {
    return tryEmplaceHashed(hash, std::move(k), std::forward<Args>(args)...);
  }
#endif

  template <class Obj, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert_or_assign(const key_type& k, Obj&& obj) {
    return insertOrAssign(k, std::forward<Obj>(obj));
  }

  template <class Obj, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert_or_assign(key_type&& k, Obj&& obj) {
    return insertOrAssign(std::move(k), std::forward<Obj>(obj));
  }

  template <class Obj, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE iterator insert_or_assign(const_iterator, const key_type& k, Obj&& obj) {
    return insertOrAssign(k, std::forward<Obj>(obj)).first;
  }

  template <class Obj, class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE iterator insert_or_assign(const_iterator, key_type&& k, Obj&& obj) {
    return insertOrAssign(std::move(k), std::forward<Obj>(obj)).first;
  }

  template <class K, class Obj, class M = T, EnableIfMap<M> = true, EnableIfTransparentInsert<K> = true>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insert_or_assign(K&& k, Obj&& obj) {
    return insertOrAssignFrom(std::forward<K>(k), std::forward<Obj>(obj));
  }

  template <class K, class Obj, class M = T, EnableIfMap<M> = true, EnableIfTransparentInsert<K> = true>
  AMC_HASHTABLE_INLINE iterator insert_or_assign(const_iterator, K&& k, Obj&& obj) {
    return insertOrAssignFrom(std::forward<K>(k), std::forward<Obj>(obj)).first;
  }

  /// erase(it) is forced inline with Clang for flat storage only (see AMC_HASHTABLE_CLANG_INLINE) to avoid out-of-line
  /// calls in erase-while-iterating loops, while forcing it on dense storage hurts erase(find(k)). Both share
  /// eraseIterator.
  template <bool kForFlat = kFlat, std::enable_if_t<kForFlat, bool> = true>
  AMC_HASHTABLE_CLANG_INLINE iterator erase(const_iterator pos) {
    return eraseIterator(pos);
  }

  template <bool kForFlat = kFlat, std::enable_if_t<!kForFlat, bool> = true>
  iterator erase(const_iterator pos) {
    return eraseIterator(pos);
  }

  template <class M = T, bool kForFlat = kFlat, EnableIfMap<M> = true, std::enable_if_t<kForFlat, bool> = true>
  AMC_HASHTABLE_CLANG_INLINE iterator erase(iterator pos) {
    return eraseIterator(const_iterator(pos));
  }

  template <class M = T, bool kForFlat = kFlat, EnableIfMap<M> = true, std::enable_if_t<!kForFlat, bool> = true>
  iterator erase(iterator pos) {
    return eraseIterator(const_iterator(pos));
  }

  iterator erase(const_iterator first, const_iterator last) {
    if (first == last) {
      return last.toMutable();
    }
    if constexpr (kFlat) {
      return eraseFlatRange(first, last);
    } else {
      return eraseDenseRange(first, last);
    }
  }

  AMC_HASHTABLE_INLINE size_type erase(const key_type& k) { return eraseKey(k); }

  template <class K, EnableIfTransparentErase<K> = true>
  AMC_HASHTABLE_INLINE size_type erase(const K& k) {
    return eraseKey(k);
  }

  void swap(HashTable& o) noexcept(amc::is_nothrow_swappable<Hash>::value &&
                                   amc::is_nothrow_swappable<KeyEqual>::value &&
                                   hash_details::InlineMovesNothrow<Key, T, N>::value) {
    if (this == &o) {
      return;
    }
    using std::swap;
    if constexpr (amc::is_nothrow_swappable<Hash>::value && amc::is_nothrow_swappable<KeyEqual>::value) {
      swap(this->hashFn(), o.hashFn());
      swap(this->keyEq(), o.keyEq());
    } else {
      AMC_TRY {
        swap(this->hashFn(), o.hashFn());
        swap(this->keyEq(), o.keyEq());
      } AMC_CATCH_ALL {
        // Destroy without lookup (clear() could rehash with mismatched hashers on sparse indexes).
        destroyBothAndReset(o);
        AMC_RETHROW;
      }
    }
    if constexpr (!AllocTraits::propagate_on_container_swap::value) {
      assert(AllocatorsEqual(this->alloc(), o.alloc()));
    }
    swap(_maxLoad, o._maxLoad);
    AMC_HASHTABLE_CHECKS(swap(_reserved, o._reserved));
    if constexpr (N == 0) {
      swapAllocators(o);
      swapStorage(o);
    } else {
      swapWithInline(o);
    }
  }

  /// The node is built directly in the returned object (guaranteed copy elision, avoiding NRVO or conditional-operator
  /// moves): moving it would move or copy its element after it left the table, and lose it if that throws.
  [[nodiscard]] node_type extract(const_iterator pos) {
    return node_type(typename node_type::InPlace{},
                     [&](node_type& nh) { extractTo(nh, const_cast<SlotT*>(pos._pSlot), pos._pByte); });
  }

  [[nodiscard]] node_type extract(const key_type& k) { return extractKey(k); }

  template <class K, EnableIfTransparentErase<K> = true>
  [[nodiscard]] node_type extract(const K& k) {
    return extractKey(k);
  }

  /// Moves elements of 'source' whose keys are absent from this table, handling self-contained sources (recursive
  /// mapped types) and salt sharing so flat-to-flat pours do not cluster.
  template <class H2, class E2, class S2, std::uintmax_t N2, bool F2>
  void merge(HashTable<Key, T, H2, E2, Alloc, S2, N2, F2>& source) {
    using Source = HashTable<Key, T, H2, E2, Alloc, S2, N2, F2>;
    if (static_cast<const void*>(&source) == static_cast<const void*>(this)) {
      return;
    }

    AMC_HASHTABLE_CHECKS(const KeptReservation kept(*this));
    AMC_HASHTABLE_CHECKS(bool checksPending = slotHolding(&source) == nullptr);
    Source* pSrc = &source;
    bool tookSalt = false;
    if (const SlotT* pHolder = slotHolding(pSrc)) {
      pSrc = growForHeldSource(source, pHolder);
    } else {
      if constexpr (std::is_same<Source, HashTable>::value && MovesAtOnce<>::value) {
        if (mergesAtOnce(source)) {
          moveElementsFrom(source);
          if constexpr (kSaltsHash) {
            // as below: the source must not keep the same salt
            source._salt = hash_details::SaltAfterMove(source._salt);
          }
          return;
        }
      }
      if constexpr (std::is_same<E2, KeyEqual>::value && std::is_empty<KeyEqual>::value) {
        if (_size == 0 && !source.empty() && std::uintmax_t{source.size()} <= std::uintmax_t{max_size()}) {
          reserve(static_cast<size_type>(source.size()));
          // Adopt source's salt when at least as large so writes follow home-group order and dense merges reuse hashes.
          if constexpr (kSaltsHash && Source::kSaltsHash && std::is_same<H2, Hash>::value &&
                        std::is_empty<Hash>::value) {
            if (source.hasIndex() && hasIndex() && groupCount() >= source.groupCount()) {
              _salt = source._salt;
              tookSalt = true;
            }
          }
        }
      }
      if constexpr (kSaltsHash && Source::kSaltsHash && F2 && std::is_same<H2, Hash>::value) {
        // Same salt: the source comes in home-group order, and would pile up here if this table grew during the merge.
        if (!tookSalt && _salt == source._salt && hasIndex() && source.hasIndex()) {
          const std::uintmax_t mergedSize = sizeToGrowBefore(source.begin(), source.size());
          if (mergedSize != 0) {
            regrowIndex(std::max(GroupCountFor(mergedSize, _maxLoad), groupCount()));
          }
        }
      }
    }
    AMC_HASHTABLE_CHECKS(if (!checksPending) { _reserved = std::numeric_limits<SizeType>::max(); });
    if constexpr (std::is_nothrow_invocable<const Hash&, const Key&>::value) {
      // same salt and flat storages: the accesses are already sequential
      const bool sequential =
          kFlat && F2 && std::is_same<H2, Hash>::value && std::is_empty<Hash>::value && _salt == source._salt;
      if (!sequential && pSrc == &source && hasIndex() &&
          groupCount() >= (kFlat ? kSearchLookAheadMinGroups : kMergeLookAheadMinGroups)) {
        mergeElements<true>(source AMC_HASHTABLE_CHECKS(, checksPending));
      } else {
        mergeElements<false>(*pSrc AMC_HASHTABLE_CHECKS(, checksPending));
      }
    } else {
      mergeElements<false>(*pSrc AMC_HASHTABLE_CHECKS(, checksPending));
    }
    if (tookSalt) {
      // this table was empty, with the same key equality: all the elements of the source moved
      assert(source.empty());
      // Give the emptied source a fresh salt so refilling and merging it again does not share salts.
      source._salt = hash_details::SaltAfterMove(source._salt);
    }
  }

  template <class H2, class E2, class S2, std::uintmax_t N2, bool F2>
  void merge(HashTable<Key, T, H2, E2, Alloc, S2, N2, F2>&& source) {
    merge(source);
  }

  // Lookup

  template <class M = T, EnableIfMap<M> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE M& at(const key_type& key) {
    return FoundMapped(findSlot(key));
  }

  template <class M = T, EnableIfMap<M> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE const M& at(const key_type& key) const {
    return FoundMapped(findSlot(key));
  }

  template <class K, class M = T, EnableIfMap<M> = true, EnableIfTransparent<K> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE M& at(const K& k) {
    return FoundMapped(findSlot(k));
  }

  template <class K, class M = T, EnableIfMap<M> = true, EnableIfTransparent<K> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE const M& at(const K& k) const {
    return FoundMapped(findSlot(k));
  }

  template <class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE M& operator[](const key_type& key) {
    return findOrInsert(key, std::piecewise_construct, std::forward_as_tuple(key), std::forward_as_tuple())
        .first->value()
        .second;
  }

  template <class M = T, EnableIfMap<M> = true>
  AMC_HASHTABLE_INLINE M& operator[](key_type&& key) {
    return findOrInsert(key, std::piecewise_construct, std::forward_as_tuple(std::move(key)), std::forward_as_tuple())
        .first->value()
        .second;
  }

  template <class K, class M = T, EnableIfMap<M> = true, EnableIfTransparentInsert<K> = true>
  AMC_HASHTABLE_INLINE M& operator[](K&& k) {
    if constexpr (hash_details::ChecksBuiltKey<Key, Hash, K>()) {
      return tryEmplaceFrom(std::forward<K>(k)).first->second;
    } else {
      return findOrInsert(k, std::piecewise_construct, std::forward_as_tuple(std::forward<K>(k)),
                          std::forward_as_tuple())
          .first->value()
          .second;
    }
  }

  [[nodiscard]] AMC_HASHTABLE_INLINE size_type count(const key_type& k) const {
    return findSlot(k) == nullptr ? 0U : 1U;
  }

  template <class K, EnableIfTransparent<K> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE size_type count(const K& k) const {
    return findSlot(k) == nullptr ? 0U : 1U;
  }

  [[nodiscard]] AMC_HASHTABLE_INLINE iterator find(const key_type& k) { return findIterator(k); }

  [[nodiscard]] AMC_HASHTABLE_INLINE const_iterator find(const key_type& k) const {
    return const_cast<HashTable&>(*this).findIterator(k);
  }

  template <class K, EnableIfTransparent<K> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE iterator find(const K& k) {
    return findIterator(k);
  }

  template <class K, EnableIfTransparent<K> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE const_iterator find(const K& k) const {
    return const_cast<HashTable&>(*this).findIterator(k);
  }

  [[nodiscard]] AMC_HASHTABLE_INLINE bool contains(const key_type& k) const { return findSlot(k) != nullptr; }

  template <class K, EnableIfTransparent<K> = true>
  [[nodiscard]] AMC_HASHTABLE_INLINE bool contains(const K& k) const {
    return findSlot(k) != nullptr;
  }

  [[nodiscard]] std::pair<iterator, iterator> equal_range(const key_type& k) { return equalRange(k); }
  [[nodiscard]] std::pair<const_iterator, const_iterator> equal_range(const key_type& k) const { return equalRange(k); }

  template <class K, EnableIfTransparent<K> = true>
  [[nodiscard]] std::pair<iterator, iterator> equal_range(const K& k) {
    return equalRange(k);
  }

  template <class K, EnableIfTransparent<K> = true>
  [[nodiscard]] std::pair<const_iterator, const_iterator> equal_range(const K& k) const {
    return equalRange(k);
  }

#ifdef AMC_NONSTD_FEATURES
  /// Prefetches the home bucket (dense) or group header and preferred slot block (flat) for 'k'.
  AMC_HASHTABLE_PREFETCH_INLINE void prefetch(const key_type& k) const {
    if (hasIndex()) {
      prefetchHome(hashOf(k));
    }
  }

  template <class K, EnableIfTransparent<K> = true>
  AMC_HASHTABLE_PREFETCH_INLINE void prefetch(const K& k) const {
    if (hasIndex()) {
      prefetchHome(hashOf(k));
    }
  }

  AMC_HASHTABLE_PREFETCH_INLINE void prefetch_hashed(HashResult hash) const noexcept {
    if (hasIndex()) {
      prefetchHome(hash_details::MixHash<Hash, kFlat>(hash, spreadSalt()));
    }
  }

  /// Second stage of a two-stage dense lookup: prefetches the element slot of the first matching fingerprint.
  AMC_HASHTABLE_PREFETCH_INLINE void prefetch_slot([[maybe_unused]] const key_type& k) const {
    if constexpr (!kFlat) {
      if (hasIndex()) {
        prefetchSlot(hashOf(k));
      }
    }
  }

  template <class K, EnableIfTransparent<K> = true>
  AMC_HASHTABLE_PREFETCH_INLINE void prefetch_slot([[maybe_unused]] const K& k) const {
    if constexpr (!kFlat) {
      if (hasIndex()) {
        prefetchSlot(hashOf(k));
      }
    }
  }

  AMC_HASHTABLE_PREFETCH_INLINE void prefetch_slot_hashed([[maybe_unused]] HashResult hash) const noexcept {
    if constexpr (!kFlat) {
      if (hasIndex()) {
        prefetchSlot(hash_details::MixHash<Hash, kFlat>(hash, spreadSalt()));
      }
    }
  }

  /// Precomputed-hash lookup and erasure variants (hash == hash_function()(k), asserted in debug builds).
  [[nodiscard]] AMC_HASHTABLE_INLINE iterator find_hashed(HashResult hash, const key_type& k) {
    return findIterator(hashedKey(hash, k));
  }

  [[nodiscard]] AMC_HASHTABLE_INLINE const_iterator find_hashed(HashResult hash, const key_type& k) const {
    return const_cast<HashTable&>(*this).findIterator(hashedKey(hash, k));
  }

  [[nodiscard]] AMC_HASHTABLE_INLINE bool contains_hashed(HashResult hash, const key_type& k) const {
    return findSlot(hashedKey(hash, k)) != nullptr;
  }

  AMC_HASHTABLE_INLINE size_type erase_hashed(HashResult hash, const key_type& k) {
    return eraseKey(hashedKey(hash, k));
  }
#endif

  // Bucket interface (no local iterators)

  [[nodiscard]] size_type bucket_count() const noexcept {
    return hasIndex() ? static_cast<size_type>(groupCount() * kLanes) : size_type{0};
  }

  [[nodiscard]] size_type max_bucket_count() const noexcept { return static_cast<size_type>(kMaxGroupCount * kLanes); }

  // Hash policy

  [[nodiscard]] float load_factor() const noexcept {
    const size_type nbBuckets = bucket_count();
    return nbBuckets == 0 ? 0.0F : static_cast<float>(_size) / static_cast<float>(nbBuckets);
  }

  [[nodiscard]] float max_load_factor() const noexcept {
    return static_cast<float>(_maxLoad) / static_cast<float>(kLoadUnit);
  }

  /// Clamped to [1/16, 7/8] and rounded down to 1/65536; grows the index immediately if needed.
  void max_load_factor(float ml) {
    AMC_HASHTABLE_CHECKS(const ClampedReservation clamped(*this));
    const std::uint16_t oldMaxLoad = _maxLoad;
    _maxLoad = MaxLoadOf(ml);
    if (hasIndex()) {
      const SizeType oldMaxSize = heap().maxSize;
      // Preserve any threshold reduction from saturated-counter lost decrements.
      const SizeType oldFullMaxSize = MaxSizeFor(groupCount(), oldMaxLoad);
      const SizeType nbLost =
          oldFullMaxSize > oldMaxSize ? static_cast<SizeType>(oldFullMaxSize - oldMaxSize) : SizeType{0};
      const SizeType fullMaxSize = MaxSizeFor(groupCount(), _maxLoad);
      heap().maxSize = fullMaxSize > nbLost ? static_cast<SizeType>(fullMaxSize - nbLost) : SizeType{0};
      if (fullMaxSize < _size) {
        AMC_TRY {
          regrowIndex(GroupCountFor(_size, _maxLoad));
        } AMC_CATCH_ALL {
          _maxLoad = oldMaxLoad;
          heap().maxSize = oldMaxSize;
          AMC_RETHROW;
        }
      }
    }
  }

  void rehash(size_type count) {
    AMC_HASHTABLE_CHECKS(const ClampedReservation clamped(*this));
    if (count == 0 && _size <= kInlineCapacity) {
      releaseHeap();
      return;
    }
    const std::size_t nbGroups = GroupCountForBuckets(_size, count, _maxLoad, kMaxGroupCount);
    if (!hasIndex() || nbGroups != groupCount() || heap().maxSize != MaxSizeFor(groupCount(), _maxLoad)) {
      if (isSmall()) {
        drawSmallSalt();
      }
      regrowIndex(nbGroups);
    }
  }

  AMC_HASHTABLE_NOINLINE void reserve(size_type count) {
    if (isSmall()) {
      if (count > kInlineCapacity) {
        drawSmallSalt();
        regrowIndex(GroupCountFor(count, _maxLoad), count);
      }
      AMC_HASHTABLE_CHECKS(_reserved = std::max(_reserved, count));
      return;
    }

    if (count == 0) {
      return;
    }

    // Rebuild at the same size too when lost decrements lowered maxSize below 'count'.
    const bool newIndex = !hasIndex() || heap().maxSize < count;
    const std::size_t nbGroups = newIndex ? std::max(GroupCountFor(std::max(count, _size), _maxLoad), groupCount()) : 0;
    if constexpr (kFlat) {
      if (newIndex) {
        rehashFlat(nbGroups);
      }
    } else {
      SizeType newCap = 0;
      if (heap().cap < count) {
        // at least doubles if elements move, so that repeated small reservations stay linear
        newCap = this->_end == 0 ? count : std::max(count, NextCapacity(heap().cap));
      }
      if (newIndex || newCap != 0) {
        growDenseTo(nbGroups, newCap);
      }
    }
    // after the growth: a reservation which throws reserves nothing
    AMC_HASHTABLE_CHECKS(_reserved = std::max(_reserved, count));
  }

#ifdef AMC_NONSTD_FEATURES
  [[nodiscard]] size_type capacity() const noexcept {
    if constexpr (kFlat) {
      return std::max(heap().maxSize, _size);
    } else {
      return hasIndex() ? std::max(std::min(heap().maxSize, heap().cap), _size) : kInlineCapacity;
    }
  }

  void shrink_to_fit() { shrinkToFit(); }
#endif

  [[nodiscard]] bool operator==(const HashTable& o) const {
    if (_size != o._size) {
      return false;
    }
    if (_size == 0) {
      return true;
    }
    if constexpr (kFlat) {
      if constexpr (std::is_nothrow_invocable<const Hash&, const Key&>::value) {
        if (_salt != o._salt && o.groupCount() >= kSearchLookAheadMinGroups) {
          return flatEqualsAhead(o);
        }
      }
      return forEachFlatSlot([&o](const SlotT* pElem, const std::uint8_t*) {
        const SlotT* pSlot = o.findSlot(KeyOf(*pElem));
        return pSlot != nullptr && hash_details::EqualsFound<KeyEqual, Key, T>(pElem->value(), pSlot->value());
      });
    } else {
      if (_size == this->_end && _size == o._end) {
        // No holes: a copy has the same positions. Compare without lookups up to the first different key.
        const SlotT* pElem = elems();
        const SlotT* pOther = o.elems();
        const SlotT* const pEnd = pElem + _size;
        for (; pElem != pEnd && o.keyEq()(KeyOf(*pElem), KeyOf(*pOther)); ++pElem, ++pOther) {
          if (!hash_details::EqualsFound<KeyEqual, Key, T>(pElem->value(), pOther->value())) {
            return false;
          }
        }
        if (pElem == pEnd) {
          return true;
        }
      }
      if constexpr (kCacheHash && std::is_empty<Hash>::value) {
        if (hasIndex() && o.hasIndex() && _salt == o._salt) {
          if (AMC_UNLIKELY(o.groupCount() >= kSearchLookAheadMinGroups)) {
            return denseEqualsAhead<true>(o);
          }
          // Same stateless hash function and salt: the stored hashes are the ones of 'o'.
          if (_size == this->_end) {
            for (const SlotT *pElem = elems(), *const pEnd = pElem + _size; pElem != pEnd; ++pElem) {
              if (!o.denseEqualElem(pElem, pElem->hash)) {
                return false;
              }
            }
            return true;
          }
          for (const_iterator it = begin(), last = end(); it != last; ++it) {
            if (!o.denseEqualElem(it._pSlot, it._pSlot->hash)) {
              return false;
            }
          }
          return true;
        }
      }
      if constexpr (std::is_nothrow_invocable<const Hash&, const Key&>::value) {
        if (AMC_UNLIKELY(o.hasIndex() &&
                         o.groupCount() >= (kCacheHash ? kSearchLookAheadMinGroups : kMergeLookAheadMinGroups))) {
          return denseEqualsAhead<false>(o);
        }
      }
      if (_size == this->_end) {
        // No holes: the alive bytes are not read.
        for (const SlotT *pElem = elems(), *const pEnd = pElem + _size; pElem != pEnd; ++pElem) {
          const SlotT* pSlot = o.findSlot(KeyOf(*pElem));
          if (pSlot == nullptr || !hash_details::EqualsFound<KeyEqual, Key, T>(pElem->value(), pSlot->value())) {
            return false;
          }
        }
        return true;
      }
      for (const value_type& v : *this) {
        const SlotT* pSlot = o.findSlot(Types::KeyOf(v));
        if (pSlot == nullptr || !hash_details::EqualsFound<KeyEqual, Key, T>(v, pSlot->value())) {
          return false;
        }
      }
      return true;
    }
  }

  [[nodiscard]] bool operator!=(const HashTable& o) const { return !(*this == o); }

  template <class Pred>
  friend size_type erase_if(HashTable& c, Pred pred) {
    const SizeType oldSize = c._size;
    if constexpr (kFlat) {
      c.eraseFlatIf(pred);
    } else {
      c.eraseDenseIf(pred);
    }
    return static_cast<size_type>(oldSize - c._size);
  }

 private:
  template <class, class, class, class, class, class, std::uintmax_t, bool>
  friend class HashTable;

  friend struct hash_details::TestAccess;

  static constexpr std::size_t kGroupStride = kFlat ? sizeof(Group) : kBucketBytes;

  /// Size of a flat slot. Not of a dense one, whose mapped type may be incomplete here.
  static constexpr std::size_t kFlatSlotSize = sizeof(std::conditional_t<Flat, SlotT, char>);

  static constexpr std::size_t kMaxGroupCount =
      Flat ? SizeBase::MaxFlatGroupCount(kFlatSlotSize) : SizeBase::kDenseMaxGroupCount;

  /// Number of groups up to which an insertion quadruples the index instead of doubling it (see GrowthGroupCountFor).
  /// Never for flat slots of more than 16 bytes, to bound the memory of the small indexes which hold them.
  static constexpr std::size_t kQuadrupledGroups = kFlatSlotSize <= 16U ? kMaxQuadrupledGroups : 0;

  /// Flat storage splits the 12 lanes into blocks of 4/2/1 slots so a hash prefers one cache-line block; dense uses 1.
  static constexpr unsigned int kBlockLanes = !Flat                  ? static_cast<unsigned int>(kLanes)
                                              : kFlatSlotSize <= 16U ? 4U
                                              : kFlatSlotSize <= 32U ? 2U
                                                                     : 1U;
  static constexpr unsigned int kNbBlocks = static_cast<unsigned int>(kLanes) / kBlockLanes;

  struct EmptyLike {};

  /// Empty table with the functions and the maximum load factor of 'o'. If a constructor delegating to it throws, the
  /// destructor cleans up.
  HashTable(EmptyLike, const HashTable& o, const Alloc& alloc)
      : HashBase(o.hashFn()), KeyEqualBase(o.keyEq()), AllocBase(alloc), _maxLoad(o._maxLoad), _salt(0) {}

  /// An element built out of the table, destroyed unless constructElement relocated it.
  struct Aside : hash_details::NonCopyable {
    template <class... Args>
    explicit Aside(HashTable& t, Args&&... args) : table(t) {
      t.constructElement(slot, std::forward<Args>(args)...);
    }

    ~Aside() {
      if (!relocated) {
        table.destroyElement(slot);
      }
    }

    HashTable& table;
    SlotT slot;
    bool relocated = false;
  };

  /// Deallocates a temporary index unless released.
  struct IndexGuard : hash_details::NonCopyable {
    IndexGuard(HashTable& t, Group* p, std::size_t n) noexcept : table(t), pGroups(p), nbGroups(n) {}

    ~IndexGuard() {
      if (pGroups != nullptr) {
        table.deallocateIndex(pGroups, nbGroups);
      }
    }

    Group* release() noexcept { return std::exchange(pGroups, nullptr); }

    HashTable& table;
    Group* pGroups;
    std::size_t nbGroups;
  };

  static Group* NoIndex() noexcept {
    if constexpr (N == 0) {
      return const_cast<Group*>(hash_details::kEmptyIndex.groups);
    } else {
      return nullptr;
    }
  }

  static std::size_t GroupCountFor(std::uintmax_t n, std::uint16_t mlf) {
    return TableBase::GroupCountFor(n, mlf, kMaxGroupCount);
  }

  static std::size_t GrowthGroupCountFor(std::uintmax_t n, std::uint16_t mlf) {
    return TableBase::GroupCountFor(n, mlf, kMaxGroupCount, kQuadrupledGroups);
  }

  static std::size_t IndexBytes(std::size_t nbGroups) noexcept {
    if constexpr (kFlat) {
      return SlotsOffset(nbGroups) + nbGroups * kLanes * sizeof(SlotT);
    } else {
      return nbGroups * kBucketBytes;
    }
  }

  static std::size_t IndexLines(std::size_t nbGroups) noexcept { return (IndexBytes(nbGroups) + 63U) / 64U; }

  static const Key& KeyOf(const SlotT& s) noexcept { return Types::KeyOf(s.value()); }

  // State

  Hash& hashFn() noexcept { return HashBase::get(); }
  const Hash& hashFn() const noexcept { return HashBase::get(); }

  KeyEqual& keyEq() noexcept { return KeyEqualBase::get(); }
  const KeyEqual& keyEq() const noexcept { return KeyEqualBase::get(); }

  Alloc& alloc() noexcept { return AllocBase::get(); }
  const Alloc& alloc() const noexcept { return AllocBase::get(); }

  HeapT& heap() noexcept { return this->_h; }
  const HeapT& heap() const noexcept { return this->_h; }

  /// True once an index is allocated (avoids comparing against kEmptyIndex across shared-library boundaries).
  bool hasIndex() const noexcept {
    if constexpr (N == 0) {
      return heap().pSlots != nullptr;
    } else {
      return _pGroups != nullptr;
    }
  }

  bool isSmall() const noexcept {
    if constexpr (N == 0) {
      return false;
    } else {
      return _pGroups == nullptr;
    }
  }

  std::size_t groupCount() const noexcept { return std::size_t{heap().mask} + 1U; }

  /// Maximum element count of an indexed table (smaller than max_size() when kInlineCapacity exceeds it).
  size_type indexedMaxSize() const noexcept {
    size_type maxSize = MaxSizeFor(kMaxGroupCount, _maxLoad);
    if constexpr (!kFlat) {
      maxSize = std::min(maxSize, kMaxPositions);
    }
    return maxSize;
  }

  SlotT* elems() const noexcept {
    if constexpr (N > 0) {
      if (isSmall()) {
        return reinterpret_cast<SlotT*>(const_cast<std::byte*>(this->_in.slots));
      }
    }
    return heap().pSlots;
  }

  std::uint8_t* aliveBytes() const noexcept { return elems() == nullptr ? nullptr : storageAliveBytes(); }

  /// aliveBytes() without its test of a missing storage, for a table holding one (inline or on the heap).
  std::uint8_t* storageAliveBytes() const noexcept {
    if constexpr (N > 0) {
      if (isSmall()) {
        return const_cast<std::uint8_t*>(this->_in.alive);
      }
    }
    return AliveOf(heap().pSlots, heap().cap);
  }

  void startHeapStorage(const HeapT& h) noexcept {
    if constexpr (N > 0) {
      AMC_ASAN_ANNOTATE(unpoisonInline(N));
      ::new (static_cast<void*>(std::addressof(heap()))) HeapT(h);
    } else {
      heap() = h;
    }
  }

  void startInlineStorage() noexcept {
    if constexpr (N > 0) {
      ::new (static_cast<void*>(std::addressof(this->_in))) typename Dense::InlineT();
      AMC_ASAN_ANNOTATE(poisonInline());
    }
  }

  /// The position of the first dense element from 'pos' on, or the end.
  AMC_HASHTABLE_INLINE static SizeType NextElement(const std::uint8_t* pAlive, SizeType pos) noexcept {
    return AMC_LIKELY(pAlive[pos] != 0) ? pos : static_cast<SizeType>(pos + hash_details::SkipHoles(pAlive + pos));
  }

  Group& groupAt(std::size_t g) const noexcept { return GroupAt<kGroupStride>(_pGroups, g); }

  static std::uint8_t FingerprintOf(std::uint64_t h) noexcept { return hash_details::FingerprintOf<kFlat>(h); }

  SizeType* positionsOf(std::size_t g) const noexcept { return SizeBase::PositionsOf(_pGroups, g); }

  /// The dense position beside the fingerprint at 'pByte'.
  static SizeType& PositionAt(std::uint8_t* pByte) noexcept {
    return SizeBase::PositionsOf(GroupOf(pByte))[LaneOf(pByte)];
  }

  SlotT* slotAt(std::size_t g, std::size_t lane) const noexcept {
    if constexpr (kFlat) {
      return heap().pSlots + g * kLanes + lane;
    } else {
      return elems() + positionsOf(g)[lane];
    }
  }

  /// The flat slot of the fingerprint at 'pByte'.
  SlotT* flatSlotAt(const std::uint8_t* pByte) const noexcept {
    const auto offset = static_cast<std::size_t>(pByte - reinterpret_cast<const std::uint8_t*>(_pGroups));
    return slotAt(offset / sizeof(Group), offset % sizeof(Group));
  }

  const std::uint8_t* occupancyByteOf(const SlotT* pSlot) const noexcept {
    if constexpr (kFlat) {
      const auto idx = static_cast<std::size_t>(pSlot - heap().pSlots);
      return reinterpret_cast<const std::uint8_t*>(_pGroups) + (idx / kLanes) * sizeof(Group) + idx % kLanes;
    } else {
      return aliveBytes() + (pSlot - elems());
    }
  }

  iterator iteratorTo(SlotT* pSlot) noexcept {
    return iterator(typename iterator::Access{}, pSlot, occupancyByteOf(pSlot));
  }

  iterator iteratorOrEnd(SlotT* pSlot) noexcept { return pSlot == nullptr ? end() : iteratorTo(pSlot); }

  // Lookup

  /// A template, for the explicit instantiations of the sets.
  template <class S>
  AMC_HASHTABLE_INLINE static auto& FoundMapped(S* pSlot) {
    if (pSlot == nullptr) {
      hash_details::ThrowKeyNotFound();
    }
    return pSlot->value().second;
  }

  template <class K>
  std::uint64_t hashOf(const K& key) const {
    return hash_details::MixHash<Hash, kFlat>(this->hashFn()(key), spreadSalt());
  }

  constexpr std::uint64_t spreadSalt() const noexcept {
    if constexpr (kSaltsHash) {
      return hash_details::SpreadSalt(_salt);
    } else {
      return 0;
    }
  }

  /// Hashes with a pre-hoisted spreadSalt() so byte writes in loops cannot force reloading _salt.
  template <class K>
  std::uint64_t hashWith(const K& key, std::uint64_t spread) const {
    return hash_details::MixHash<Hash, kFlat>(this->hashFn()(key), spread);
  }

  AMC_HASHTABLE_INLINE std::uint64_t denseHashOf(const SlotT& s, [[maybe_unused]] std::uint64_t spread) const {
    if constexpr (kCacheHash) {
      return s.hash;
    } else {
      return hashWith(KeyOf(s), spread);
    }
  }

  /// Salt drawn at construction (SmallHashMap/SmallHashSet draw theirs on first transition to an index).
  static std::uint16_t NewSalt() noexcept {
    return (kSaltsHash && N == 0) ? hash_details::NextSalt() : std::uint16_t{0};
  }

  /// Lazily draws the salt for SmallHashMap/SmallHashSet on first transition to an index.
  void drawSmallSalt() noexcept {
    if constexpr (kSaltsHash) {
      drawSmallSaltSlow();
    }
  }

  AMC_HASHTABLE_NOINLINE void drawSmallSaltSlow() noexcept {
    if (_salt == 0) {
      _salt = hash_details::NextSalt();
    }
  }

  std::uint64_t hashOf(const HashedKey& k) const noexcept { return k.hash; }

  template <class K>
  AMC_HASHTABLE_NOINLINE std::uint64_t firstIndexHash(KeyParam<K> key) {
    drawSmallSalt();
    return hashOf(key);
  }

  bool keyMatches(const SlotT& s, const HashedKey& k, std::uint64_t h) const { return keyMatches(s, k.key, h); }

  SlotT* findInline(const HashedKey& k) const { return findInline(k.key); }

#ifdef AMC_NONSTD_FEATURES
  HashedKey hashedKey(HashResult hash, const key_type& k) const {
    assert(hash == this->hashFn()(k) &&
           "find_hashed, contains_hashed, erase_hashed: 'hash' is not the hash of the key");
    return HashedKey{k, hash_details::MixHash<Hash, kFlat>(hash, spreadSalt())};
  }
#endif

  static std::size_t BlockOf(std::uint64_t h) noexcept { return TableBase::BlockOf<kNbBlocks>(h); }

  template <class K>
  bool keyMatches(const SlotT& s, const K& key, [[maybe_unused]] std::uint64_t h) const {
    if constexpr (kCacheHash) {
      return s.hash == h && this->keyEq()(key, KeyOf(s));
    } else {
      return this->keyEq()(key, KeyOf(s));
    }
  }

  AMC_HASHTABLE_PREFETCH_INLINE static void PrefetchHomeWith(const Group* pGroups, [[maybe_unused]] const SlotT* pSlots,
                                                             std::size_t mask, std::uint64_t h) noexcept {
    const std::size_t g = static_cast<std::size_t>(h) & mask;
    AMC_PREFETCH(reinterpret_cast<const char*>(&GroupAt<kGroupStride>(pGroups, g)));
    if constexpr (kFlat) {
      AMC_PREFETCH(reinterpret_cast<const char*>(pSlots + g * kLanes + BlockOf(h) * kBlockLanes));
    }
  }

  AMC_HASHTABLE_PREFETCH_INLINE void prefetchHome(std::uint64_t h) const noexcept {
    PrefetchHomeWith(_pGroups, heap().pSlots, heap().mask, h);
  }

  AMC_HASHTABLE_PREFETCH_INLINE void prefetchSlot([[maybe_unused]] std::uint64_t h) const noexcept {
    if constexpr (!kFlat) {
      const std::size_t g = static_cast<std::size_t>(h) & heap().mask;
      const LaneMask m = groupAt(g).template matchTopByte<false>(hash_details::TopByteOf(h));
      if (hash_details::AnyLane(m)) {
        AMC_PREFETCH(reinterpret_cast<const char*>(elems() + *hash_details::AtFirstLane(positionsOf(g), m)));
      }
    }
  }

  /// Prefetches the preferred flat slot cache line alongside the home-group check on large tables.
  AMC_HASHTABLE_PREFETCH_INLINE void prefetchFor([[maybe_unused]] SlotT* pSlots, [[maybe_unused]] std::size_t g,
                                                 [[maybe_unused]] std::uint64_t h,
                                                 [[maybe_unused]] std::size_t mask) const noexcept {
    if constexpr (kFlat) {
      if (AMC_UNLIKELY(mask >= kPrefetchMinGroups)) {
        AMC_PREFETCH(reinterpret_cast<const char*>(pSlots + g * kLanes + BlockOf(h) * kBlockLanes));
      }
    }
  }

  /// The slot of 'key' among the lanes 'm' of the group of number 'g' matching its fingerprint, or null. Leaves in 'm'
  /// the lanes from the one of the slot.
  template <class K>
  AMC_HASHTABLE_INLINE SlotT* findInGroup(SlotT* pSlots, [[maybe_unused]] const Group& group,
                                          [[maybe_unused]] std::size_t g, LaneMask& m, const K& key,
                                          std::uint64_t h) const {
    if (hash_details::AnyLane(m)) {
      if constexpr (kFlat) {
        pSlots += g * kLanes;
#if defined(__GNUC__) && !defined(__clang__) && !defined(AMC_HASHTABLE_ASAN)
        __asm__("" : "+r"(pSlots));  // GCC would add it after the lane, which delays the slot
#endif
      }
      do {
        SlotT* pSlot;
        if constexpr (kFlat) {
          pSlot = hash_details::AtFirstLane(pSlots, m);
        } else {
          pSlot = pSlots + *hash_details::AtFirstLane(PositionsOf(group), m);
        }
        const bool matches = keyMatches(*pSlot, key, h);
        if (kFlat ? AMC_LIKELY(matches) : matches) {
          return pSlot;
        }
        m = hash_details::NextLanes(m);
      } while (hash_details::AnyLane(m));
    }
    return nullptr;
  }

  /// The fingerprint byte at the first lane of 'm', or the occupancy byte of its dense element.
  template <bool kDenseOccupancy>
  std::uint8_t* byteAtFirstLane(Group& group, LaneMask m) const noexcept {
    if constexpr (kDenseOccupancy) {
      return storageAliveBytes() + *hash_details::AtFirstLane(PositionsOf(group), m);
    } else {
      return group.bytes + hash_details::FirstLaneIndex(m);
    }
  }

  /// Returns the slot and the fingerprint byte of 'key' in an indexed table, null if absent. kPrefetched: the caller
  /// has prefetched the home group and slots (prefetchHome). kOccupancy: a dense table returns the occupancy byte of
  /// the element instead (findIterator).
  template <bool kPrefetched = false, bool kOccupancy = false, class K>
  AMC_HASHTABLE_INLINE std::pair<SlotT*, std::uint8_t*> findInIndex(const K& key, std::uint64_t h) const {
    constexpr bool kDenseOccupancy = kOccupancy && !kFlat;
    const std::size_t mask = heap().mask;
    const std::size_t g = static_cast<std::size_t>(h) & mask;
    SlotT* const pSlots = heap().pSlots;

    if constexpr (!kPrefetched) {
      prefetchFor(pSlots, g, h, mask);
    }

    const std::uint8_t topByte = hash_details::TopByteOf(h);
    Group& group = groupAt(g);
    LaneMask m = group.matchTopByte<kFlat>(topByte);
    if (SlotT* const pSlot = findInGroup(pSlots, group, g, m, key, h)) {
      return {pSlot, byteAtFirstLane<kDenseOccupancy>(group, m)};
    }

    if (HomeCounter(group, topByte) == 0) {
      return {nullptr, nullptr};
    }

    if constexpr (kInlineFindPastHome) {
      return findPastHome<kDenseOccupancy>(key, h, g, topByte);
    } else if constexpr (kDenseOccupancy) {
      // a single out-of-line instantiation per key type, which returns the fingerprint byte
      const std::pair<SlotT*, std::uint8_t*> found = findPastHomeOutOfLine<K>(key, h, g, topByte);
      return {found.first, found.first != nullptr ? storageAliveBytes() + PositionAt(found.second) : nullptr};
    } else {
      return findPastHomeOutOfLine<K>(key, h, g, topByte);
    }
  }

  AMC_HASHTABLE_INLINE static unsigned int HomeCounter(const Group& group, std::uint8_t topByte) noexcept {
    if constexpr (kFlat) {
      return group.counter(topByte);
    } else {
      return group.counterFromMemory(topByte);
    }
  }

  /// Inline overflow probing only for small value-passed keys to avoid code bloat on larger key types.
  static constexpr bool kInlinePastHome = !std::is_reference<KeyParam<Key>>::value;
#if defined(__clang__)
  /// Keep past-home probing out of line for unsalted dense tables under Clang to avoid register spills in caller
  /// lookup loops; inlining remains faster for flat and salted dense tables.
  static constexpr bool kInlineFindPastHome = (kFlat || kSaltsHash) && kInlinePastHome;
#else
  static constexpr bool kInlineFindPastHome = kInlinePastHome;
#endif

  template <class K>
  AMC_HASHTABLE_NOINLINE std::pair<SlotT*, std::uint8_t*> findPastHomeOutOfLine(KeyParam<K> key, std::uint64_t h,
                                                                                std::size_t g,
                                                                                std::uint8_t topByte) const {
    return findPastHome(key, h, g, topByte);
  }

  /// Probes past home group 'g' until a zero overflow counter or all groups are visited (saturated counters).
  /// kDenseOccupancy: as for findInIndex.
  template <bool kDenseOccupancy = false, class K>
  std::pair<SlotT*, std::uint8_t*> findPastHome(const K& key, std::uint64_t h, std::size_t g,
                                                std::uint8_t topByte) const {
    assert(heap().mask != 0 && "an overflow is only counted in an index of 2 groups at least");
    AMC_ASSUME(heap().mask != 0);
    SlotT* const pSlots = heap().pSlots;
    for (std::size_t nbVisited = 1; nbVisited <= heap().mask; ++nbVisited) {
      g = hash_details::NextGroup(g, nbVisited, heap().mask);
      Group& group = groupAt(g);
      LaneMask m = group.matchTopByte<kFlat>(topByte);
      if (SlotT* const pSlot = findInGroup(pSlots, group, g, m, key, h)) {
        return {pSlot, byteAtFirstLane<kDenseOccupancy>(group, m)};
      }
      if (group.counter(topByte) == 0) {
        break;
      }
    }
    return {nullptr, nullptr};
  }

  /// True when the lookups compare every inline element, without an early exit, so that the position of a hit costs no
  /// misprediction: scalar keys compared with operator==.
  template <class K>
  static constexpr bool kBranchlessInline = std::is_scalar<Key>::value && std::is_scalar<K>::value &&
                                            hash_details::ComparesWithEqualityOperator<KeyEqual, Key>::value &&
                                            hash_details::KeyEqualNothrow<KeyEqual, Key>();

  /// Position of 'key' among the inline elements of a table without holes, or _end (kBranchlessInline).
  template <class K>
  AMC_HASHTABLE_INLINE SizeType branchlessInlinePos(const K& key) const {
    const SlotT* const pSlots = elems();
    const SizeType end = this->_end;
    SizeType found = end;
    // Clang would vectorize the loop, then branch on whether its vector part matched, and read slots just written with
    // 16-byte loads
#if defined(__clang__)
#pragma clang loop vectorize(disable) interleave(disable)
#endif
    for (SizeType pos = 0; pos < end; ++pos) {
      found = this->keyEq()(key, KeyOf(pSlots[pos])) ? pos : found;
    }
    return found;
  }

  template <class K>
  AMC_HASHTABLE_INLINE SlotT* findInline(const K& key) const {
    SlotT* const pSlots = elems();
    const SizeType end = this->_end;
    // without holes, every position before the end holds an element. No AMC_LIKELY: Clang would take the loop with
    // holes as cold, and call the key comparison there instead of inlining it (std::string)
    if (this->_freeHead == kNone) {
      assert(_size == end);
      for (SizeType pos = 0; pos < end; ++pos) {
        if (this->keyEq()(key, KeyOf(pSlots[pos]))) {
          return pSlots + pos;
        }
      }
      return nullptr;
    }
    const std::uint8_t* const pAlive = aliveBytes();
    for (SizeType pos = 0; pos < end; ++pos) {
      if (pAlive[pos] != 0 && this->keyEq()(key, KeyOf(pSlots[pos]))) {
        return pSlots + pos;
      }
    }
    return nullptr;
  }

  /// Slot equality lets callers fold != end() to _pSlot != nullptr and leaves _pByte dead when the iterator is only
  /// dereferenced or compared.
  template <class K>
  AMC_HASHTABLE_INLINE iterator findIterator(const K& key) {
    if constexpr (N > 0) {
      if (isSmall()) {
        if constexpr (kBranchlessInline<K>) {
          if (this->_freeHead == kNone) {
            // selects instead of iteratorOrEnd: find(k) != end() stays without a branch on the outcome
            const SizeType pos = branchlessInlinePos(key);
            const bool found = pos != this->_end;
            return iterator(typename iterator::Access{}, found ? elems() + pos : nullptr,
                            found ? storageAliveBytes() + pos : nullptr);
          }
        }
        return iteratorOrEnd(findInline(key));
      }
    }
    const std::pair<SlotT*, std::uint8_t*> found = findInIndex<false, true>(key, hashOf(key));
    return found.first == nullptr ? end() : iterator(typename iterator::Access{}, found.first, found.second);
  }

  template <class K>
  AMC_HASHTABLE_INLINE SlotT* findSlot(const K& key) const {
    if constexpr (N > 0) {
      if (isSmall()) {
        if constexpr (kBranchlessInline<K>) {
          if (this->_freeHead == kNone) {
            const SizeType pos = branchlessInlinePos(key);
            return pos != this->_end ? elems() + pos : nullptr;
          }
        }
        return findInline(key);
      }
    }
    return findInIndex(key, hashOf(key)).first;
  }

  template <class K>
  AMC_HASHTABLE_INLINE std::pair<SlotT*, std::uint64_t> findWithHash(const K& key) const {
    if constexpr (N > 0) {
      if (isSmall()) {
        return {findInline(key), 0};
      }
    }
    const std::uint64_t h = hashOf(key);
    return {findInIndex(key, h).first, h};
  }

  template <class K>
  std::pair<iterator, iterator> equalRange(const K& key) {
    SlotT* pSlot = findSlot(key);
    if (pSlot == nullptr) {
      return {end(), end()};
    }
    iterator it = iteratorTo(pSlot);
    iterator next = it;
    return {it, ++next};
  }

  template <class K>
  std::pair<const_iterator, const_iterator> equalRange(const K& key) const {
    const std::pair<iterator, iterator> range = const_cast<HashTable&>(*this).equalRange(key);
    return {range.first, range.second};
  }

  // Elements

  template <class... Args>
  void constructElement(SlotT& s, Args&&... args) {
    AllocTraits::construct(this->alloc(), std::addressof(s.e.mut), std::forward<Args>(args)...);
  }

  void constructElement(SlotT& s, Aside& aside) {
    relocateElement(s, aside.slot);
    aside.relocated = true;
  }

  /// Whether relocateElement cannot throw.
  static constexpr bool RelocatesNothrow() noexcept {
    return Relocatable() ||
           (hash_details::ConstructsInPlace<Alloc>::value && std::is_nothrow_move_constructible<MutableT<>>::value);
  }

  /// Whether the constructor called by constructElement cannot throw.
  template <class... Args>
  static constexpr bool BuildsNothrow() noexcept {
    if constexpr (std::is_same<void(Args...), void(Aside&)>::value) {
      return RelocatesNothrow();
    } else {
      return std::is_nothrow_constructible<MutableT<>, Args...>::value;
    }
  }

  void destroyElement(SlotT& s) noexcept { AllocTraits::destroy(this->alloc(), std::addressof(s.e.mut)); }

  /// Moves 'src' into 'dst', copying it (or only its key, see MovesWithKeyCopy) if its move may throw.
  template <class SourceSlot>
  void constructMoved(SlotT& dst, SourceSlot& src) {
    if constexpr (hash_details::MovesWithKeyCopy<Key, T>::value) {
      constructElement(dst, std::piecewise_construct, std::forward_as_tuple(std::as_const(src.e.mut.first)),
                       std::forward_as_tuple(std::move(src.e.mut.second)));
    } else {
      constructElement(dst, std::move_if_noexcept(src.e.mut));
    }
  }

  /// Reverts constructMoved.
  template <class SourceSlot>
  void undoMove(SlotT& dst, [[maybe_unused]] SourceSlot& src) noexcept {
    if constexpr (hash_details::MovesWithKeyCopy<Key, T>::value) {
      T* const pMapped = std::addressof(src.e.mut.second);
      pMapped->~T();
      ::new (static_cast<void*>(pMapped)) T(std::move(dst.e.mut.second));
    }
    destroyElement(dst);
  }

  /// Relocates the element from 'src' to empty slot 'dst' (preserving cached hash), leaving 'src' empty.
  void relocateElement(SlotT& dst, SlotT& src) {
    if constexpr (Relocatable()) {
      AMC_RELOCATE_DISJOINT_BYTES(static_cast<void*>(std::addressof(dst.e)),
                                  static_cast<const void*>(std::addressof(src.e)), sizeof(src.e));
      AMC_ASAN_ANNOTATE(hash_details::ReannotateElements(std::addressof(dst), &hash_details::kEndByte, 1U));
    } else {
      constructMoved(dst, src);
      destroyElement(src);
    }
    if constexpr (kCacheHash) {
      dst.hash = src.hash;
    }
  }

  /// Visits every occupied flat slot group by group while fn(pSlot, pByte) returns true; safe if fn erases pSlot.
  template <class Fn>
  bool forEachFlatSlot(Fn fn) const {
    if (_size != 0) {
      // Hoisted: erasures inside fn write index bytes that may alias table members.
      const Group* pGroup = _pGroups;
      const Group* const pLast = pGroup + groupCount();
      SlotT* pRow = heap().pSlots;
      for (; pGroup != pLast; ++pGroup, pRow += kLanes) {
        for (LaneMask full = pGroup->matchFull(); full != 0; full &= full - 1U) {
          const unsigned int lane = hash_details::FirstLane(full);
          if (!fn(pRow + lane, pGroup->bytes + lane)) {
            return false;
          }
        }
      }
    }
    return true;
  }

  /// Flat operator== with home-group look-ahead into a large table with a different salt.
  AMC_HASHTABLE_NOINLINE bool flatEqualsAhead(const HashTable& o) const {
    hash_details::LookAheadRing<const SlotT*> ring;
    const std::uint64_t spread = o.spreadSalt();
    const auto equalIn = [&o](const SlotT* pElem, std::uint64_t h) {
      const SlotT* pSlot = o.template findInIndex<true>(HashedKey{KeyOf(*pElem), h}, h).first;
      return pSlot != nullptr && hash_details::EqualsFound<KeyEqual, Key, T>(pElem->value(), pSlot->value());
    };
    const bool allEqual = forEachFlatSlot([&](const SlotT* pElem, const std::uint8_t*) {
      const std::uint64_t h = o.hashWith(KeyOf(*pElem), spread);
      o.prefetchHome(h);
      return ring.push(pElem, h, equalIn);
    });
    return allEqual && ring.drain(equalIn);
  }

  AMC_HASHTABLE_INLINE bool denseEqualElem(const SlotT* pElem, std::uint64_t h) const {
    const SlotT* pSlot = findInIndex(HashedKey{KeyOf(*pElem), h}, h).first;
    return pSlot != nullptr && hash_details::EqualsFound<KeyEqual, Key, T>(pElem->value(), pSlot->value());
  }

  AMC_HASHTABLE_NOINLINE bool denseEqualElemOutOfLine(const SlotT* pElem, std::uint64_t h) const {
    return denseEqualElem(pElem, h);
  }

  /// Dense operator== with two-stage look-ahead (prefetch home bucket, then matching element slot).
  template <bool kReuseHash>
  AMC_HASHTABLE_NOINLINE bool denseEqualsAhead(const HashTable& o) const {
    constexpr std::size_t kRing = 2U * kIndexLookAhead;
    const SlotT* pElems[kRing];
    std::uint64_t hashes[kRing] = {};  // read before they are written, to prefetch only

    const auto equalAt = [&](std::size_t k) AMC_HASHTABLE_INLINE_LAMBDA {
      if constexpr (kInlinePastHome) {
        return o.denseEqualElem(pElems[k], hashes[k]);
      } else {
        return o.denseEqualElemOutOfLine(pElems[k], hashes[k]);
      }
    };

    [[maybe_unused]] const std::uint64_t spread = o.spreadSalt();
    std::size_t w = 0;
    for (const_iterator it = begin(), last = end(); it != last; ++it, ++w) {
      const std::size_t k = w & (kRing - 1U);
      if (w >= kRing && !equalAt(k)) {
        return false;
      }
      pElems[k] = it._pSlot;
      if constexpr (kReuseHash) {
        hashes[k] = it._pSlot->hash;
      } else {
        hashes[k] = o.hashWith(KeyOf(*it._pSlot), spread);
      }
      o.prefetchHome(hashes[k]);
      o.prefetchSlot(hashes[k ^ kIndexLookAhead]);
    }
    for (std::size_t r = w - std::min(w, kRing); r != w; ++r) {
      const std::size_t k = r & (kRing - 1U);
      o.prefetchSlot(hashes[k ^ kIndexLookAhead]);
      if (!equalAt(k)) {
        return false;
      }
    }
    return true;
  }

  void destroyElements() noexcept {
    if constexpr (!std::is_trivially_destructible<MutableT<>>::value) {
      if constexpr (kFlat) {
        forEachFlatSlot([this](SlotT* pSlot, const std::uint8_t*) noexcept {
          destroyElement(*pSlot);
          return true;
        });
      } else if (_size != 0) {
        for (const_iterator it = begin(), last = end(); it != last; ++it) {
          destroyElement(*const_cast<SlotT*>(it._pSlot));
        }
      }
    }
  }

  // Index

  /// Tables whose single group (its header and kLanes slots) exceeds the bytes an index can address
  /// (kMaxGroupCount == 0, see MaxFlatGroupCount) cannot allocate one. Tested at compile time so a runtime check in
  /// sizing helpers does not perturb compiler inlining decisions in growth paths.
  Group* allocateIndex([[maybe_unused]] std::size_t nbGroups, [[maybe_unused]] bool clear = true) {
    if constexpr (kMaxGroupCount == 0) {
      ThrowMaxSizeExceeded();
    } else {
      LineAlloc lineAlloc(this->alloc());
      return hash_details::AllocateIndex<kFlat>(lineAlloc, nbGroups, IndexLines(nbGroups), kBucketBytes, clear);
    }
  }

  void deallocateIndex(Group* pGroups, std::size_t nbGroups) noexcept {
    AMC_ASAN_ANNOTATE(if constexpr (kFlat) {
      hash_details::UnpoisonBytes(SlotsOf<SlotT>(pGroups, nbGroups), nbGroups * kLanes * sizeof(SlotT));
    });
    LineAlloc lineAlloc(this->alloc());
    hash_details::DeallocateIndex(lineAlloc, pGroups, IndexLines(nbGroups));
  }

  AMC_HASHTABLE_INLINE std::uint8_t* freeByte(std::uint64_t h) const noexcept {
    const GroupLane at = FreeLane<kGroupStride, kNbBlocks, false>(_pGroups, h, heap().mask);
    return groupAt(at.g).bytes + at.lane;
  }

  AMC_HASHTABLE_INLINE void commitByte(std::uint8_t* pByte, std::uint64_t h) noexcept {
    CommitByte<kGroupStride>(_pGroups, pByte, h, heap().mask);
  }

  /// Indexes the dense position 'pos' of an element of hash 'h' in one pass.
  template <bool kStoreHeader = false>
  AMC_HASHTABLE_INLINE static void IndexPosition(Group* pGroups, std::size_t mask, SizeType pos,
                                                 std::uint64_t h) noexcept {
    const GroupLane at = FreeLane<kGroupStride, kNbBlocks, true, kStoreHeader>(pGroups, h, mask);
    SizeBase::PositionsOf(pGroups, at.g)[at.lane] = pos;
  }

  AMC_HASHTABLE_INLINE void indexPosition(SizeType pos, std::uint64_t h) noexcept {
    IndexPosition(_pGroups, heap().mask, pos, h);
  }

  /// Removes the slot from the index and decrements overflow counters; lost decrements on saturated counters lower
  /// heap().maxSize (anti-drift) so the index is rebuilt sooner.
  AMC_HASHTABLE_INLINE void uncommitByte(std::uint8_t* pByte, std::uint64_t h) noexcept {
    const std::uint8_t fingerprint = *pByte;
    const Group* const pLast = &GroupOf(pByte);

    *pByte = 0;
    std::size_t g = static_cast<std::size_t>(h) & heap().mask;
    for (std::size_t nbProbed = 1; &groupAt(g) != pLast; g = hash_details::NextGroup(g, nbProbed++, heap().mask)) {
      if (!groupAt(g).decrementCounter(fingerprint)) {
        if (heap().maxSize != 0) {
          --heap().maxSize;
        }
      }
    }
  }

  /// To erase the element of hash 'h' whose fingerprint is at 'pByte', which may be null (absent key).
  AMC_HASHTABLE_INLINE EraseInfo eraseInfoOf(std::uint8_t* pByte, std::uint64_t h) const noexcept {
    const std::uint8_t* const pHome = groupAt(static_cast<std::size_t>(h) & heap().mask).bytes;
    return MakeEraseInfo(pByte, h, pByte - LaneOf(pByte) == pHome);
  }

  std::uint8_t* denseByteOf(SizeType pos, std::uint64_t h) const noexcept {
    return SizeBase::DenseByteOf(_pGroups, heap().mask, pos, h);
  }

  /// Whether clear() may remove the elements of a sparse dense index one by one, found by their hashes: stored ones, or
  /// std::hash of integers (not of enumerations, for which a program may specialize it). A hash function of the user is
  /// never called: it may read memory released before the table is cleared (the characters viewed by a
  /// std::string_view key, the pool of interned ids).
  static constexpr bool kClearsByElement =
      !kFlat && (kCacheHash || (std::is_same<Hash, std::hash<Key>>::value && std::is_integral<Key>::value &&
                                std::is_nothrow_invocable<const Hash&, const Key&>::value));

  /// Removes dense elements individually when the index is sparse enough, falling back to full index zeroing if a
  /// saturated counter loses a decrement. Resets the occupancy bytes too: zeroes those of the elements, holes are zero.
  bool clearElementByElement() noexcept {
    const std::size_t nbGroups = groupCount();
    const SizeType fullMaxSize = MaxSizeFor(nbGroups, _maxLoad);
    if (static_cast<std::size_t>(_size) * kClearByElementGroups >= nbGroups || heap().maxSize != fullMaxSize) {
      return false;
    }

    SlotT* const pElems = elems();
    std::uint8_t* const pAlive = aliveBytes();
    const std::uint64_t spread = spreadSalt();
    SizeType pos = heap().first;
    for (SizeType nbLeft = _size; nbLeft != 0; ++pos, --nbLeft) {
      pos = NextElement(pAlive, pos);
      pAlive[pos] = 0;
      const std::uint64_t h = denseHashOf(pElems[pos], spread);
      uncommitByte(denseByteOf(pos, h), h);
      destroyElement(pElems[pos]);
      AMC_ASAN_ANNOTATE(poisonSlot(pElems[pos]));
    }
    pAlive[this->_end] = 0;
    pAlive[0] = hash_details::kEndByte;
    if (heap().maxSize != fullMaxSize) {
      std::memset(static_cast<void*>(_pGroups), 0, nbGroups * kBucketBytes);
      heap().maxSize = fullMaxSize;
    }
    return true;
  }

  /// A new index of 'nbGroups' groups of the dense elements of 'src', at their positions, or at the ones that they will
  /// have without the holes (kCompacted). The inline elements get their hashes.
  template <bool kCompacted = false>
  Group* buildIndex(const HashTable& src, std::size_t nbGroups) {
    IndexGuard indexGuard(*this, allocateIndex(nbGroups), nbGroups);
    Group* const pGroups = indexGuard.pGroups;
    const std::size_t mask = nbGroups - 1U;
    SlotT* const pElems = src.elems();
    const std::uint8_t* const pAlive = src.aliveBytes();
    const SizeType endPos = src._end;
    const std::uint64_t spread = spreadSalt();
    const auto hashAt = [&](SizeType pos) -> std::uint64_t {
      if constexpr (kCacheHash) {
        if (src.isSmall()) {
          pElems[pos].hash = hashWith(KeyOf(pElems[pos]), spread);
        }
      }
      return denseHashOf(pElems[pos], spread);
    };
    SizeType nbIndexed = 0;
    const auto newPosition = [&](SizeType pos) { return kCompacted ? nbIndexed++ : pos; };
    const auto indexEach = [&](auto storesHeader) {
      for (SizeType pos = 0; pos < endPos; ++pos) {
        if (pAlive[pos] != 0) {
          IndexPosition<decltype(storesHeader)::value>(pGroups, mask, newPosition(pos), hashAt(pos));
        }
      }
    };
    if (nbGroups <= kHeaderStoreMaxGroups) {
      indexEach(std::true_type{});
    } else if (nbGroups < kInsertLookAheadMinGroups) {
      indexEach(std::false_type{});
    } else {
      const auto hashAhead = [&](SizeType pos) AMC_HASHTABLE_INLINE_LAMBDA {
        const std::uint64_t h = hashAt(pos);
        AMC_PREFETCH(&GroupAt<kGroupStride>(pGroups, static_cast<std::size_t>(h) & mask));
        return h;
      };
      if (src._size == endPos) {
        // without holes, the positions need not wait with the hashes
        std::uint64_t hashes[kIndexLookAhead];
        const SizeType nbAhead = std::min(endPos, static_cast<SizeType>(kIndexLookAhead));
        for (SizeType pos = 0; pos < nbAhead; ++pos) {
          hashes[pos] = hashAhead(pos);
        }
        for (SizeType pos = nbAhead; pos < endPos; ++pos) {
          const std::uint64_t h = hashAhead(pos);
          std::uint64_t& waiting = hashes[pos % kIndexLookAhead];
          IndexPosition(pGroups, mask, static_cast<SizeType>(pos - kIndexLookAhead), waiting);
          waiting = h;
        }
        for (SizeType pos = static_cast<SizeType>(endPos - nbAhead); pos < endPos; ++pos) {
          IndexPosition(pGroups, mask, pos, hashes[pos % kIndexLookAhead]);
        }
      } else {
        hash_details::LookAheadRing<SizeType> ring;
        const auto indexAt = [&](SizeType pos, std::uint64_t h) AMC_HASHTABLE_INLINE_LAMBDA {
          IndexPosition(pGroups, mask, newPosition(pos), h);
          return true;
        };
        for (SizeType pos = 0; pos < endPos; ++pos) {
          if (pAlive[pos] != 0) {
            ring.push(pos, hashAhead(pos), indexAt);
          }
        }
        ring.drain(indexAt);
      }
    }
    return indexGuard.release();
  }

  std::pair<SlotT*, std::size_t> storageSlots() const noexcept {
    if constexpr (kFlat) {
      return {heap().pSlots, heap().pSlots == nullptr ? std::size_t{0} : groupCount() * kLanes};
    } else {
      SlotT* const pSlots = elems();
      if (pSlots == nullptr) {
        return {nullptr, 0U};
      }
      return {pSlots, isSmall() ? static_cast<std::size_t>(N) : static_cast<std::size_t>(heap().cap)};
    }
  }

#ifdef AMC_ASAN_ANNOTATIONS
  bool isFreeSlot(std::size_t i) const noexcept {
    if constexpr (kFlat) {
      return reinterpret_cast<const std::uint8_t*>(_pGroups)[(i / kLanes) * sizeof(Group) + i % kLanes] == 0;
    } else {
      return i >= this->_end || aliveBytes()[i] == 0;
    }
  }

  // AddressSanitizer annotations: vacant slots (dense holes/tail, flat empty slots, free inline slots) are poisoned
  // while installed and unpoisoned before construction or deallocation. Hole links use uninstrumented volatile helpers.

  static constexpr bool kAsanInline = Traits::kAnnotatedInline;

  bool annotatesStorage() const noexcept {
    if constexpr (N > 0) {
      return kAsanInline || !isSmall();
    } else {
      return heap().pSlots != nullptr;
    }
  }

  template <class Fn>
  void forEachSlotRun(Fn fn) const {
    const std::pair<SlotT*, std::size_t> storage = storageSlots();
    for (std::size_t first = 0; first < storage.second;) {
      const bool vacant = isFreeSlot(first);
      std::size_t last = first + 1U;
      while (last < storage.second && isFreeSlot(last) == vacant) {
        ++last;
      }
      fn(storage.first + first, last - first, vacant);
      first = last;
    }
  }

  void poisonFreeSlots() noexcept {
    if (annotatesStorage()) {
      forEachSlotRun([](const SlotT* pFirst, std::size_t count, bool vacant) {
        if (vacant) {
          hash_details::PoisonBytes(pFirst, count * sizeof(SlotT));
        }
      });
    }
  }

  void poisonStorage() noexcept {
    if (annotatesStorage()) {
      const std::pair<SlotT*, std::size_t> storage = storageSlots();
      hash_details::PoisonBytes(storage.first, storage.second * sizeof(SlotT));
    }
  }

  void unpoisonStorage() noexcept {
    if (annotatesStorage()) {
      const std::pair<SlotT*, std::size_t> storage = storageSlots();
      hash_details::UnpoisonBytes(storage.first, storage.second * sizeof(SlotT));
    }
  }

  AMC_HASHTABLE_INLINE void poisonSlot(const SlotT& s) const noexcept {
    if (annotatesStorage()) {
      hash_details::PoisonBytes(std::addressof(s), sizeof(SlotT));
    }
  }

  AMC_HASHTABLE_INLINE void unpoisonSlot(const SlotT& s) const noexcept {
    if (annotatesStorage()) {
      hash_details::UnpoisonBytes(std::addressof(s), sizeof(SlotT));
    }
  }

  /// True when any live element holds poisoned bytes (e.g. nested amc containers), preventing realloc().
  bool elementsHavePoison() const noexcept {
    if constexpr (!std::is_trivially_copyable<MutableT<>>::value) {
      const std::pair<SlotT*, std::size_t> storage = storageSlots();
      for (std::size_t i = 0; i < storage.second; ++i) {
        if (!isFreeSlot(i) &&
            memory_details::HasPoisonedBytes(std::addressof(storage.first[i].e.mut), sizeof(storage.first[i].e.mut))) {
          return true;
        }
      }
    }
    return false;
  }

  void unpoisonInline([[maybe_unused]] std::size_t count) noexcept {
    if constexpr (kAsanInline) {
      hash_details::UnpoisonBytes(this->_in.slots, count * sizeof(SlotT));
    }
  }

  void poisonInline() noexcept {
    if constexpr (kAsanInline) {
      hash_details::PoisonBytes(this->_in.slots, sizeof(this->_in.slots));
    }
  }

  class SlotAnnotation : private hash_details::NonCopyable {
   public:
    /// Re-poisons free slots if a reallocation throws after unpoisonStorage().
    explicit SlotAnnotation(HashTable& table) noexcept : _table(table), _pSlot(nullptr) {}

    /// Unpoisons a slot for element construction and re-poisons it if an exception escapes.
    SlotAnnotation(HashTable& table, const SlotT& s) noexcept : _table(table), _pSlot(&s) { _table.unpoisonSlot(s); }

    ~SlotAnnotation() {
      if (_nbExceptions < std::uncaught_exceptions()) {
        if (_pSlot != nullptr) {
          _table.poisonSlot(*_pSlot);
        } else {
          _table.poisonFreeSlots();
        }
      }
    }

   private:
    HashTable& _table;
    const SlotT* _pSlot;
    const int _nbExceptions = std::uncaught_exceptions();
  };

  friend void AsanReannotate(const HashTable& t) noexcept {
    if constexpr (N > 0) {
      HashTable& mutableTable = const_cast<HashTable&>(t);
      if (mutableTable.isSmall()) {
        mutableTable.poisonFreeSlots();
        hash_details::ReannotateElements(mutableTable.elems(), mutableTable.aliveBytes(), mutableTable._end);
      }
    }
  }
#endif

  // Dense storage

  SlotT* allocateStorage(SizeType cap) {
    SlotAlloc slotAlloc(this->alloc());
    return SlotAllocTraits::allocate(slotAlloc, StorageCount<SlotT>(cap));
  }

  void deallocateStorage(SlotT* pSlots, SizeType cap) noexcept {
    AMC_ASAN_ANNOTATE(hash_details::UnpoisonBytes(pSlots, static_cast<std::size_t>(cap) * sizeof(SlotT)));
    SlotAlloc slotAlloc(this->alloc());
    SlotAllocTraits::deallocate(slotAlloc, pSlots, StorageCount<SlotT>(cap));
  }

  /// Returns the next free dense position and unpoisons its slot. Members are assigned individually rather than via
  /// braced init so compilers that zero-initialize padding bits keep FreePosition in registers.
  AMC_HASHTABLE_INLINE FreePosition peekFreePosition() const noexcept {
    FreePosition fp;
    if (this->_freeHead != kNone) {
      AMC_ASAN_ANNOTATE(unpoisonSlot(elems()[this->_freeHead]));
      fp.pos = this->_freeHead;
      fp.next = AMC_HASHTABLE_LINK_OF(elems()[this->_freeHead]);
      fp.isHole = true;
      return fp;
    }
    AMC_ASAN_ANNOTATE(unpoisonSlot(elems()[this->_end]));
    fp.pos = this->_end;
    fp.next = kNone;
    fp.isHole = false;
    return fp;
  }

  void restoreFreePosition(const FreePosition& fp) noexcept {
    if (fp.isHole) {
      AMC_HASHTABLE_SET_LINK(elems()[fp.pos], fp.next);
    }
    AMC_ASAN_ANNOTATE(poisonSlot(elems()[fp.pos]));
  }

  AMC_HASHTABLE_INLINE void commitFreePosition(const FreePosition& fp) noexcept {
    std::uint8_t* pAlive = storageAliveBytes();
    if (fp.isHole) {
      pAlive[fp.pos] = hash_details::kAliveByte;
      this->_freeHead = fp.next;
      if (isSmall()) {
        return;
      }
      if (fp.pos < heap().first) {
        heap().first = fp.pos;
      }
    } else {
      std::memcpy(pAlive + fp.pos, hash_details::kAliveEndBytes, sizeof(hash_details::kAliveEndBytes));
      ++this->_end;
    }
  }

  /// Releases 'pos' onto the hole stack, shrinks _end if trailing, or resets all holes when the table becomes empty.
  AMC_HASHTABLE_INLINE void freePosition(SizeType pos) noexcept {
    std::uint8_t* pAlive = storageAliveBytes();
    if (_size == 0) {
      pAlive[pos] = 0;
      pAlive[this->_end] = 0;
      pAlive[0] = hash_details::kEndByte;

      this->_end = 0;
      this->_freeHead = kNone;

      if (isSmall()) {
        return;
      }
      heap().first = 0;
      return;
    }
    if (pos + 1U == this->_end) {
      pAlive[this->_end] = 0;
      pAlive[pos] = hash_details::kEndByte;
      this->_end = pos;
      return;
    }

    AMC_HASHTABLE_SET_LINK(elems()[pos], this->_freeHead);
    this->_freeHead = pos;
    pAlive[pos] = 0;
    if (!isSmall() && pos == heap().first) {
      heap().first = pos + static_cast<SizeType>(hash_details::SkipHoles(pAlive + pos));
    }
  }

  template <class... Args>
  AMC_HASHTABLE_INLINE SlotT* constructInFreePosition(Args&&... args) {
    return constructAtFreePosition(peekFreePosition(), std::forward<Args>(args)...);
  }

  /// Constructs the element in the free position 'fp' of peekFreePosition() and commits it.
  template <class... Args>
  AMC_HASHTABLE_INLINE SlotT* constructAtFreePosition(const FreePosition& fp, Args&&... args) {
    SlotT* pSlot = elems() + fp.pos;
    // the 'construct' of another allocator may throw: std::pmr allocates for a string moved from another resource
    if constexpr (hash_details::ConstructsInPlace<Alloc>::value && BuildsNothrow<Args&&...>()) {
      constructElement(*pSlot, std::forward<Args>(args)...);
    } else {
      AMC_TRY {
        constructElement(*pSlot, std::forward<Args>(args)...);
      } AMC_CATCH_ALL {
        restoreFreePosition(fp);
        AMC_RETHROW;
      }
    }
    commitFreePosition(fp);
    return pSlot;
  }

  /// Whether a growth builds the new element in the new storage: relocating it from aside could throw too late.
  template <class K = Key>
  using BuildsOnGrowth = std::bool_constant<hash_details::CopiesOnGrowth<K, T, kFlat>::value ||
                                            (!kFlat && hash_details::MovesWithKeyCopy<K, T>::value)>;

  static constexpr SizeType SmallGrowthCapacity() noexcept { return SizeBase::SmallGrowthCapacity(N); }

  std::size_t smallGrowthGroupCount() const {
    static_assert(kMaxGroupCount == SizeBase::kDenseMaxGroupCount && kQuadrupledGroups == kMaxQuadrupledGroups,
                  "SmallGrowthGroupCount must grow the index as GrowthGroupCountFor");
    return SizeBase::SmallGrowthGroupCount(N, _maxLoad);
  }

  template <class OldSlot>
  static void RelocateSlots(SlotT* pNewSlots, const OldSlot* pOldSlots, [[maybe_unused]] const std::uint8_t* pOldAlive,
                            SizeType endPos) noexcept {
    if (endPos != 0) {
      AMC_RELOCATE_DISJOINT_BYTES(static_cast<void*>(pNewSlots), static_cast<const void*>(pOldSlots),
                                  endPos * sizeof(SlotT));
      AMC_ASAN_ANNOTATE(hash_details::ReannotateElements(pNewSlots, pOldAlive, endPos));
    }
  }

  /// Moves the dense elements of 'src' and the links of its holes to the same positions of 'pNewSlots', all or none.
  /// 'placeNew' is called before destroying the old ones (before moving them if PlacedFirst), 'onThrow' if it throws.
  template <bool kWithHash, class Source, class PlaceNew, class OnThrow>
  void moveSlots(Source& src, SlotT* pNewSlots, [[maybe_unused]] PlaceNew& placeNew, [[maybe_unused]] OnThrow onThrow) {
    auto* const pOldSlots = src.elems();
    const std::uint8_t* const pOldAlive = src.aliveBytes();
    const SizeType endPos = src._end;
    if constexpr (Relocatable()) {
      static_assert(std::is_same<PlaceNew, NoNewElement>::value, "Trivially relocatable elements are built aside");
      RelocateSlots(pNewSlots, pOldSlots, pOldAlive, endPos);
    } else {
      constexpr bool kPlacedFirst = std::is_base_of<PlacedFirst, PlaceNew>::value;
      // nothing can throw: each element is destroyed once moved
      constexpr bool kOnePass = RelocatesNothrow() && std::is_same<PlaceNew, NoNewElement>::value;
      [[maybe_unused]] bool placed = false;
      SizeType pos = 0;
      AMC_TRY {
        if constexpr (kPlacedFirst) {
          placeNew.fill(pNewSlots);
          placed = true;
        }
        for (; pos < endPos; ++pos) {
          if (pOldAlive[pos] != 0) {
            constructMoved(pNewSlots[pos], pOldSlots[pos]);
            if constexpr (kWithHash) {
              pNewSlots[pos].hash = pOldSlots[pos].hash;
            }
            if constexpr (kOnePass) {
              src.destroyElement(pOldSlots[pos]);
            }
          } else {
            if constexpr (kPlacedFirst) {
              if (placeNew.holds(pos)) {
                continue;
              }
            }
            AMC_HASHTABLE_SET_LINK(pNewSlots[pos], AMC_HASHTABLE_LINK_OF(pOldSlots[pos]));
          }
        }
        if constexpr (!kPlacedFirst) {
          placeNew(pNewSlots);
        }
      } AMC_CATCH_ALL {
        for (SizeType done = 0; done < pos; ++done) {
          if (pOldAlive[done] != 0) {
            undoMove(pNewSlots[done], pOldSlots[done]);
          }
        }
        if constexpr (kPlacedFirst) {
          if (placed) {
            placeNew.undo(pNewSlots);
          }
        }
        onThrow();
        if constexpr (hash_details::MovesMayCorrupt<Key, T>::value) {
          src.clear();
        }
        AMC_RETHROW;
      }
      if constexpr (!kOnePass) {
        for (pos = 0; pos < endPos; ++pos) {
          if (pOldAlive[pos] != 0) {
            src.destroyElement(pOldSlots[pos]);
          }
        }
      }
    }
  }

  /// Moves the elements of 'pOldSlots' to the first slots of 'pNewSlots', all or none ('onThrow' if it throws).
  template <class OnThrow>
  void moveCompacted(SlotT* pOldSlots, const std::uint8_t* pOldAlive, SlotT* pNewSlots,
                     [[maybe_unused]] OnThrow onThrow) {
    const auto forEachMove = [&](SizeType nbMoves, auto fn) {
      for (SizeType pos = 0, newPos = 0; newPos < nbMoves; ++pos, ++newPos) {
        pos = NextElement(pOldAlive, pos);
        fn(pNewSlots[newPos], pOldSlots[pos]);
      }
    };
    if constexpr (Relocatable()) {
      if (_size == this->_end) {
        RelocateSlots(pNewSlots, pOldSlots, pOldAlive, _size);
        return;
      }
    }
    if constexpr (RelocatesNothrow()) {
      forEachMove(_size, [this](SlotT& dst, SlotT& src) { relocateElement(dst, src); });
    } else {
      SizeType nbMoved = 0;
      AMC_TRY {
        forEachMove(_size, [&](SlotT& dst, SlotT& src) {
          constructMoved(dst, src);
          if constexpr (kCacheHash) {
            dst.hash = src.hash;
          }
          ++nbMoved;
        });
      } AMC_CATCH_ALL {
        forEachMove(nbMoved, [this](SlotT& dst, SlotT& src) { undoMove(dst, src); });
        onThrow();
        if constexpr (hash_details::MovesMayCorrupt<Key, T>::value) {
          clear();
        }
        AMC_RETHROW;
      }
      forEachMove(_size, [this](SlotT&, SlotT& src) { destroyElement(src); });
    }
  }

  /// The elements are now at the first positions of a storage of 'cap' slots, without holes.
  void resetPositions(SizeType cap) noexcept {
    this->_end = _size;
    this->_freeHead = kNone;
    SizeBase::FillCompactedAlive(aliveBytes(), _size, cap);
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
  }

  /// moveSlots of this table into 'pNewSlots' of capacity 'newCap', deallocated if it throws. Copies the occupancy
  /// bytes, leaves the free slots unpoisoned for the caller to poison.
  template <class PlaceNew = NoNewElement>
  void moveStorageTo(SlotT* pNewSlots, SizeType newCap, PlaceNew placeNew = PlaceNew()) {
    moveSlots<kCacheHash>(*this, pNewSlots, placeNew, [&] { deallocateStorage(pNewSlots, newCap); });
    std::uint8_t* const pNewAlive = AliveOf(pNewSlots, newCap);
    const SizeType endPos = this->_end;
    if (const std::uint8_t* const pOldAlive = aliveBytes()) {
      std::memcpy(pNewAlive, pOldAlive, static_cast<std::size_t>(endPos) + 1U);
    } else {
      pNewAlive[0] = hash_details::kEndByte;
    }
    SizeBase::ZeroAliveTail(pNewAlive, endPos, newCap);
  }

  /// Grows heap dense storage to 'newCap' (using allocator::reallocate when eligible and no element carries poison).
  template <class PlaceNew = NoNewElement>
  void growStorage(SizeType newCap, PlaceNew placeNew = PlaceNew()) {
    if constexpr (hash_details::CanReallocate<Key, T, SlotAlloc, kFlat>() &&
                  std::is_same<PlaceNew, NoNewElement>::value) {
      if (heap().pSlots != nullptr AMC_ASAN_ANNOTATE(&&!elementsHavePoison())) {
        const SizeType oldCap = heap().cap;
        const SizeType endPos = this->_end;
        const std::size_t oldAliveOffset = static_cast<std::size_t>(
            AliveOf(heap().pSlots, oldCap) - reinterpret_cast<const std::uint8_t*>(heap().pSlots));

        SlotAlloc slotAlloc(this->alloc());
        AMC_ASAN_ANNOTATE(unpoisonStorage());
        AMC_ASAN_ANNOTATE(const SlotAnnotation annotation(*this));
        SlotT* const pNewSlots = slotAlloc.reallocate(heap().pSlots, StorageCount<SlotT>(oldCap),
                                                      StorageCount<SlotT>(newCap), StorageCount<SlotT>(oldCap));
        std::uint8_t* const pNewAlive = AliveOf(pNewSlots, newCap);
        std::memmove(pNewAlive, reinterpret_cast<const std::uint8_t*>(pNewSlots) + oldAliveOffset,
                     static_cast<std::size_t>(endPos) + 1U);
        SizeBase::ZeroAliveTail(pNewAlive, endPos, newCap);
        heap().pSlots = pNewSlots;
        heap().cap = newCap;
        AMC_ASAN_ANNOTATE(poisonFreeSlots());
        return;
      }
    }
    SlotT* pNewSlots = allocateStorage(newCap);
    moveStorageTo(pNewSlots, newCap, placeNew);
    if (heap().pSlots != nullptr) {
      deallocateStorage(heap().pSlots, heap().cap);
    }
    heap().pSlots = pNewSlots;
    heap().cap = newCap;
    AMC_ASAN_ANNOTATE(if constexpr (std::is_same<PlaceNew, NoNewElement>::value) { poisonFreeSlots(); })
  }

  // Growth

  bool needsGrowth() const noexcept {
    if constexpr (kFlat) {
      return _size >= heap().maxSize;
    } else {
      return _size >= heap().maxSize || _size == heap().cap;  // as many elements as slots: no hole
    }
  }

  /// Never shrinks the current index (rebuilds at the same size after lost decrements).
  std::size_t growthGroupCount(std::uintmax_t n) const {
    return std::max(GrowthGroupCountFor(n, _maxLoad), groupCount());
  }

  /// Grows the index and the dense storage as needed by one more element, built by 'placeNew' if the storage is full.
  template <class PlaceNew = NoNewElement>
  AMC_HASHTABLE_NOINLINE void grow([[maybe_unused]] PlaceNew placeNew = PlaceNew()) {
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
    if (!isSmall() && !needsGrowth()) {
      relocateForChecks();
      return;
    }
#endif
    if constexpr (kFlat) {
      rehashFlat(growthGroupCount(std::uintmax_t{_size} + 1U));
    } else if (isSmall()) {
      leaveSmall(SmallGrowthCapacity(), smallGrowthGroupCount(), placeNew);
    } else {
      growDenseTo(_size < heap().maxSize ? 0 : growthGroupCount(std::uintmax_t{_size} + 1U),
                  storageFull() ? NextCapacity(heap().cap) : SizeType{0}, placeNew);
    }
  }

  /// Rebuilds the index with 'nbGroups' groups and grows the dense storage to 'newCap' slots (0: kept), both or none.
  template <class PlaceNew = NoNewElement>
  AMC_HASHTABLE_NOINLINE void growDenseTo(std::size_t nbGroups, SizeType newCap, PlaceNew placeNew = PlaceNew()) {
    IndexGuard indexGuard(*this, nbGroups != 0 ? buildIndex(*this, nbGroups) : nullptr, nbGroups);
    const bool hadIndex = hasIndex();
    if (newCap != 0) {
      growStorage(newCap, placeNew);
    }
    if (nbGroups != 0) {
      installIndex(indexGuard.release(), nbGroups, hadIndex);
    }
  }

#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
  // Invalidation checks: deterministically relocate heap storage on some unreserved insertions so ASan catches
  // dangling references, pointers and iterators.

  bool movesForChecks(std::uint64_t h) const noexcept {
    if (!hasIndex() || _size < _reserved) {
      return false;
    }
    if (hash_details::checksPolicy != hash_details::ChecksPolicy::kSometimes) {
      return hash_details::checksPolicy == hash_details::ChecksPolicy::kAlways;
    }
    std::size_t nbSlots;
    if constexpr (kFlat) {
      nbSlots = groupCount() * kLanes;
    } else {
      nbSlots = heap().cap;
    }
    return hash_details::MulFold(h + _size, hash_details::kMixMultiplier) % nbSlots < kChecksMoveSlots;
  }

  void relocateForChecks() {
    if constexpr (kFlat) {
      const std::size_t nbGroups = groupCount();
      Group* const pGroups = allocateIndex(nbGroups, false);
      SlotT* const pSlots = SlotsOf<SlotT>(pGroups, nbGroups);
      std::memcpy(static_cast<void*>(pGroups), static_cast<const void*>(_pGroups), nbGroups * sizeof(Group));
      for (std::size_t g = 0; g < nbGroups; ++g) {
        for (LaneMask full = pGroups[g].matchFull(); full != 0; full &= full - 1U) {
          const std::size_t idx = g * kLanes + hash_details::FirstLane(full);
          relocateElement(pSlots[idx], heap().pSlots[idx]);
        }
      }
      deallocateIndex(_pGroups, nbGroups);
      _pGroups = pGroups;
      heap().pSlots = pSlots;
    } else {
      const SizeType cap = heap().cap;
      SlotT* const pNewSlots = allocateStorage(cap);
      moveStorageTo(pNewSlots, cap);
      deallocateStorage(heap().pSlots, cap);
      heap().pSlots = pNewSlots;
    }
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
  }

  template <bool kFromTable, class Build>
  SlotT* relocateBuildingForChecks(const Build& build) {
    const bool isHole = this->_freeHead != kNone;
    const FreePosition fp{isHole ? this->_freeHead : this->_end,
                          isHole ? AMC_HASHTABLE_LINK_OF(elems()[this->_freeHead]) : kNone, isHole};
    placeBuilt<kFromTable>(fp.pos, build, [&](const auto& placeNew) { growStorage(heap().cap, placeNew); });
    commitFreePosition(fp);
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
    return heap().pSlots + fp.pos;
  }

  std::size_t roomForChecks() const noexcept {
    if (!hasIndex()) {
      return kInlineCapacity;
    }
    if constexpr (kFlat) {
      return heap().maxSize;
    } else {
      return std::min(heap().maxSize, heap().cap);
    }
  }

  void clampReservation() noexcept {
    if (roomForChecks() < _reserved) {
      _reserved = static_cast<SizeType>(roomForChecks());
    }
  }

  void takeReservationFrom(HashTable& o) noexcept { _reserved = std::exchange(o._reserved, SizeType{0}); }

  /// Restores user _reserved across internal reservations (range insertions, merge).
  struct KeptReservation : hash_details::NonCopyable {
    explicit KeptReservation(HashTable& t) noexcept : table(t), reserved(t._reserved) {}

    ~KeptReservation() { table._reserved = reserved; }

    HashTable& table;
    SizeType reserved;
  };

  struct ClampedReservation : hash_details::NonCopyable {
    explicit ClampedReservation(HashTable& t) noexcept : table(t) {}

    ~ClampedReservation() { table.clampReservation(); }

    HashTable& table;
  };
#endif

  /// Returns the slot whose storage contains 'pAddr' (for self-contained merge sources), or nullptr.
  const SlotT* slotHolding(const void* pAddr) const noexcept {
    const auto [pSlots, nbSlots] = storageSlots();
    const std::uintptr_t first = reinterpret_cast<std::uintptr_t>(pSlots);
    const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(pAddr);

    if (pSlots == nullptr || addr < first || addr - first >= nbSlots * sizeof(SlotT)) {
      return nullptr;
    }
    return pSlots + (addr - first) / sizeof(SlotT);
  }

  /// Pre-grows once for a merge source stored inside element 'pHolder', returning the relocated source pointer.
  template <class Source>
  Source* growForHeldSource(Source& source, const SlotT* pHolder) {
    const auto nbAbsent = static_cast<std::uintmax_t>(
        std::count_if(source.begin(), source.end(),
                      [this](const typename Source::value_type& v) { return findSlot(Types::KeyOf(v)) == nullptr; }));
    const std::uintmax_t needed = std::uintmax_t{_size} + nbAbsent;
    if (needed > max_size()) {
      ThrowMaxSizeExceeded();
    }

    const std::size_t offset =
        static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(&source) - reinterpret_cast<std::uintptr_t>(pHolder));
    if constexpr (kFlat) {
      if (needed > heap().maxSize) {
        rehashFlat<true>(growthGroupCount(needed), &pHolder);
      }
    } else {
      const std::size_t pos = static_cast<std::size_t>(pHolder - elems());
      reserve(static_cast<size_type>(needed));
      pHolder = elems() + pos;
    }
    return std::launder(reinterpret_cast<Source*>(reinterpret_cast<std::byte*>(const_cast<SlotT*>(pHolder)) + offset));
  }

  bool storageFull() const noexcept { return _size == (isSmall() ? kInlineCapacity : heap().cap); }

  /// Whether merge() may move all the elements at once: with equal allocators, their moves cannot throw.
  template <class K = Key>
  using MovesAtOnce = std::bool_constant<N == 0 && std::is_empty<Hash>::value && std::is_empty<KeyEqual>::value &&
                                         (hash_details::CopiesBytes<K, T, Alloc>() ||
                                          std::is_nothrow_move_constructible<MutableT<K>>::value)>;

  /// Whether merge() moves 'source' at once with its layout: no storage here, no holes, not sparse.
  bool mergesAtOnce(const HashTable& source) const noexcept {
    if constexpr (!kFlat) {
      if (source._freeHead != kNone) {
        return false;
      }
    }
    if constexpr (!hash_details::CopiesBytes<Key, T, Alloc>()) {
      if (!AllocatorsEqual(this->alloc(), source.alloc())) {
        return false;
      }
    }
    return !hasIndex() && _maxLoad == source._maxLoad &&
           std::uintmax_t{source._size} * 4U > std::uintmax_t{source.heap().maxSize};
  }

  /// Merge loop over an external source, with optional look-ahead prefetching and cached-hash reuse.
  template <bool kAhead, class Source>
  void mergeElements(Source& src AMC_HASHTABLE_CHECKS(, bool checksPending)) {
    constexpr std::size_t kRing = !kAhead ? 1U : (kFlat ? kIndexLookAhead : 2U * kIndexLookAhead);

    // A type: in C++17, MSVC does not read a local constexpr variable in the 'if constexpr' of a generic lambda.
    using CanReuseHash =
        std::bool_constant<kCacheHash && Source::kCacheHash && std::is_same<typename Source::hasher, Hash>::value &&
                           std::is_empty<Hash>::value>;

    [[maybe_unused]] const bool reuseHash = CanReuseHash::value && src.hasIndex() && hasIndex() && _salt == src._salt;
    [[maybe_unused]] std::uint64_t hashes[kRing] = {};
    [[maybe_unused]] std::size_t nbVisited = 0;
    [[maybe_unused]] const std::uint64_t spread = spreadSalt();
    [[maybe_unused]] const std::uint64_t sourceSpread = src.spreadSalt();
    [[maybe_unused]] const bool sourceAhead = src.hasIndex() && src.groupCount() >= kSearchLookAheadMinGroups;

    // Hashes an element and prefetches its home group here, and in a large dense source.
    [[maybe_unused]] const auto hashAhead = [&](const auto& slot) AMC_HASHTABLE_INLINE_LAMBDA {
      const Key& key = Types::KeyOf(slot.value());
      std::uint64_t h;
      if constexpr (!Source::kFlat && !Source::kCacheHash && std::is_same<typename Source::hasher, Hash>::value &&
                    std::is_empty<Hash>::value) {
        const auto result = this->hashFn()(key);
        h = hash_details::MixHash<Hash, kFlat>(result, spread);
        if (sourceAhead) {
          src.prefetchHome(hash_details::MixHash<Hash, Source::kFlat>(result, sourceSpread));
        }
      } else {
        if constexpr (CanReuseHash::value) {
          h = reuseHash ? slot.hash : hashWith(key, spread);
        } else {
          h = hashWith(key, spread);
        }
        if constexpr (Source::kCacheHash) {
          if (sourceAhead) {
            src.prefetchHome(slot.hash);
          }
        }
      }
      prefetchHome(h);
      return h;
    };

    auto it = src.begin();
    const auto last = src.end();
    [[maybe_unused]] auto ahead = it;
    if constexpr (kAhead) {
      for (std::size_t k = 0; k < kRing && ahead != last; ++ahead, ++k) {
        hashes[k] = hashAhead(*ahead._pSlot);
      }
    }
    while (it != last) {
      using SourceSlot = typename std::remove_const<typename std::remove_pointer<decltype(it._pSlot)>::type>::type;

      SourceSlot* pSourceSlot = const_cast<SourceSlot*>(it._pSlot);
      const Key& key = Types::KeyOf(pSourceSlot->value());
      std::pair<SlotT*, std::uint64_t> found;
      if constexpr (kAhead) {
        const std::size_t k = nbVisited++ & (kRing - 1U);
        const std::uint64_t h = hashes[k];
        if (ahead != last) {
          hashes[k] = hashAhead(*ahead._pSlot);
          ++ahead;
        }
        prefetchSlot(hashes[(k + kIndexLookAhead) & (kRing - 1U)]);
        found = {findInIndex<true>(HashedKey{key, h}, h).first, h};
      } else if constexpr (CanReuseHash::value) {
        if (reuseHash) {
          const std::uint64_t h = pSourceSlot->hash;
          found = {findInIndex(HashedKey{key, h}, h).first, h};
        } else {
          found = findWithHash(key);
        }
      } else {
        found = findWithHash(key);
      }

      if (found.first != nullptr) {
        ++it;
        continue;
      }

#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
      if (checksPending) {
        checksPending = false;
        if constexpr (!hash_details::CopiesOnGrowth<Key, T, kFlat>::value) {
          if (movesForChecks(found.second) && !needsGrowth()) {
            relocateForChecks();
          }
        }
        _reserved = std::numeric_limits<SizeType>::max();
      }
#endif

      if constexpr (hash_details::CopiesOnGrowth<Key, T, kFlat>::value) {
        if (_size != 0 && storageFull()) {
          mergeGrowingStorage(src, it, last);
          return;
        }
      }

      const auto sourceErase = src.prepareErase(pSourceSlot, it._pByte);
      auto next = it;
      ++next;
      const bool wasIndexed = !isSmall();
      if constexpr (hash_details::CopiesKeyOut<Key, T>::value) {
        bool copies = false;
        if constexpr (!AllocTraits::is_always_equal::value && std::is_copy_constructible<MutableT<>>::value) {
          copies = !AllocatorsEqual(this->alloc(), src.alloc());  // moving the mapped value may then throw
          if (copies) {
            insertAbsentGrowingFirst([&] { return wasIndexed ? found.second : hashOf(key); },
                                     std::as_const(pSourceSlot->e.mut));
          }
        }
        if (!copies) {
          insertAbsentGrowingFirst([&] { return wasIndexed ? found.second : hashOf(key); }, std::piecewise_construct,
                                   std::forward_as_tuple(std::as_const(pSourceSlot->e.mut.first)),
                                   std::forward_as_tuple(std::move(pSourceSlot->e.mut.second)));
        }
      } else if constexpr (hash_details::MovesKeyOut<Key, T>::value) {
        bool hashing = false;
        AMC_TRY {
          insertAbsentGrowingFirst(
              [&] {
                hashing = true;
                const std::uint64_t h = wasIndexed ? found.second : hashOf(key);
                hashing = false;
                return h;
              },
              std::move(pSourceSlot->e.mut));
        } AMC_CATCH_ALL {
          if (!hashing) {
            src.eraseWith(pSourceSlot, sourceErase);
          }
          AMC_RETHROW;
        }
      } else {
        insertAbsentGrowingFirst([&] { return wasIndexed ? found.second : hashOf(key); },
                                 std::move_if_noexcept(pSourceSlot->e.mut));
      }
      src.eraseWith(pSourceSlot, sourceErase);
      it = next;
    }
  }

  /// Merges into a full dense storage that copies on growth: builds absent elements of 'src' and erases them from
  /// 'src' before copying existing elements (handles elements owning 'src' via a pointer), undoing into 'src' on throw.
  template <class Source, class SourceIterator>
  void mergeGrowingStorage(Source& src, SourceIterator it, SourceIterator last) {
    // the elements of a flat source are trivially relocatable: they never copy on growth
    static_assert(!Source::kFlat, "a dense source");

    using SourceSlot = typename std::remove_const<typename std::remove_pointer<decltype(it._pSlot)>::type>::type;

    struct Pending {
      SourceSlot* pSlot;
      std::uint64_t hash;
      typename Source::EraseInfo erase;
    };

    using PendingAlloc = typename AllocTraits::template rebind_alloc<Pending>;
    using PendingAllocTraits = std::allocator_traits<PendingAlloc>;

    struct PendingArray : hash_details::NonCopyable {
      PendingArray(const Alloc& a, std::size_t n) : alloc(a), cap(n), pData(PendingAllocTraits::allocate(alloc, n)) {}

      ~PendingArray() { PendingAllocTraits::deallocate(alloc, pData, cap); }

      PendingAlloc alloc;
      std::size_t cap;
      Pending* pData;
    };

    if (isSmall()) {
      drawSmallSalt();
    }
    PendingArray pending(this->alloc(), static_cast<std::size_t>(src.size()));
    Pending* const pPending = pending.pData;
    std::size_t nbPending = 0;
    for (; it != last; ++it) {
      SourceSlot* pSlot = const_cast<SourceSlot*>(it._pSlot);
      const Key& key = Types::KeyOf(pSlot->value());
      const std::pair<SlotT*, std::uint64_t> found = findWithHash(key);
      if (found.first == nullptr) {
        const std::uint64_t h = isSmall() ? hashOf(key) : found.second;
        ::new (static_cast<void*>(pPending + nbPending)) Pending{pSlot, h, src.prepareErase(pSlot, it._pByte)};
        ++nbPending;
      }
    }
    if constexpr (!std::is_same<typename Source::key_equal, KeyEqual>::value || !std::is_empty<KeyEqual>::value) {
      // Deduplicate keys equivalent under this table's predicate, then restore source iteration order.
      std::sort(pPending, pPending + nbPending, [](const Pending& a, const Pending& b) {
        return a.hash != b.hash ? a.hash < b.hash : a.pSlot < b.pSlot;
      });
      std::size_t nbKept = 0;
      for (std::size_t i = 0; i < nbPending;) {
        const std::size_t firstOfHash = nbKept;
        const std::uint64_t h = pPending[i].hash;
        for (; i < nbPending && pPending[i].hash == h; ++i) {
          const auto& key = Types::KeyOf(pPending[i].pSlot->value());
          const bool equivalent = std::any_of(pPending + firstOfHash, pPending + nbKept, [&](const Pending& p) {
            return this->keyEq()(Types::KeyOf(p.pSlot->value()), key);
          });
          if (!equivalent) {
            pPending[nbKept] = pPending[i];
            ++nbKept;
          }
        }
      }
      nbPending = nbKept;
      std::sort(pPending, pPending + nbPending, [](const Pending& a, const Pending& b) { return a.pSlot < b.pSlot; });
    }
    const std::uintmax_t newSize = _size + nbPending;
    const SizeType endPos = this->_end;
    // throws beyond max_size(), before any change
    const std::size_t nbGroups = isSmall() ? GrowthGroupCountFor(newSize, _maxLoad) : growthGroupCount(newSize);
    SizeType newCap = isSmall() ? SmallGrowthCapacity() : heap().cap;
    while (newCap < newSize) {
      newCap = NextCapacity(newCap);
    }

    struct Filler : PlacedFirst {
      bool holds(SizeType /*pos*/) const noexcept { return false; }  // after the last position

      void fill(SlotT* pSlots) {
        std::size_t nbBuilt = 0;
        AMC_TRY {
          for (; nbBuilt < nbPending; ++nbBuilt) {
            SlotT& s = pSlots[endPos + nbBuilt];
            pTable->constructElement(s, std::move_if_noexcept(pPending[nbBuilt].pSlot->e.mut));
            if constexpr (kCacheHash) {
              s.hash = pPending[nbBuilt].hash;
            }
          }
        } AMC_CATCH_ALL {
          amc::for_each_n(pSlots + endPos, nbBuilt, [this](SlotT& elem) { pTable->destroyElement(elem); });
          AMC_RETHROW;
        }
        amc::for_each_n(pPending, nbPending, [this](const Pending& p) { pSource->eraseWith(p.pSlot, p.erase); });
      }

      // Restore elements back into 'pSource' in reverse (or forward if emptied) so each reclaims its original slot.
      void undo(SlotT* pSlots) noexcept {
        const bool emptied = pSource->empty();
        std::size_t nbLeft = nbPending;
        const auto pendingAt = [&](std::size_t nbGivenBack) {
          return emptied ? nbGivenBack : nbPending - 1U - nbGivenBack;
        };
        AMC_HASHTABLE_CHECKS(const typename Source::KeptReservation kept(*pSource));
        AMC_HASHTABLE_CHECKS(pSource->_reserved = std::numeric_limits<typename Source::size_type>::max());
        if (!emptied && nbPending != 0 && pSource->_end < sourceEnd) {
          const auto savedFreeHead = pSource->_freeHead;
          pSource->_freeHead = Source::kNone;
          AMC_TRY {
            SlotT& s = pSlots[endPos + nbPending - 1U];
            pSource->insertAbsentGrowingFirst([h = pPending[nbPending - 1U].erase.hash] { return h; },
                                              std::move_if_noexcept(s.e.mut));
            pTable->destroyElement(s);
          } AMC_CATCH_ALL {
            pSource->_freeHead = savedFreeHead;
            amc::for_each_n(pSlots + endPos, nbPending, [this](SlotT& elem) { pTable->destroyElement(elem); });
            return;
          }
          pSource->_freeHead = savedFreeHead;
          --nbLeft;
        }
        AMC_TRY {
          for (; nbLeft != 0; --nbLeft) {
            const std::size_t i = pendingAt(nbPending - nbLeft);
            const std::uint64_t h = pPending[i].erase.hash;
            SlotT& s = pSlots[endPos + i];
            pSource->insertAbsentGrowingFirst([h] { return h; }, std::move_if_noexcept(s.e.mut));
            pTable->destroyElement(s);
          }
        } AMC_CATCH_ALL {
          SlotT* const pRemaining = pSlots + endPos + (emptied ? nbPending - nbLeft : 0U);
          amc::for_each_n(pRemaining, nbLeft, [this](SlotT& elem) { pTable->destroyElement(elem); });
        }
      }

      HashTable* pTable;
      Source* pSource;
      const Pending* pPending;
      std::size_t nbPending;
      SizeType endPos;
      std::size_t sourceEnd;
    };

    const std::size_t sourceEnd = src._end;
    const Filler filler{{}, this, &src, pPending, nbPending, endPos, sourceEnd};

    if (isSmall()) {
      leaveSmall(newCap, nbGroups, filler);
    } else {
      growDenseTo(newSize > heap().maxSize ? nbGroups : 0, newCap, filler);
    }
    std::uint8_t* const pAlive = aliveBytes();
    std::memset(pAlive + endPos, hash_details::kAliveByte, nbPending);
    pAlive[endPos + nbPending] = hash_details::kEndByte;
    this->_end = static_cast<SizeType>(endPos + nbPending);
    for (std::size_t i = 0; i < nbPending; ++i) {
      indexPosition(static_cast<SizeType>(endPos + i), pPending[i].hash);
    }
    _size = static_cast<SizeType>(newSize);
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
  }

  /// Rebuilds the index with 'nbGroups' groups. The first storage of a dense table has at least 'minCapacity' slots.
  void regrowIndex(std::size_t nbGroups, [[maybe_unused]] SizeType minCapacity = 0) {
    if constexpr (kFlat) {
      rehashFlat(nbGroups);
    } else if (isSmall()) {
      leaveSmall(std::max(minCapacity, SmallGrowthCapacity()), nbGroups);
    } else {
      growDenseTo(nbGroups, hasIndex() ? SizeType{0} : std::max(minCapacity, NextCapacity(0)));
    }
  }

  /// Relocates flat elements to a new index of 'nbGroups' groups (tracking '*ppFollowed' when kFollows).
  template <bool kFollows = false>
  AMC_HASHTABLE_NOINLINE void rehashFlat(std::size_t nbGroups, [[maybe_unused]] const SlotT** ppFollowed = nullptr) {
    Group* const pOldGroups = _pGroups;
    SlotT* const pOldSlots = heap().pSlots;
    const SizeType oldMask = heap().mask;
    const bool hadIndex = hasIndex();
    const std::uint64_t spread = spreadSalt();
    Group* const pGroups = allocateIndex(nbGroups);
    SlotT* const pSlots = SlotsOf<SlotT>(pGroups, nbGroups);
    const std::size_t mask = nbGroups - 1U;

    [[maybe_unused]] const SlotT* pMoved = nullptr;
    const auto moveTo = [&](const SlotT& src, SlotT* pDst) AMC_HASHTABLE_INLINE_LAMBDA {
      if constexpr (hash_details::kAsanAnnotations) {
        hash_details::CopySlotBytesPreservingPoison(pDst, &src, sizeof(SlotT));
        hash_details::ReannotateElements(pDst, &hash_details::kEndByte, 1U);
      } else {
        std::memcpy(static_cast<void*>(pDst), static_cast<const void*>(&src), sizeof(SlotT));
      }
      if constexpr (kFollows) {
        if (&src == *ppFollowed) {
          pMoved = pDst;
        }
      }
    };
    AMC_TRY {
      if (nbGroups == 2U * (std::size_t{oldMask} + 1U) && nbGroups > kPrefetchMinGroups) {
        // The lookups prefetch the preferred blocks: the lanes are not kept. The empty ones of the two groups which
        // receive the elements at home are tracked, instead of loading headers just written.
        const unsigned int oldShift = hash_details::CountTrailingZeros(std::size_t{oldMask} + 1U);
        for (std::size_t g = 0; g <= oldMask; ++g) {
          LaneMask empties[2] = {pGroups[g].matchEmpty(), pGroups[g + oldMask + 1U].matchEmpty()};
          for (LaneMask full = pOldGroups[g].matchFull(); full != 0; full &= full - 1U) {
            const std::size_t oldLane = hash_details::FirstLaneIndex(full);
            const SlotT& src = pOldSlots[g * kLanes + oldLane];
            const std::uint64_t h = hashWith(KeyOf(src), spread);
            GroupLane at{static_cast<std::size_t>(h) & mask, 0};
            const std::size_t k = at.g >> oldShift;
            if ((at.g & oldMask) == g && empties[k] != 0) {
              const LaneMask lanes = TableBase::PreferBlock<kNbBlocks>(empties[k], h);
              at.lane = hash_details::FirstLaneIndex(lanes);
              empties[k] ^= lanes & (LaneMask{0} - lanes);
              assert(pOldGroups[g].bytes[oldLane] == FingerprintOf(h) && "did the hash of the key change?");
              pGroups[at.g].bytes[at.lane] = pOldGroups[g].bytes[oldLane];
            } else {
              at = FreeLane<kGroupStride, kNbBlocks>(pGroups, h, mask);
              if ((at.g & oldMask) == g) {
                empties[at.g >> oldShift] &= ~(LaneMask{1} << (at.lane * hash_details::kLaneStride));
              }
            }
            moveTo(src, pSlots + at.g * kLanes + at.lane);
          }
        }
      } else if (hadIndex) {
        // In an index which grows, the elements at home keep their lanes, unless one from another group took it: they
        // do not wait for each other. Not when the lookups prefetch the preferred blocks.
        const bool keepsLanes = mask > oldMask && nbGroups <= kPrefetchMinGroups;
        for (std::size_t g = 0; g <= oldMask; ++g) {
          for (LaneMask full = pOldGroups[g].matchFull(); full != 0; full &= full - 1U) {
            const std::size_t lane = hash_details::FirstLaneIndex(full);
            const SlotT& src = pOldSlots[g * kLanes + lane];
            const std::uint64_t h = hashWith(KeyOf(src), spread);
            GroupLane at{static_cast<std::size_t>(h) & mask, lane};
            if (keepsLanes && (at.g & oldMask) == g && pGroups[at.g].bytes[lane] == 0) {
              assert(pOldGroups[g].bytes[lane] == FingerprintOf(h) && "did the hash of the key change?");
              pGroups[at.g].bytes[lane] = pOldGroups[g].bytes[lane];
            } else {
              // whole headers are stored, from which the next load of the same group can forward
              at = FreeLane<kGroupStride, kNbBlocks, true, true>(pGroups, h, mask);
            }
            moveTo(src, pSlots + at.g * kLanes + at.lane);
          }
        }
      }
    } AMC_CATCH_ALL {
      deallocateIndex(pGroups, nbGroups);
      AMC_RETHROW;
    }
    _pGroups = pGroups;
    heap().pSlots = pSlots;
    heap().mask = static_cast<SizeType>(mask);
    heap().maxSize = MaxSizeFor(nbGroups, _maxLoad);
    if (hadIndex) {
      deallocateIndex(pOldGroups, std::size_t{oldMask} + 1U);
    }
    if constexpr (kFollows) {
      *ppFollowed = pMoved;
    }
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
  }

  void installIndex(Group* pGroups, std::size_t nbGroups, bool hadIndex) noexcept {
    if (hadIndex) {
      deallocateIndex(_pGroups, groupCount());
    }
    _pGroups = pGroups;
    heap().mask = static_cast<SizeType>(nbGroups - 1U);
    heap().maxSize = MaxSizeFor(nbGroups, _maxLoad);
  }

  /// Moves the inline elements to a heap storage of capacity 'newCap' indexed by 'nbGroups' groups.
  template <class PlaceNew = NoNewElement>
  void leaveSmall(SizeType newCap, std::size_t nbGroups, PlaceNew placeNew = PlaceNew()) {
    assert((!kSaltsHash || _salt != 0) &&
           "leaveSmall: the salt must be drawn before the keys are hashed (see drawSmallSalt)");

    IndexGuard indexGuard(*this, buildIndex(*this, nbGroups), nbGroups);  // hashes before any move
    const SizeType first = NextElement(aliveBytes(), 0);
    SlotT* const pHeap = allocateStorage(newCap);
    moveStorageTo(pHeap, newCap, placeNew);
    startHeapStorage(HeapT{pHeap, MaxSizeFor(nbGroups, _maxLoad), static_cast<SizeType>(nbGroups - 1U), newCap, first});
    _pGroups = indexGuard.release();
    AMC_ASAN_ANNOTATE(if constexpr (std::is_same<PlaceNew, NoNewElement>::value) { poisonFreeSlots(); })
  }

  /// Frees the index and the heap storage, whose elements (at most N) move back into the inline storage.
  void releaseHeap() {
    if constexpr (N == 0) {
      destroyAndDeallocate();
      resetStorage();
    } else if (!isSmall()) {
      const HeapT old = heap();
      const std::uint8_t* const pOldAlive = aliveBytes();
      startInlineStorage();
      AMC_ASAN_ANNOTATE(unpoisonInline(_size));
      moveCompacted(old.pSlots, pOldAlive, reinterpret_cast<SlotT*>(this->_in.slots), [&] { startHeapStorage(old); });
      deallocateIndex(_pGroups, std::size_t{old.mask} + 1U);
      deallocateStorage(old.pSlots, old.cap);
      _pGroups = nullptr;
      resetPositions(kInlineCapacity);
    }
  }

  /// Moves the elements of an indexed table to a storage of as many slots, indexed by 'nbGroups' groups.
  void compact(std::size_t nbGroups) {
    // hashes before any move: a throwing hash leaves the table intact even when MovesMayCorrupt
    IndexGuard indexGuard(*this, buildIndex<true>(*this, nbGroups), nbGroups);
    SlotT* const pNewSlots = allocateStorage(_size);
    moveCompacted(elems(), aliveBytes(), pNewSlots, [&] { deallocateStorage(pNewSlots, _size); });
    deallocateStorage(heap().pSlots, heap().cap);
    installIndex(indexGuard.release(), nbGroups, true);
    heap().pSlots = pNewSlots;
    heap().cap = _size;
    heap().first = 0;
    resetPositions(_size);
  }

  // Insertion

  template <class Count>
  void reserveFor(Count count) {
    AMC_HASHTABLE_CHECKS(const KeptReservation kept(*this));
    if (count > 0 && static_cast<std::uintmax_t>(count) <= static_cast<std::uintmax_t>(indexedMaxSize())) {
      reserve(static_cast<size_type>(count));
    }
  }

  /// Size to grow for before inserting 'count' distinct keys of a flat table of the same salt, or 0 for no growth.
  /// The absent keys are estimated from the first ones: in hash order, they are a random sample.
  template <class It>
  std::uintmax_t sizeToGrowBefore(It it, std::uintmax_t count) const {
    constexpr std::uintmax_t kNbSampled = 256;
    const std::uintmax_t maxSize = heap().maxSize;
    std::uintmax_t newSize = std::uintmax_t{_size} + count;
    if (newSize <= maxSize) {
      return 0;
    }
    if (count >= 4U * kNbSampled) {
      std::uintmax_t nbAbsent = 0;
      for (std::uintmax_t i = 0; i < kNbSampled; ++i, ++it) {
        if (findSlot(Types::KeyOfArg(*it)) == nullptr) {
          ++nbAbsent;
        }
      }
      newSize = std::max(count, std::uintmax_t{_size} + count / kNbSampled * nbAbsent);
    } else if (count <= maxSize) {
      return 0;
    }
    if (count <= maxSize && newSize <= maxSize + maxSize / 8U) {
      return 0;  // too few to pile up
    }
    return std::min(newSize, std::uintmax_t{indexedMaxSize()});
  }

  /// Pre-reserves for a flat-iterator range (distinct keys) to avoid growth and same-salt home-group clustering.
  template <class It>
  void reserveForFlatRange(const It& first, const It& last) {
    using V = typename std::iterator_traits<It>::value_type;
    const std::size_t count = hash_details::FlatRangeSize(first, last);
    if constexpr ((kIsMap && hash_details::IsPairWithKeyArg<Key, V>::value) ||
                  (!kIsMap && hash_details::IsSingleKey<Key, V>::value)) {
      if (hasIndex() && count != 0) {
        reserveFor(sizeToGrowBefore(first, count));
        return;
      }
    }
    if (count > _size) {
      reserveFor(count);
    }
  }

  /// Fills a new table without index from a sized range with the estimate of its distinct keys, as insert() does, and
  /// at least 'bucketCount' buckets: room for all the elements would stay allocated when most of them are duplicates.
  template <class It, class Sentinel, class Count>
  void constructFromSized(It first, [[maybe_unused]] Sentinel last, Count count, size_type bucketCount) {
    if constexpr (hash_details::kUnwrapsToPointer<It>) {
      const auto pFirst = hash_details::FirstAddress(first, count);
      constructFromSized(pFirst, pFirst + count, count, bucketCount);
    } else {
      insertEstimating(std::move(first), std::move(last), count, bucketCount);
    }
  }

  /// Indexes a new table (empty, without index) for 'count' elements and at least 'minBuckets' buckets.
  void reserveEmpty(size_type count, size_type minBuckets) {
    if (isSmall()) {
      drawSmallSalt();
    }
    regrowIndex(GroupCountForBuckets(count, minBuckets, _maxLoad, kMaxGroupCount), count);
  }

  /// Inserts a sized/random-access range into an unindexed or new table: reserves directly below kEstimatedRange,
  /// otherwise probes two slices to estimate distinct keys (EstimatedNewKeys) and shrinks if < 25 % full. With
  /// 'minBuckets', the table is new and keeps at least that many buckets.
  template <class It, class Sentinel, class Count>
  void insertEstimating(It first, Sentinel last, Count count, size_type minBuckets = 0) {
    AMC_HASHTABLE_CHECKS(const KeptReservation kept(*this));
    std::uintmax_t remaining = static_cast<std::uintmax_t>(count);
    const std::uintmax_t maxSize = static_cast<std::uintmax_t>(indexedMaxSize());
    if constexpr (N > 0) {
      for (; isSmall() && minBuckets == 0; ++first, --remaining) {
        if (first == last) {
          return;
        }
        auto&& v = *first;
        using V = decltype(v);
        if constexpr ((kIsMap && hash_details::IsPairWithKeyArg<Key, V>::value) ||
                      (!kIsMap && hash_details::IsSingleKey<Key, V>::value)) {
          if (_size == kInlineCapacity && remaining < kEstimatedRange) {
            const Key& key = Types::KeyOfArg(v);
            if (findInline(key) == nullptr) {
              if (std::uintmax_t{_size} + remaining <= maxSize) {
                reserve(static_cast<size_type>(_size + remaining));
              }
              findOrInsert(key, std::forward<V>(v));
            }
            continue;
          }
        }
        emplace(std::forward<V>(v));
      }
    }
    const std::uintmax_t sliceLength = remaining >= kEstimatedRange ? remaining / kRangeSlices : 0;
    const std::uintmax_t probed = _size + (sliceLength != 0 ? 2U * sliceLength : remaining);
    std::uintmax_t reserved = 0;
    if (minBuckets != 0) {
      reserveEmpty(probed <= maxSize ? static_cast<size_type>(probed) : size_type{0}, minBuckets);
    }
    if (probed <= maxSize) {
      reserve(static_cast<size_type>(probed));
      reserved = probed;
      if (sliceLength != 0) {
        // without duplicates in the first slice, all the elements are expected to be new
        std::uintmax_t nbNew = 0;
        const auto insertSlice = [&] {
          const std::uintmax_t sizeBefore = _size;
          first = insertEach(std::move(first), last, sliceLength);
          remaining -= sliceLength;
          return _size - sizeBefore;
        };
        const std::uintmax_t nbNewFirst = insertSlice();
        if (nbNewFirst == sliceLength) {
          nbNew = remaining;
        } else {
          const std::uintmax_t nbNewSecond = insertSlice();
          nbNew = EstimatedNewKeys(nbNewFirst, nbNewSecond, sliceLength, remaining);
        }
        reserved = std::max(probed, std::min<std::uintmax_t>(_size + nbNew, maxSize));
        reserve(static_cast<size_type>(reserved));
      }
    }
    insertEach(std::move(first), last, remaining);
    if (std::uintmax_t{_size} * 4U < reserved) {
      shrinkToFit(minBuckets);
    }
  }

  /// Size up to which new elements are inserted without growing nor relocating (0 if unindexed or dense has holes).
  SizeType batchEnd() const noexcept {
    if (!hasIndex()) {
      return 0;
    }
    SizeType end = heap().maxSize;
    if constexpr (!kFlat) {
      end = this->_freeHead == kNone ? std::min(end, heap().cap) : SizeType{0};
    }
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
    if (hash_details::checksPolicy != hash_details::ChecksPolicy::kNever) {
      end = std::min(end, _reserved);
    }
#endif
    return end;
  }

  /// Constructs an element of hash 'h' in an empty flat slot, or in a dense one past the end.
  template <class... Args>
  AMC_HASHTABLE_INLINE void constructIn(SlotT& slot, [[maybe_unused]] std::uint64_t h, Args&&... args) {
    AMC_ASAN_ANNOTATE(const SlotAnnotation annotation(*this, slot));
    constructElement(slot, std::forward<Args>(args)...);
    if constexpr (kCacheHash) {
      slot.hash = h;
    }
  }

  /// Batch::insert past the home group.
  template <class ArgRef>
  AMC_HASHTABLE_NOINLINE void insertPastHomeInBatch(KeyParam<Key> key, std::uint64_t h, ArgRef v) {
    const Placement placement = findOrPlace<Key>(key, h);
    if (placement.pSlot == nullptr) {
      if constexpr (kFlat) {
        constructIn(*flatSlotAt(placement.pByte), h, std::forward<ArgRef>(v));
      } else {
        constructIn(heap().pSlots[_size], h, std::forward<ArgRef>(v));
        PositionAt(placement.pByte) = _size;
      }
      commitByte(placement.pByte, h);
      ++_size;
    }
  }

  /// Inserts elements up to batchEnd(), with copies of the members of the table, which the byte writes would reload.
  /// Its size and its dense occupancy bytes are written at the end or after an exception.
  struct Batch : hash_details::NonCopyable {
    AMC_HASHTABLE_INLINE explicit Batch(HashTable& t) noexcept : table(t), maxSize(t.batchEnd()) { load(); }

    AMC_HASHTABLE_INLINE ~Batch() {
      if constexpr (!kFlat) {
        if (size != table._end) {
          std::uint8_t* const pAlive = AliveOf(pSlots, table.heap().cap);
          std::memset(pAlive + table._end, hash_details::kAliveByte, static_cast<std::size_t>(size - table._end));
          pAlive[size] = hash_details::kEndByte;
          table._end = size;
        }
      }
      table._size = size;
    }

    bool isFull() const noexcept { return size == maxSize; }

    /// Inserts 'v' of key 'key' if absent. kStoreHeader: for the small indexes, whose groups are soon loaded again.
    template <bool kStoreHeader, class V>
    AMC_HASHTABLE_INLINE void insert(const Key& key, std::uint64_t h, V&& v) {
      const std::size_t home = static_cast<std::size_t>(h) & mask;
      const std::uint8_t topByte = hash_details::TopByteOf(h);
      Group& group = GroupAt<kGroupStride>(pGroups, home);
      Group::Loaded loaded;
      LaneMask m = group.loadAndMatch<kFlat>(topByte, loaded);
      if (table.findInGroup(pSlots, group, home, m, key, h) != nullptr) {
        return;
      }
      if (AMC_LIKELY(group.counter(topByte) == 0)) {
        const LaneMask empties = group.matchEmpty(loaded);
        if (AMC_LIKELY(hash_details::AnyLane(empties))) {
          const std::size_t lane = hash_details::FirstLaneIndex(TableBase::PreferBlock<kNbBlocks>(empties, h));
          if constexpr (kFlat) {
            table.constructIn(pSlots[home * kLanes + lane], h, std::forward<V>(v));
          } else {
            table.constructIn(pSlots[size], h, std::forward<V>(v));
            PositionsOf(group)[lane] = size;
          }
          if constexpr (kStoreHeader) {
            group.setLane(loaded, lane);
          } else {
            group.bytes[lane] = FingerprintOf(h);
          }
          ++size;
          return;
        }
      }
      table._size = size;
      table.template insertPastHomeInBatch<V&&>(key, h, std::forward<V>(v));
      load();
    }

    /// Also called after an insertion past the home group, rather than keeping the members in registers across it.
    AMC_HASHTABLE_INLINE void load() noexcept {
      pGroups = table._pGroups;
      pSlots = table.heap().pSlots;
      mask = table.heap().mask;
      size = table._size;
    }

    HashTable& table;
    Group* pGroups;
    SlotT* pSlots;
    std::size_t mask;
    SizeType size;
    const SizeType maxSize;
  };

  /// Inserts up to 'maxCount' elements from [first, last), with insertEachAhead into a large index. Dense tables
  /// without holes use room-bounded batches; flat ones stay on findOrInsert to avoid branch regressions.
  template <class It, class Sentinel>
  AMC_HASHTABLE_NOINLINE It insertEach(It first, Sentinel last, std::uintmax_t maxCount) {
    using Ref = decltype(*first);
    constexpr bool kDirectKey = (kIsMap && hash_details::IsPairWithKeyArg<Key, Ref>::value) ||
                                (!kIsMap && hash_details::IsSingleKey<Key, Ref>::value);
    if constexpr (kCounted<It, Sentinel>) {
      if (maxCount < static_cast<std::uintmax_t>(last - first)) {
        last = first + static_cast<typename std::iterator_traits<It>::difference_type>(maxCount);
      }
    }
    if constexpr (N > 0 && kDirectKey) {
      // until the table leaves its inline storage, which draws its salt
      for (; isSmall() && HasMore(maxCount, first, last); --maxCount, ++first) {
        auto&& v = *first;
        findOrInsert(Types::KeyOfArg(v), std::forward<decltype(v)>(v));
      }
    }
    // the salt read once: the writes of each insertion would reload it
    [[maybe_unused]] const std::uint64_t spread = spreadSalt();
    while (HasMore(maxCount, first, last)) {
      if constexpr (hash_details::HashesAhead<Key, T, Hash, It, Sentinel>()) {
        if (!isSmall() && groupCount() >= kInsertLookAheadMinGroups) {
          return insertEachAhead(first, last, kCounted<It, Sentinel> ? 0 : maxCount);
        }
      }
      if constexpr (!kFlat && kDirectKey) {
        if (_size < batchEnd()) {
          Batch batch(*this);
          for (; !batch.isFull() && HasMore(maxCount, first, last); --maxCount, ++first) {
            auto&& v = *first;
            const Key& key = Types::KeyOfArg(v);
            batch.template insert<true>(key, hashWith(key, spread), std::forward<decltype(v)>(v));
          }
          continue;
        }
      }
      auto&& v = *first;
      if constexpr (!kDirectKey) {
        emplace(std::forward<decltype(v)>(v));
      } else {
        const Key& key = Types::KeyOfArg(v);
        findOrInsert(HashedKey{key, hashWith(key, spread)}, std::forward<decltype(v)>(v));
      }
      ++first;
      --maxCount;
    }
    return first;
  }

  /// insertEach into a large index: hashes kIndexLookAhead keys ahead, to prefetch their home groups.
  template <class It, class Sentinel>
  AMC_HASHTABLE_NOINLINE It insertEachAhead(It first, Sentinel last, std::uintmax_t maxCount) {
    std::uint64_t hashes[kIndexLookAhead];
    const std::uint64_t spread = spreadSalt();
    It ahead = first;
    for (unsigned int i = 0; i != kIndexLookAhead && HasMore(maxCount, ahead, last); ++i, --maxCount, ++ahead) {
      hashes[i] = hashWith(Types::KeyOfArg(*ahead), spread);
      prefetchHome(hashes[i]);
    }
    unsigned int k = 0;
    // The hash of the element at 'first', replaced in the ring by the one of the element at 'ahead'.
    const auto nextHash = [&](const Group* pGroups, const SlotT* pSlots, std::size_t mask) AMC_HASHTABLE_INLINE_LAMBDA {
      const std::uint64_t h = hashes[k];
      if (HasMore(maxCount, ahead, last)) {
        const std::uint64_t hashAhead = hashWith(Types::KeyOfArg(*ahead), spread);
        hashes[k] = hashAhead;
        PrefetchHomeWith(pGroups, pSlots, mask, hashAhead);
        --maxCount;
        ++ahead;
      }
      k = (k + 1U) & (kIndexLookAhead - 1U);
      return h;
    };
    while (first != ahead) {
      if (_size < batchEnd()) {
        Batch batch(*this);
        if constexpr (kCounted<It, Sentinel>) {
          // While keys remain ahead, kIndexLookAhead hashes wait: 'ahead' needs neither a test nor a register.
          if (ahead != last) {
            constexpr auto kAhead = static_cast<typename std::iterator_traits<It>::difference_type>(kIndexLookAhead);
            for (const It stop = last - kAhead; !batch.isFull() && first != stop; ++first) {
              const std::uint64_t h = hashes[k];
              hashes[k] = hashWith(Types::KeyOfArg(*(first + kAhead)), spread);
              PrefetchHomeWith(batch.pGroups, batch.pSlots, batch.mask, hashes[k]);
              k = (k + 1U) & (kIndexLookAhead - 1U);
              auto&& v = *first;
              batch.template insert<false>(Types::KeyOfArg(v), h, std::forward<decltype(v)>(v));
            }
            ahead = first + kAhead;
          }
        }
        for (; !batch.isFull() && first != ahead; ++first) {
          const std::uint64_t h = nextHash(batch.pGroups, batch.pSlots, batch.mask);
          auto&& v = *first;
          batch.template insert<false>(Types::KeyOfArg(v), h, std::forward<decltype(v)>(v));
        }
      } else {
        const std::uint64_t h = nextHash(_pGroups, heap().pSlots, heap().mask);
        auto&& v = *first;
        findOrInsert<true>(HashedKey{Types::KeyOfArg(v), h}, std::forward<decltype(v)>(v));
        ++first;
      }
    }
    return first;
  }

  /// Builds an element of hash 'h' for the free lane at 'pByte', whose fingerprint is not written yet.
  template <class... Args>
  AMC_HASHTABLE_INLINE SlotT* constructForByte(std::uint8_t* pByte, [[maybe_unused]] std::uint64_t h, Args&&... args) {
    SlotT* pSlot;
    if constexpr (kFlat) {
      pSlot = flatSlotAt(pByte);
      constructIn(*pSlot, h, std::forward<Args>(args)...);
    } else {
      const FreePosition fp = peekFreePosition();
      pSlot = constructAtFreePosition(fp, std::forward<Args>(args)...);
      PositionAt(pByte) = fp.pos;
    }
    if constexpr (kCacheHash) {
      pSlot->hash = h;
    }
    return pSlot;
  }

  template <class... Args>
  AMC_HASHTABLE_INLINE SlotT* insertAbsentNoGrowth(std::uint64_t h, Args&&... args) {
    SlotT* pSlot;
    if constexpr (kFlat) {
      std::uint8_t* const pByte = freeByte(h);
      pSlot = constructForByte(pByte, h, std::forward<Args>(args)...);
      commitByte(pByte, h);
    } else {
      const FreePosition fp = peekFreePosition();
      pSlot = constructAtFreePosition(fp, std::forward<Args>(args)...);
      indexPosition(fp.pos, h);
      if constexpr (kCacheHash) {
        pSlot->hash = h;
      }
    }
    ++_size;
    return pSlot;
  }

  /// Calls 'place' with the moveStorageTo callback building the new element at 'pos': after the other ones, or before
  /// if they move and it may be built from one of them (kFromTable).
  template <bool kFromTable, class Build, class Place>
  void placeBuilt(SizeType pos, const Build& build, Place place) {
    if constexpr (kFromTable && hash_details::MovesWithKeyCopy<Key, T>::value) {
      struct BuiltFirst : PlacedFirst {
        bool holds(SizeType p) const noexcept { return p == newPos; }
        void fill(SlotT* pSlots) const { (*pBuild)(pSlots[newPos]); }
        void undo(SlotT* pSlots) const noexcept { pTable->destroyElement(pSlots[newPos]); }

        HashTable* pTable;
        const Build* pBuild;
        SizeType newPos;
      };
      place(BuiltFirst{{}, this, &build, pos});
    } else {
      place([&build, pos](SlotT* pSlots) { build(pSlots[pos]); });
    }
  }

  /// Grows (or relocates for checks) and constructs the new element in place before destroying old elements.
  /// kFromTable: the arguments may refer to elements of this table.
  template <bool kFromTable, class... Args>
  AMC_HASHTABLE_NOINLINE SlotT* growAndBuild(std::uint64_t h, Args&&... args) {
    const auto build = [&](SlotT& s) { constructElement(s, std::forward<Args>(args)...); };
    SlotT* pSlot;
    if (storageFull()) {
      const SizeType pos = this->_end;
      placeBuilt<kFromTable>(pos, build, [&](const auto& placeNew) { grow(placeNew); });
      pSlot = heap().pSlots + pos;
      commitFreePosition(FreePosition{pos, kNone, false});
      AMC_ASAN_ANNOTATE(poisonFreeSlots());
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
    } else if (!needsGrowth()) {
      pSlot = relocateBuildingForChecks<kFromTable>(build);
#endif
    } else {
      const std::size_t nbGroups = growthGroupCount(std::uintmax_t{_size} + 1U);
      IndexGuard indexGuard(*this, buildIndex(*this, nbGroups), nbGroups);
      pSlot = constructInFreePosition(std::forward<Args>(args)...);
      installIndex(indexGuard.release(), nbGroups, true);
    }
    indexPosition(static_cast<SizeType>(pSlot - elems()), h);
    if constexpr (kCacheHash) {
      pSlot->hash = h;
    }
    ++_size;
    return pSlot;
  }

  /// Inserts an absent element from an external source (node handle, merge), growing before moving from it.
  template <class HashFn, class... Args>
  AMC_HASHTABLE_INLINE SlotT* insertAbsentGrowingFirst(HashFn hashFn, Args&&... args) {
    if constexpr (N > 0) {
      if (isSmall()) {
        if (this->_freeHead != kNone || this->_end < kInlineCapacity) {  // as in findOrInsert
          SlotT* pSlot = constructInFreePosition(std::forward<Args>(args)...);
          ++_size;
          return pSlot;
        }
        drawSmallSalt();
      }
    }
    const std::uint64_t h = hashFn();
    if (isSmall() || needsGrowth() AMC_HASHTABLE_CHECKS(|| movesForChecks(h))) {
      if constexpr (BuildsOnGrowth<>::value) {
        return growAndBuild<false>(h, std::forward<Args>(args)...);
      } else if constexpr (BuildsNothrow<Args&&...>()) {
        grow();
      } else if constexpr (std::is_same<void(Args...), void(Aside&)>::value) {
        return growAndRelocate(h, args...);
      } else {
        // built first: if it throws, the table has not grown
        Aside aside(*this, std::forward<Args>(args)...);
        return growAndRelocate(h, aside);
      }
    }
    return insertAbsentNoGrowth(h, std::forward<Args>(args)...);
  }

  /// Finds 'key' or inserts from 'args'. Home-group lookup/insert is inlined; overflow and growth stay out of line
  /// without taking references to register-held arguments (ArgsInRegisters). kPrefetched: as for findInIndex.
  template <bool kPrefetched = false, class K, class... Args>
  AMC_HASHTABLE_INLINE std::pair<SlotT*, bool> findOrInsert(const K& key, Args&&... args) {
    if constexpr (N > 0) {
      if (isSmall()) {
        if (SlotT* pSlot = findInline(key)) {
          return {pSlot, false};
        }
        // rather than the size: findInline and peekFreePosition read these members
        if (this->_freeHead != kNone || this->_end < kInlineCapacity) {
          SlotT* pSlot = constructInFreePosition(std::forward<Args>(args)...);
          ++_size;
          return {pSlot, true};
        }
        return {insertGrowing(firstIndexHash<K>(key), std::forward<Args>(args)...), true};
      }
    }

    const std::uint64_t h = hashOf(key);
    const std::size_t mask = heap().mask;
    const std::size_t home = static_cast<std::size_t>(h) & mask;

    if constexpr (!kPrefetched) {
      prefetchFor(heap().pSlots, home, h, mask);
    }

    const std::uint8_t topByte = hash_details::TopByteOf(h);
    Group& group = groupAt(home);
    Group::Loaded loaded;
    LaneMask m = group.loadAndMatch<kFlat>(topByte, loaded);
    if (SlotT* const pSlot = findInGroup(heap().pSlots, group, home, m, key, h)) {
      return {pSlot, false};
    }

    // Fast path: no overflow for this class, room available, and home group has an empty slot.
    if (AMC_LIKELY(group.counter(topByte) == 0 && !needsGrowth() AMC_HASHTABLE_CHECKS(&&!movesForChecks(h)))) {
      const LaneMask empties = group.matchEmpty(loaded);
      if (AMC_LIKELY(hash_details::AnyLane(empties))) {
        const std::size_t lane = hash_details::FirstLaneIndex(TableBase::PreferBlock<kNbBlocks>(empties, h));
        SlotT* pSlot;
        if constexpr (kFlat) {
          pSlot = heap().pSlots + home * kLanes + lane;
          constructIn(*pSlot, h, std::forward<Args>(args)...);
        } else {
          const FreePosition fp = peekFreePosition();
          pSlot = constructAtFreePosition(fp, std::forward<Args>(args)...);
          PositionsOf(group)[lane] = fp.pos;
        }
        if constexpr (kCacheHash) {
          pSlot->hash = h;
        }
        // The whole header, from which the next load of this group can forward.
        group.setLane(loaded, lane);
        ++_size;
        return {pSlot, true};
      }
    }

    // Keep ArgsInRegisters out of out-of-line calls so the caller does not spill them to memory.
    if constexpr (hash_details::ArgsInRegisters<Args...>::value) {
      const Placement placement = findOrPlace<K>(key, h);
      if (placement.pSlot != nullptr) {
        return {placement.pSlot, false};
      }
      if (AMC_UNLIKELY(placement.pByte == nullptr)) {
        return {insertGrowing(h, std::forward<Args>(args)...), true};
      }
      AMC_ASSUME(heap().pSlots != nullptr);
      SlotT* const pSlot = constructForByte(placement.pByte, h, std::forward<Args>(args)...);
      commitPlacement(placement.pByte, h);
      ++_size;
      return {pSlot, true};
    } else {
      return insertPastHome<K, Args&&...>(key, h, std::forward<Args>(args)...);
    }
  }

  AMC_HASHTABLE_NOINLINE void commitPlacement(std::uint8_t* pByte, std::uint64_t h) noexcept { commitByte(pByte, h); }

  template <class K, class... ArgRefs>
  AMC_HASHTABLE_NOINLINE std::pair<SlotT*, bool> insertPastHome(KeyParam<K> key, std::uint64_t h, ArgRefs... args) {
    const Placement placement = findOrPlace<K>(key, h);
    if (placement.pSlot != nullptr) {
      return {placement.pSlot, false};
    }
    if (AMC_UNLIKELY(placement.pByte == nullptr)) {
      return {insertGrowingInline(h, std::forward<ArgRefs>(args)...), true};
    }
    SlotT* const pSlot = constructForByte(placement.pByte, h, std::forward<ArgRefs>(args)...);
    commitByte(placement.pByte, h);
    ++_size;
    return {pSlot, true};
  }

  template <class K>
  AMC_HASHTABLE_NOINLINE Placement findOrPlace(KeyParam<K> key, std::uint64_t h) const {
    const std::size_t g = static_cast<std::size_t>(h) & heap().mask;
    const std::uint8_t topByte = hash_details::TopByteOf(h);
    if (groupAt(g).counter(topByte) != 0) {
      if (SlotT* pSlot = findPastHome(key, h, g, topByte).first) {
        return {pSlot, nullptr};
      }
    }
    if (needsGrowth() AMC_HASHTABLE_CHECKS(|| movesForChecks(h))) {
      return {nullptr, nullptr};
    }
    return {nullptr, freeByte(h)};
  }

  template <class... Args>
  AMC_HASHTABLE_INLINE SlotT* insertGrowing(std::uint64_t h, Args&&... args) {
    if constexpr (hash_details::ArgsInRegisters<Args...>::value) {
      return insertGrowingInline(h, std::forward<Args>(args)...);
    } else {
      return growWith<Args&&...>(h, std::forward<Args>(args)...);
    }
  }

  template <class... ArgRefs>
  AMC_HASHTABLE_NOINLINE SlotT* growWith(std::uint64_t h, ArgRefs... args) {
    return insertGrowingInline(h, std::forward<ArgRefs>(args)...);
  }

  template <class... Args>
  AMC_HASHTABLE_INLINE SlotT* insertGrowingInline(std::uint64_t h, Args&&... args) {
    if constexpr (BuildsOnGrowth<>::value) {
      return growAndBuild<true>(h, std::forward<Args>(args)...);
    } else if constexpr (std::is_same<void(Args...), void(Aside&)>::value) {
      return growAndRelocate(h, args...);
    } else {
      Aside aside(*this, std::forward<Args>(args)...);
      return growAndRelocate(h, aside);
    }
  }

  AMC_HASHTABLE_NOINLINE SlotT* growAndRelocate(std::uint64_t h, Aside& aside) {
    grow();
    return insertAbsentNoGrowth(h, aside);
  }

  template <class K, class... Args>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> tryEmplace(K&& key, Args&&... args) {
    const std::pair<SlotT*, bool> ret =
        findOrInsert(key, std::piecewise_construct, std::forward_as_tuple(std::forward<K>(key)),
                     std::forward_as_tuple(std::forward<Args>(args)...));
    return {iteratorTo(ret.first), ret.second};
  }

  void checkBuiltKey([[maybe_unused]] const std::pair<iterator, bool>& ret, [[maybe_unused]] std::uint64_t h) const {
    assert((!ret.second || static_cast<std::uint64_t>(this->hashFn()(Types::KeyOf(*ret.first))) == h) &&
           "heterogeneous insertion: the key built from the argument does not have its hash");
  }

  /// Spelled out in each heterogeneous insertion: through a helper taking a lambda, Clang may call the insertion out
  /// of line.
  template <class K, class... Args>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> tryEmplaceFrom(K&& key, Args&&... args) {
    if constexpr (hash_details::ChecksBuiltKey<Key, Hash, K>()) {
      const auto h = static_cast<std::uint64_t>(this->hashFn()(key));
      const std::pair<iterator, bool> ret = tryEmplace(std::forward<K>(key), std::forward<Args>(args)...);
      checkBuiltKey(ret, h);
      return ret;
    } else {
      return tryEmplace(std::forward<K>(key), std::forward<Args>(args)...);
    }
  }

  template <class K, class Obj>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insertOrAssignFrom(K&& key, Obj&& obj) {
    if constexpr (hash_details::ChecksBuiltKey<Key, Hash, K>()) {
      const auto h = static_cast<std::uint64_t>(this->hashFn()(key));
      const std::pair<iterator, bool> ret = insertOrAssign(std::forward<K>(key), std::forward<Obj>(obj));
      checkBuiltKey(ret, h);
      return ret;
    } else {
      return insertOrAssign(std::forward<K>(key), std::forward<Obj>(obj));
    }
  }

  template <class K>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insertKey(K&& key) {
    const std::pair<SlotT*, bool> ret = findOrInsert(key, std::forward<K>(key));
    return {iteratorTo(ret.first), ret.second};
  }

  template <class K>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insertKeyFrom(K&& key) {
    if constexpr (hash_details::ChecksBuiltKey<Key, Hash, K>()) {
      const auto h = static_cast<std::uint64_t>(this->hashFn()(key));
      const std::pair<iterator, bool> ret = insertKey(std::forward<K>(key));
      checkBuiltKey(ret, h);
      return ret;
    } else {
      return insertKey(std::forward<K>(key));
    }
  }

#ifdef AMC_NONSTD_FEATURES
  template <class K, class... Args>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> tryEmplaceHashed(HashResult hash, K&& key, Args&&... args) {
    assert(hash == this->hashFn()(key) && "try_emplace_hashed: 'hash' is not the hash of the key");
    if (isSmall()) {
      drawSmallSalt();  // salt must be drawn before mixing 'hash'
    }
    const std::pair<SlotT*, bool> ret =
        findOrInsert(HashedKey{key, hash_details::MixHash<Hash, kFlat>(hash, spreadSalt())}, std::piecewise_construct,
                     std::forward_as_tuple(std::forward<K>(key)), std::forward_as_tuple(std::forward<Args>(args)...));
    return {iteratorTo(ret.first), ret.second};
  }
#endif

  template <class K, class Obj>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insertOrAssign(K&& key, Obj&& obj) {
    const std::pair<SlotT*, bool> ret = findOrInsert(key, std::forward<K>(key), std::forward<Obj>(obj));
    if (!ret.second) {
      ret.first->value().second = std::forward<Obj>(obj);
    }
    return {iteratorTo(ret.first), ret.second};
  }

  template <class V>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insertValue(V&& v) {
    const std::pair<SlotT*, bool> ret = findOrInsert(Types::KeyOfArg(v), std::forward<V>(v));
    return {iteratorTo(ret.first), ret.second};
  }

  /// Inserts the element of key 'key' built from 'args', which belong to no table, if it is absent. Grows before it
  /// moves from them.
  template <class... Args>
  AMC_HASHTABLE_INLINE std::pair<iterator, bool> insertFrom(const Key& key, Args&&... args) {
    const std::pair<SlotT*, std::uint64_t> found = findWithHash(key);
    if (found.first != nullptr) {
      return {iteratorTo(found.first), false};
    }
    return {iteratorTo(insertAbsentFrom<Args&&...>(key, found.second, std::forward<Args>(args)...)), true};
  }

  /// 'h' is the hash of 'key' in an indexed table.
  template <class... ArgRefs>
  AMC_HASHTABLE_NOINLINE SlotT* insertAbsentFrom(const Key& key, std::uint64_t h, ArgRefs... args) {
    const bool wasIndexed = !isSmall();
    return insertAbsentGrowingFirst([&] { return wasIndexed ? h : hashOf(key); }, std::forward<ArgRefs>(args)...);
  }

  /// Fallback emplace: builds the element aside, looks up its key, and relocates it only if absent.
  template <class... Args>
  std::pair<iterator, bool> emplaceGeneral(Args&&... args) {
    Aside aside(*this, std::forward<Args>(args)...);
    if constexpr (hash_details::CopiesBytes<Key, T, Alloc>()) {
      // small elements stay in registers
      const std::pair<SlotT*, bool> ret = findOrInsert(KeyOf(aside.slot), std::as_const(aside.slot.e.mut));
      return {iteratorTo(ret.first), ret.second};
    } else {
      return insertFrom(KeyOf(aside.slot), aside);
    }
  }

  std::pair<iterator, bool> insertNode(node_type& nh) {
    auto& v = nh._s.v;

    const Key& key = Types::KeyOfArg(v);
    std::pair<iterator, bool> ret;
    if constexpr (hash_details::CopiesKeyOut<Key, T, std::remove_reference_t<decltype(v)>>::value) {
      ret = insertFrom(key, std::piecewise_construct, std::forward_as_tuple(std::as_const(v.first)),
                       std::forward_as_tuple(std::move(v.second)));
    } else {
      ret = insertFrom(key, std::move_if_noexcept(v));
    }
    if (ret.second) {
      nh.reset();
    }
    return ret;
  }

  // Erasure

  /// Finds the fingerprint and the hash before mutating anything. A flat element hashes its key: with triangular
  /// probing, the group before it does not tell whether it is at home, as it may come from any group before it. Only an
  /// element out of its home group then walks its probe sequence.
  EraseInfo prepareErase(const SlotT* pSlot, [[maybe_unused]] const std::uint8_t* pByte) const {
    if (isSmall()) {
      return MakeEraseInfo(nullptr, 0, true);
    }
    std::uint64_t h = 0;
    if constexpr (kFlat) {
      if (heap().mask != 0) {  // otherwise at home, whatever the hash
        h = hashOf(KeyOf(*pSlot));
        assert(*pByte == FingerprintOf(h) && "fingerprint of another hash: did the hash of the key change?");
      }
      return eraseInfoOf(const_cast<std::uint8_t*>(pByte), h);
    } else {
      if constexpr (kCacheHash) {
        h = pSlot->hash;
      } else {
        h = hashOf(KeyOf(*pSlot));
      }
      return eraseInfoOf(denseByteOf(static_cast<SizeType>(pSlot - elems()), h), h);
    }
  }

  AMC_HASHTABLE_INLINE void unindex(const EraseInfo& info) noexcept {
    if (!isSmall()) {
      if (info.atHome) {
        *info.pByte = 0;
      } else {
        uncommitByte(info.pByte, info.hash);
      }
    }
  }

  /// An element with a destructor leaves the index first, as its destructor may look up or erase its own key. Without
  /// one, the index is written last: its bytes may alias the members, which would be read again.
  AMC_HASHTABLE_INLINE void eraseWith(SlotT* pSlot, const EraseInfo& info) noexcept {
    constexpr bool kHasDestructor = !std::is_trivially_destructible<MutableT<>>::value;
    if constexpr (kHasDestructor) {
      unindex(info);
    }
    destroyElement(*pSlot);
    --_size;

    if constexpr (!kFlat) {
      freePosition(static_cast<SizeType>(pSlot - elems()));
    }
    if constexpr (!kHasDestructor) {
      unindex(info);
    }
    AMC_ASAN_ANNOTATE(poisonSlot(*pSlot));
  }

  void eraseSlot(SlotT* pSlot, const std::uint8_t* pByte) { eraseWith(pSlot, prepareErase(pSlot, pByte)); }

  /// The body of erase(it): forced inline with Clang into the flat erase(it), left to the compiler in the dense one.
  AMC_HASHTABLE_CLANG_INLINE iterator eraseIterator(const_iterator pos) {
    iterator next = pos.toMutable();
    ++next;
    eraseSlot(const_cast<SlotT*>(pos._pSlot), pos._pByte);
    return next;
  }

  /// erase_if of the flat storage, group by group, each erasure as by erase(it) (the predicate may read the table or
  /// erase other elements).
  template <class Pred>
  void eraseFlatIf(Pred& pred) {
    // as eraseSlot, without reading the members again after each write to a fingerprint
    const std::size_t mask = heap().mask;
    const std::uint64_t spread = spreadSalt();
    forEachFlatSlot([&, pGroups = _pGroups](SlotT* pSlot, const std::uint8_t* pByte) AMC_HASHTABLE_INLINE_LAMBDA {
      // 0 if the predicate erased this element
      if (*pByte != 0 && pred(static_cast<typename iterator::reference>(pSlot->value()))) {
        const std::uint64_t h = mask == 0 ? std::uint64_t{0} : hashWith(KeyOf(*pSlot), spread);
        assert((mask == 0 || *pByte == FingerprintOf(h)) && "did the hash of the key change?");
        const std::uint8_t* const pHome = pGroups[static_cast<std::size_t>(h) & mask].bytes;
        const bool atHome = static_cast<std::size_t>(pByte - pHome) < kLanes;
        eraseWith(pSlot, MakeEraseInfo(const_cast<std::uint8_t*>(pByte), h, atHome));
      }
      return true;
    });
  }

  /// Loop of eraseDenseIf, returns whether the last position was freed. kAhead: prefetches while elements are erased.
  template <bool kAhead, class Pred>
  bool eraseDensePositionsIf(Pred& pred) {
    SlotT* const pElems = elems();
    std::uint8_t* const pAlive = storageAliveBytes();
    const std::uint64_t spread = spreadSalt();
    bool freedLast = false;
    [[maybe_unused]] std::uint8_t lastErased = 0;
    for (SizeType pos = isSmall() ? SizeType{0} : heap().first; pos < this->_end; ++pos) {
      if (pAlive[pos] == 0) {
        pos += static_cast<SizeType>(hash_details::SkipHoles(pAlive + pos));
        if (pos >= this->_end) {
          break;
        }
      }
      if constexpr (kAhead) {
        if (lastErased != 0 && static_cast<std::size_t>(this->_end - pos) > kIndexLookAhead &&
            pAlive[pos + kIndexLookAhead] != 0) {
          prefetchHome(denseHashOf(pElems[pos + kIndexLookAhead], spread));
        }
        lastErased = static_cast<std::uint8_t>(lastErased << 1U);
      }
      if (pred(static_cast<typename iterator::reference>(pElems[pos].value()))) {
        if constexpr (kAhead) {
          lastErased |= 1U;
        }
        if (!isSmall()) {
          const std::uint64_t h = denseHashOf(pElems[pos], spread);
          uncommitByte(denseByteOf(pos, h), h);
        }
        freeInRange(pElems, pAlive, pos, this->_freeHead, _size);
        freedLast = pos + 1U == this->_end;
        if (!isSmall() && pos == heap().first) {
          heap().first = pos + static_cast<SizeType>(hash_details::SkipHoles(pAlive + pos));
        }
      }
    }
    return freedLast;
  }

  /// erase_if of the dense storage, position by position, each erasure as by erase(it) (the predicate may read the
  /// table or erase other elements), but the end moves back and an emptied table resets once, after the last call.
  template <class Pred>
  void eraseDenseIf(Pred& pred) {
    if (_size == 0) {
      return;
    }
    // no look-ahead with a hash function which may throw
    constexpr bool kHashesNothrow =
        std::disjunction<std::bool_constant<kCacheHash>, std::is_nothrow_invocable<const Hash&, const Key&>>::value;
    bool freedLast;
    if constexpr (kHashesNothrow) {
      freedLast = !isSmall() && groupCount() >= kMergeLookAheadMinGroups ? eraseDensePositionsIf<true>(pred)
                                                                         : eraseDensePositionsIf<false>(pred);
    } else {
      freedLast = eraseDensePositionsIf<false>(pred);
    }
    SlotT* const pElems = elems();
    std::uint8_t* const pAlive = storageAliveBytes();
    if (_size == 0) {
      // as freePosition when the table becomes empty: its holes are forgotten
      pAlive[this->_end] = 0;
      pAlive[0] = hash_details::kEndByte;
      this->_end = 0;
      this->_freeHead = kNone;
      if (!isSmall()) {
        heap().first = 0;
      }
      return;
    }
    if (freedLast) {
      // the last position, freed as a hole: the end moves back instead, as in freePosition
      SizeType freeHead = this->_freeHead;
      shrinkEndAfterRange(pElems, pAlive, freeHead);
      this->_freeHead = freeHead;
    }
  }

  /// Erases non-empty flat range [first, last) group by group; full-table ranges delegate to clear().
  iterator eraseFlatRange(const_iterator first, const_iterator last) {
    const auto* const pGroupsBytes = reinterpret_cast<const std::uint8_t*>(_pGroups);
    const auto firstOffset = static_cast<std::size_t>(first._pByte - pGroupsBytes);
    const auto lastOffset = static_cast<std::size_t>(last._pByte - pGroupsBytes);
    const std::size_t gFirst = firstOffset / sizeof(Group);
    const auto laneFirst = static_cast<unsigned int>(firstOffset % sizeof(Group));
    const std::size_t gLast = lastOffset / sizeof(Group);
    const auto laneLast = static_cast<unsigned int>(lastOffset % sizeof(Group));
    const std::size_t nbGroups = groupCount();

    if (gLast == nbGroups) {
      // Check manually instead of calling cbegin() to avoid an out-of-line call on partial ranges.
      bool isBegin = (laneFirst == 0U || (_pGroups[gFirst].matchFull() & hash_details::LanesMask(0U, laneFirst)) == 0);
      isBegin = isBegin && std::none_of(_pGroups, _pGroups + gFirst, [](const Group& g) { return g.matchFull() != 0; });
      if (isBegin) {
        clear();
        return end();
      }
    }

    Group* const pGroups = _pGroups;
    SlotT* const pSlots = heap().pSlots;
    // not eraseSlot (5 to 30 % slower): it reads the members again after each write to a fingerprint
    const std::size_t mask = heap().mask;
    const std::uint64_t spread = spreadSalt();
    const std::size_t endGroup = laneLast != 0U ? gLast + 1U : gLast;
    for (std::size_t g = gFirst; g < endGroup; ++g) {
      LaneMask full = pGroups[g].matchFull();
      if (AMC_UNLIKELY(g == gFirst && laneFirst != 0U)) {
        full &= hash_details::LanesMask(laneFirst, static_cast<unsigned int>(kLanes) - laneFirst);
      }
      if (AMC_UNLIKELY(g == gLast)) {
        full &= hash_details::LanesMask(0U, laneLast);
      }
      for (; full != 0; full &= full - 1U) {
        const unsigned int lane = hash_details::FirstLane(full);
        SlotT& slot = pSlots[g * kLanes + lane];
        const std::uint64_t h = mask == 0 ? std::uint64_t{0} : hashWith(KeyOf(slot), spread);
        assert((mask == 0 || pGroups[g].bytes[lane] == FingerprintOf(h)) && "did the hash of the key change?");
        // the index first, as eraseWith for the elements with a destructor
        if (mask == 0 || (static_cast<std::size_t>(h) & mask) == g) {
          pGroups[g].bytes[lane] = 0;
        } else {
          uncommitByte(pGroups[g].bytes + lane, h);
        }
        destroyElement(slot);
        --_size;
        AMC_ASAN_ANNOTATE(poisonSlot(slot));
      }
    }
    return last.toMutable();
  }

  /// Destroys dense element 'pos' and pushes it onto 'freeHead' (kept in registers across range erasure).
  AMC_HASHTABLE_INLINE void freeInRange(SlotT* pElems, std::uint8_t* pAlive, SizeType pos, SizeType& freeHead,
                                        SizeType& size) noexcept {
    destroyElement(pElems[pos]);
    --size;
    AMC_HASHTABLE_SET_LINK(pElems[pos], freeHead);
    freeHead = pos;
    pAlive[pos] = 0;
    AMC_ASAN_ANNOTATE(poisonSlot(pElems[pos]));
  }

  /// Rewinds _end if the last used dense position was freed, matching freePosition().
  void shrinkEndAfterRange(SlotT* pElems, std::uint8_t* pAlive, SizeType& freeHead) noexcept {
    if (freeHead + 1U == this->_end) {
      pAlive[this->_end] = 0;
      pAlive[freeHead] = hash_details::kEndByte;
      this->_end = freeHead;
      freeHead = AMC_HASHTABLE_LINK_OF(pElems[freeHead]);
    }
  }

  void finishRangeErasure(SizeType freeHead, SizeType size, SizeType firstPos, SizeType next) noexcept {
    this->_freeHead = freeHead;
    _size = size;
    if (!isSmall() && firstPos == heap().first) {
      heap().first = next;
    }
  }

  AMC_HASHTABLE_NOINLINE void eraseDenseRangeAhead(SlotT* pElems, std::uint8_t* pAlive, SizeType firstPos,
                                                   SizeType stopPos) noexcept {
    const std::uint64_t spread = spreadSalt();
    hash_details::LookAheadRing<SizeType> ring;
    SizeType freeHead = this->_freeHead;
    SizeType size = _size;
    const auto eraseOne = [&](SizeType pos, std::uint64_t h) AMC_HASHTABLE_CLANG_INLINE_LAMBDA noexcept {
      freeInRange(pElems, pAlive, pos, freeHead, size);
      uncommitByte(denseByteOf(pos, h), h);
      return true;
    };
    for (SizeType pos = firstPos; pos < stopPos; pos = NextElement(pAlive, static_cast<SizeType>(pos + 1U))) {
      const std::uint64_t h = denseHashOf(pElems[pos], spread);
      prefetchHome(h);
      ring.push(pos, h, eraseOne);
    }
    ring.drain(eraseOne);
    shrinkEndAfterRange(pElems, pAlive, freeHead);
    finishRangeErasure(freeHead, size, firstPos, stopPos);
  }

  /// Force-inlined member (not a lambda) so pos, freeHead and size stay in registers.
  AMC_HASHTABLE_INLINE void erasePositions(SlotT* pElems, std::uint8_t* pAlive, SizeType& pos, SizeType stopPos,
                                           SizeType& freeHead, SizeType& size) {
    const std::uint64_t spread = spreadSalt();
    const bool indexed = !isSmall();
    for (; pos < stopPos; pos = NextElement(pAlive, static_cast<SizeType>(pos + 1U))) {
      const std::uint64_t h = indexed ? denseHashOf(pElems[pos], spread) : 0;
      freeInRange(pElems, pAlive, pos, freeHead, size);
      if (indexed) {
        uncommitByte(denseByteOf(pos, h), h);
      }
    }
  }

  /// Erases non-empty dense range [first, last) in order; full-table ranges delegate to clear().
  iterator eraseDenseRange(const_iterator first, const_iterator last) {
    if (last._pByte == nullptr && first == cbegin()) {
      clear();
      return end();
    }
    SlotT* const pElems = elems();
    std::uint8_t* const pAlive = aliveBytes();
    const SizeType firstPos = static_cast<SizeType>(first._pSlot - pElems);
    const SizeType stopPos = last._pByte == nullptr ? this->_end : static_cast<SizeType>(last._pSlot - pElems);
    constexpr bool kHashesNothrow = kCacheHash || std::is_nothrow_invocable<const Hash&, const Key&>::value;
    if constexpr (kHashesNothrow) {
      if (AMC_UNLIKELY(!isSmall() && groupCount() >= kSearchLookAheadMinGroups &&
                       static_cast<std::size_t>(stopPos - firstPos) >= 2U * kIndexLookAhead)) {
        eraseDenseRangeAhead(pElems, pAlive, firstPos, stopPos);
        return last.toMutable();
      }
    }

    SizeType freeHead = this->_freeHead;
    SizeType size = _size;
    SizeType pos = firstPos;
    AMC_TRY {
      erasePositions(pElems, pAlive, pos, stopPos, freeHead, size);
    } AMC_CATCH_ALL {
      finishRangeErasure(freeHead, size, firstPos, pos);
      AMC_RETHROW;
    }
    shrinkEndAfterRange(pElems, pAlive, freeHead);
    finishRangeErasure(freeHead, size, firstPos, stopPos);
    return last.toMutable();
  }

  template <class K>
  AMC_HASHTABLE_INLINE size_type eraseKey(const K& key) {
    if constexpr (N > 0) {
      if (isSmall()) {
        SlotT* pSlot = findInline(key);
        if (pSlot == nullptr) {
          return 0;
        }
        eraseWith(pSlot, MakeEraseInfo(nullptr, 0, true));
        return 1;
      }
    }

    const std::uint64_t h = hashOf(key);
    const std::pair<SlotT*, std::uint8_t*> found = findInIndex(key, h);
    if (found.first == nullptr) {
      return 0;
    }

    eraseWith(found.first, eraseInfoOf(found.second, h));
    return 1;
  }

  /// As eraseKey: the element is unindexed with the fingerprint byte and the hash of its lookup.
  template <class K>
  node_type extractKey(const K& key) {
    SlotT* pSlot = nullptr;
    EraseInfo info = MakeEraseInfo(nullptr, 0, true);
    if (isSmall()) {
      if constexpr (N > 0) {
        pSlot = findInline(key);
      }
    } else {
      const std::uint64_t h = hashOf(key);
      const std::pair<SlotT*, std::uint8_t*> found = findInIndex(key, h);
      pSlot = found.first;
      info = eraseInfoOf(found.second, h);
    }
    if (pSlot == nullptr) {
      return node_type();
    }
    return node_type(typename node_type::InPlace{}, [&](node_type& nh) { extractWith(nh, pSlot, info); });
  }

  void extractTo(node_type& nh, SlotT* pSlot, const std::uint8_t* pByte) {
    extractWith(nh, pSlot, prepareErase(pSlot, pByte));
  }

  void extractWith(node_type& nh, SlotT* pSlot, const EraseInfo& info) {
    if constexpr (hash_details::CopiesKeyOut<Key, T>::value) {
      nh.emplace(this->alloc(), std::piecewise_construct, std::forward_as_tuple(std::as_const(pSlot->e.mut.first)),
                 std::forward_as_tuple(std::move(pSlot->e.mut.second)));
    } else if constexpr (hash_details::MovesKeyOut<Key, T>::value) {
      AMC_TRY {
        nh.emplace(this->alloc(), std::move(pSlot->e.mut));
      } AMC_CATCH_ALL {
        eraseWith(pSlot, info);
        AMC_RETHROW;
      }
    } else {
      nh.emplace(this->alloc(), std::move_if_noexcept(pSlot->e.mut));
    }
    eraseWith(pSlot, info);
  }

  // Lifetime

  /// Shrinks to the elements; with 'minBuckets', keeps at least that many buckets (indexed table with elements).
  void shrinkToFit(size_type minBuckets = 0) {
    AMC_HASHTABLE_CHECKS(const ClampedReservation clamped(*this));
    if (_size <= kInlineCapacity && minBuckets == 0) {
      releaseHeap();
    } else if constexpr (kFlat) {
      rehash(minBuckets);
    } else {
      const std::size_t nbGroups = GroupCountForBuckets(_size, minBuckets, _maxLoad, kMaxGroupCount);
      if (_size != heap().cap || groupCount() != nbGroups) {
        compact(nbGroups);
      }
    }
  }

  void destroyAndDeallocate() noexcept {
    destroyElements();
    if (hasIndex()) {
      deallocateIndex(_pGroups, groupCount());
    }
    if constexpr (!kFlat) {
      if (hasIndex()) {
        deallocateStorage(heap().pSlots, heap().cap);
      }
    }
  }

  void resetStorage() noexcept {
    _pGroups = NoIndex();
    _size = 0;

    if constexpr (!kFlat) {
      this->_end = 0;
      this->_freeHead = kNone;
    }

    if constexpr (N > 0) {
      startInlineStorage();
    } else {
      heap() = HeapT();
    }
  }

  /// Populates this empty table from 'o' using 'elementOf' (preserving layout unless dense holes exceed 50 %). Built
  /// with salt 0, the table takes the one of an indexed 'o', or a new one.
  template <class Src, class ElementOf>
  void copyElementsFrom(Src& o, ElementOf elementOf) {
    AMC_HASHTABLE_CHECKS(_reserved = o._reserved);
    if constexpr (kFlat) {
      copyFlatElementsFrom(o, elementOf);
    } else {
      copyDenseElementsFrom(o, elementOf);
    }
  }

  template <class Src, class ElementOf>
  void copyFlatElementsFrom(Src& o, [[maybe_unused]] ElementOf elementOf) {
    if (!o.hasIndex()) {
      _salt = NewSalt();
      return;
    }

    constexpr bool kCopiesBytes = hash_details::CopiesBytes<Key, T, Alloc>();
    const std::size_t nbGroups = o.groupCount();
    _pGroups = allocateIndex(nbGroups, !kCopiesBytes);
    _salt = o._salt;
    SlotT* const pSlots = SlotsOf<SlotT>(_pGroups, nbGroups);
    heap() = HeapT{pSlots, o.heap().maxSize, o.heap().mask};
    bool oneByOne = true;  // elements to build, few of them, or empty slots poisoned
    if constexpr (kCopiesBytes && !hash_details::kAsanAnnotations) {
      oneByOne = std::uintmax_t{o._size} * 4U < std::uintmax_t{o.heap().maxSize};
      if (!oneByOne) {
        std::memcpy(static_cast<void*>(pSlots), o.heap().pSlots, nbGroups * kLanes * sizeof(SlotT));
      }
    }
    if (oneByOne) {
      o.forEachFlatSlot([&, pSrcSlots = o.heap().pSlots](SlotT* pSrc, [[maybe_unused]] const std::uint8_t* pByte) {
        constructElement(pSlots[pSrc - pSrcSlots], elementOf(*pSrc));
        if constexpr (!hash_details::CopiesBytes<Key, T, Alloc>()) {
          // indexed at once, for the destructor if the next element throws
          reinterpret_cast<std::uint8_t*>(_pGroups)[pByte - reinterpret_cast<const std::uint8_t*>(o._pGroups)] = *pByte;
          ++_size;
        }
        return true;
      });
    }
    std::memcpy(_pGroups, o._pGroups, nbGroups * sizeof(Group));
    _size = o._size;
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
  }

  template <class Src, class ElementOf>
  void copyDenseElementsFrom(Src& o, ElementOf elementOf) {
    SlotT* pSrcSlots = o.elems();
    if (pSrcSlots == nullptr) {
      _salt = NewSalt();
      return;
    }

    const std::uint8_t* pSrcAlive = o.aliveBytes();
    const SizeType endPos = o._end;
    const bool srcInline = o.isSmall();
    const SizeType cap = srcInline ? SizeType{0} : o.heap().cap;
    const std::size_t nbGroups = srcInline ? 0 : o.groupCount();
    if (!srcInline) {
      _salt = o._salt;
      if (std::uintmax_t{2} * o._size < endPos) {
        copyCompactedFrom(o, elementOf);
        return;
      }
    }

    SlotT* pSlots = elems();
    if (!srcInline) {
      // before the index: in the other order, the next rehash of 5 000 or 10 000 elements took up to 80 % longer
      pSlots = allocateStorage(cap);
      AMC_TRY {
        _pGroups = allocateIndex(nbGroups, false);
      } AMC_CATCH_ALL {
        deallocateStorage(pSlots, cap);
        AMC_RETHROW;
      }
      // installed before the elements are built, for the destructor if one of them throws
      startHeapStorage(HeapT{pSlots, o.heap().maxSize, o.heap().mask, cap, o.heap().first});
    }

    AMC_ASAN_ANNOTATE(if (srcInline) { unpoisonInline(endPos); });
    // one by one with the annotations: the poisoned holes of 'o' are never read as a block
    if constexpr (hash_details::CopiesBytes<Key, T, Alloc>() && !hash_details::kAsanAnnotations) {
      if (endPos != 0) {
        std::memcpy(static_cast<void*>(pSlots), static_cast<const void*>(pSrcSlots), endPos * sizeof(SlotT));
      }
    } else {
      SizeType pos = 0;
      AMC_TRY {
        for (; pos < endPos; ++pos) {
          if (pSrcAlive[pos] != 0) {
            constructElement(pSlots[pos], elementOf(pSrcSlots[pos]));
            if constexpr (kCacheHash) {
              if (!srcInline) {
                pSlots[pos].hash = pSrcSlots[pos].hash;
              }
            }
          } else {
            AMC_HASHTABLE_SET_LINK(pSlots[pos], AMC_HASHTABLE_LINK_OF(pSrcSlots[pos]));
          }
        }
      } AMC_CATCH_ALL {
        for (SizeType done = 0; done < pos; ++done) {
          if (pSrcAlive[done] != 0) {
            destroyElement(pSlots[done]);
          }
        }
        AMC_RETHROW;
      }
    }

    // Between the elements and the occupancy bytes: in another order, the next erase_if of 100 000 strings takes 10 to
    // 80 % longer on Neoverse V2.
    if (!srcInline) {
      std::memcpy(static_cast<void*>(_pGroups), static_cast<const void*>(o._pGroups),
                  IndexLines(nbGroups) * sizeof(hash_details::CacheLine));
    }
    std::uint8_t* pAlive = aliveBytes();
    std::memcpy(pAlive, pSrcAlive, static_cast<std::size_t>(endPos) + 1U);
    if (!srcInline) {
      SizeBase::ZeroAliveTail(pAlive, endPos, cap);
    }

    this->_end = endPos;
    this->_freeHead = o._freeHead;
    _size = o._size;
    AMC_ASAN_ANNOTATE(poisonFreeSlots());
  }

  /// Copies an indexed dense table with > 50 % holes into a compacted table (inline if size <= N).
  template <class Src, class ElementOf>
  void copyCompactedFrom(Src& o, ElementOf elementOf) {
    AMC_HASHTABLE_CHECKS(const ClampedReservation clamped(*this));
    const SizeType cap = o._size;
    if (cap > kInlineCapacity) {
      const std::size_t nbGroups = GroupCountFor(cap, _maxLoad);
      // hashes before the first element: a throwing hash leaves the elements of 'o', which may be moved
      IndexGuard indexGuard(*this, buildIndex<true>(o, nbGroups), nbGroups);
      SlotT* const pSlots = allocateStorage(cap);
      startHeapStorage(HeapT{pSlots, MaxSizeFor(nbGroups, _maxLoad), static_cast<SizeType>(nbGroups - 1U), cap, 0});
      _pGroups = indexGuard.release();
      SizeBase::FillCompactedAlive(aliveBytes(), 0, cap);
      AMC_ASAN_ANNOTATE(poisonFreeSlots());
    }
    for (const_iterator it = std::as_const(o).begin(), last = std::as_const(o).end(); it != last; ++it, ++_size) {
      SlotT& src = *const_cast<SlotT*>(it._pSlot);
      [[maybe_unused]] SlotT* const pSlot = constructInFreePosition(elementOf(src));
      if constexpr (kCacheHash) {
        pSlot->hash = src.hash;
      }
    }
  }

  /// Moves elements one by one from 'o' (unequal non-propagating allocators), clearing 'o' afterwards or on corruption.
  void moveElementsFrom(HashTable& o) {
    AMC_TRY {
      // not constructMoved: with another allocator, undoMove may throw
      copyElementsFrom(o, [](SlotT& s) -> decltype(auto) { return std::move_if_noexcept(s.e.mut); });
    } AMC_CATCH_ALL {
      // for merge(), whose table lives on: its new index is not complete
      destroyAndDeallocate();
      resetStorage();
      if constexpr (hash_details::MovesMayCorrupt<Key, T>::value ||
                    (hash_details::MovesWithKeyCopy<Key, T>::value && !std::is_copy_constructible<MutableT<>>::value)) {
        o.clear();
      }
      AMC_RETHROW;
    }
    o.clear();
  }

  void destroyBothAndReset(HashTable& o) noexcept {
    destroyAndDeallocate();
    resetStorage();
    o.destroyAndDeallocate();
    o.resetStorage();
  }

  void stealOrMoveFrom(HashTable& o) {
    if constexpr (kSaltsHash) {
      _salt = o._salt;
      o._salt = N == 0 ? hash_details::SaltAfterMove(o._salt) : std::uint16_t{0};
    }
    if (o.isSmall()) {
      moveInlineFrom(o);
      return;
    }

    _pGroups = o._pGroups;
    _size = o._size;

    if constexpr (!kFlat) {
      this->_end = o._end;
      this->_freeHead = o._freeHead;
    }

    startHeapStorage(o.heap());
    o.resetStorage();
  }

  /// Moves the inline elements of 'o' (whose functions may differ) into this empty inline table.
  template <class Source>
  void moveInlineFrom(Source& o) {
    if constexpr (N > 0) {
      AMC_ASSUME(isSmall() && o.isSmall());
      const SizeType endPos = o._end;
      if constexpr (Relocatable() && !hash_details::kAsanAnnotations && sizeof(typename Dense::InlineT) <= 256U) {
        this->_in = o._in;  // of constant size, without a call to memcpy
      } else {
        AMC_ASAN_ANNOTATE(unpoisonInline(endPos));
        const std::uint8_t* const pSrcAlive = o.aliveBytes();
        NoNewElement noNewElement;
        moveSlots<false>(o, elems(), noNewElement, [&] { AMC_ASAN_ANNOTATE(poisonInline()); });
        std::memcpy(this->_in.alive, pSrcAlive, static_cast<std::size_t>(endPos) + 1U);
      }
      this->_end = endPos;
      this->_freeHead = o._freeHead;
      _size = o._size;
      AMC_ASAN_ANNOTATE(poisonFreeSlots());
      o.resetStorage();
    }
  }

  /// Copies 'o' aside before destroying old elements so recursive assignments (m = m.at(k).inner) stay safe.
  void copyAssign(const HashTable& o) {
    constexpr bool kPropagates = AllocTraits::propagate_on_container_copy_assignment::value;

    HashTable copy(o, kPropagates ? o.alloc() : this->alloc());
    takeFrom<kPropagates>(copy);
  }

  /// Takes 'o' aside before destroying old elements (recursive mapped types); empty targets steal directly.
  void moveAssign(HashTable& o) {
    constexpr bool kPropagates = AllocTraits::propagate_on_container_move_assignment::value;

    if constexpr (!kPropagates) {
      if (!AllocatorsEqual(this->alloc(), o.alloc())) {
        HashTable moved(std::move(o), this->alloc());  // moves the elements one by one
        takeFrom<false>(moved);
        return;
      }
    }

    if (_size == 0) {
      takeFrom<kPropagates>(o);
      return;
    }

    HashTable taken(std::move(o));  // the allocator of 'o' propagates or equals ours
    takeFrom<kPropagates>(taken);
  }

  /// Whether inserting 'count' elements of an initializer list after clear() cannot throw.
  bool insertsNothrowInRoom([[maybe_unused]] std::size_t count) const noexcept {
    if constexpr (std::is_nothrow_copy_constructible<value_type>::value &&
                  hash_details::ConstructsInPlace<Alloc>::value &&
                  std::is_nothrow_invocable<const Hash&, const Key&>::value &&
                  hash_details::KeyEqualNothrow<KeyEqual, Key>()) {
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
      return count <= _reserved;  // beyond, an insertion may allocate
#else
      return count <= assignedRoom();
#endif
    } else {
      return false;
    }
  }

  /// Number of elements which fit without growing after clear().
  size_type assignedRoom() const noexcept {
    if (!hasIndex()) {
      return kInlineCapacity;
    }
    const SizeType maxSize = MaxSizeFor(groupCount(), _maxLoad);
    if constexpr (kFlat) {
      return maxSize;
    } else {
      return std::min(maxSize, heap().cap);
    }
  }

  /// Builds 'list' aside, then moves its elements into this storage, or takes the one built if that may throw.
  void assignAside(std::initializer_list<value_type> list) {
    constexpr bool kReusesHash = std::conjunction<std::bool_constant<kCacheHash>, std::bool_constant<N == 0>>::value;
    constexpr bool kMovesNothrow = std::conjunction<
        std::is_nothrow_move_constructible<MutableT<>>,
        std::disjunction<std::bool_constant<kReusesHash>, std::is_nothrow_invocable<const Hash&, const Key&>>>::value;
    HashTable aside(0, this->hashFn(), this->keyEq(), this->alloc());
    aside._maxLoad = _maxLoad;
    bool inPlace = false;
    if constexpr (kMovesNothrow) {
      inPlace = hasIndex() && list.size() <= assignedRoom();
    }
    if (inPlace) {
      aside._salt = _salt;  // for the same hashes
    } else if (hasIndex()) {
      aside.reserveEmpty(assignedRoom(), static_cast<size_type>(bucket_count()));
    }
    aside.insert(list.begin(), list.end());
    if constexpr (kMovesNothrow) {
      if (inPlace) {
        clear();
        for (const_iterator it = aside.cbegin(), last = aside.cend(); it != last; ++it) {
          SlotT& slot = *const_cast<SlotT*>(it._pSlot);
          std::uint64_t h;
          if constexpr (kReusesHash) {
            h = slot.hash;
          } else {
            h = hashOf(KeyOf(slot));
          }
          insertAbsentNoGrowth(h, std::move(slot.e.mut));
        }
        return;
      }
    }
    destroyAndDeallocate();
    resetStorage();
    stealOrMoveFrom(aside);
  }

  template <bool kPropagate>
  void takeFrom(HashTable& aside) {
    destroyAndDeallocate();
    resetStorage();
    this->hashFn() = aside.hashFn();
    this->keyEq() = aside.keyEq();
    _maxLoad = aside._maxLoad;
    if constexpr (kPropagate) {
      this->alloc() = aside.alloc();
    }
    stealOrMoveFrom(aside);
    AMC_HASHTABLE_CHECKS(takeReservationFrom(aside));
  }

  void swapStorage(HashTable& o) noexcept {
    std::swap(_pGroups, o._pGroups);
    std::swap(heap(), o.heap());
    swapCounts(o);
  }

  /// Exchanges the allocators if they propagate on swap (they are equal otherwise).
  void swapAllocators(HashTable& o) {
    if constexpr (AllocTraits::propagate_on_container_swap::value) {
      using std::swap;
      swap(this->alloc(), o.alloc());
    }
  }

  void swapCounts(HashTable& o) noexcept {
    std::swap(_size, o._size);
    std::swap(_salt, o._salt);
    if constexpr (!kFlat) {
      std::swap(this->_end, o._end);
      std::swap(this->_freeHead, o._freeHead);
    }
  }

  void swapWithInline(HashTable& o) {
    if (!isSmall() && !o.isSmall()) {
      swapAllocators(o);
      swapStorage(o);
      return;
    }
    HashTable& smallOne = isSmall() ? *this : o;
    HashTable& other = isSmall() ? o : *this;
    // N is only 0 in an explicit instantiation of the class, which compiles all its members
    if constexpr (N > 0 && Relocatable() && !hash_details::kAsanAnnotations) {
      // no table aside, which may not fit in the stack when the inline storage is large
      swapAllocators(o);
      if (other.isSmall()) {
        std::swap(this->_in, o._in);
      } else {
        const HeapT heapStorage = other.heap();
        ::new (static_cast<void*>(std::addressof(other._in))) typename Dense::InlineT(smallOne._in);
        smallOne.startHeapStorage(heapStorage);
      }
      std::swap(_pGroups, o._pGroups);
      swapCounts(o);
    } else {
      // The inline elements go aside, into tables of their allocators, before these are exchanged: each element is
      // destroyed by the allocator which built it, also when a move throws (both tables are then emptied).
      using AsideTable = HashTable<Key, T, hash_details::UnusedHash<Key>, hash_details::UnusedKeyEqual<Key>, Alloc,
                                   SizeType, N, kFlat>;
      AMC_TRY {
        AsideTable smallAside(smallOne.alloc());
        smallAside.moveInlineFrom(smallOne);
        if (other.isSmall()) {
          AsideTable otherAside(other.alloc());
          otherAside.moveInlineFrom(other);
          swapAllocators(o);
          smallOne.moveInlineFrom(otherAside);
        } else {
          swapAllocators(o);
          smallOne.stealOrMoveFrom(other);
        }
        other.moveInlineFrom(smallAside);
      } AMC_CATCH_ALL {
        destroyBothAndReset(o);
        AMC_RETHROW;
      }
    }
  }

  Group* _pGroups = NoIndex();
  SizeType _size = 0;

  /// Maximum load factor in 1/65536 (16 bits paired with _salt to preserve object size).
  std::uint16_t _maxLoad = kDefaultMaxLoad;

  /// Per-table hash salt (0 when !kSaltsHash, or lazily drawn on first index for N > 0). Invariant while non-empty;
  /// copied with an index, swapped/moved with storage, and rotated on moved-from or emptied tables.
  std::uint16_t _salt = NewSalt();

#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
  SizeType _reserved = 0;
#endif
};

template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N, bool Flat>
void swap(HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, N, Flat>& lhs,
          HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, N, Flat>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
  lhs.swap(rhs);
}

}  // namespace AMC_HASHTABLE_ABI_NAMESPACE

}  // namespace amc

#undef AMC_HASHTABLE_SSE2
#undef AMC_HASHTABLE_NEON
#undef AMC_HASHTABLE_FINGERPRINT_WORD
#undef AMC_HASHTABLE_INLINE
#undef AMC_HASHTABLE_INLINE_LAMBDA
#undef AMC_HASHTABLE_NOINLINE
#undef AMC_HASHTABLE_PREFETCH_INLINE
#undef AMC_HASHTABLE_CLANG_INLINE
#undef AMC_HASHTABLE_CLANG_INLINE_LAMBDA
#undef AMC_HASHTABLE_PURE
#undef AMC_HASHTABLE_LINK_OF
#undef AMC_HASHTABLE_SET_LINK
#undef AMC_HASHTABLE_NO_ASAN
#undef AMC_HASHTABLE_CHECKS
#undef AMC_HASHTABLE_ASAN
