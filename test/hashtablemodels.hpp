#pragma once

/// Test helpers shared by the tests of the hash tables (hashtables_test.cpp) and their differential test
/// (hashtables_fuzz.cpp): a single pass input iterator, the model of the iteration order of the dense storage, and the
/// check of the AddressSanitizer annotations of a table.

#include <algorithm>
#include <amc/hashtabledetails.hpp>
#include <array>
#include <cassert>
#include <cstddef>
#include <iterator>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "asanannotations.hpp"

#if defined(__SANITIZE_ADDRESS__)
#define AMC_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define AMC_TEST_ASAN 1
#endif
#endif

#ifdef AMC_TEST_ASAN
#include <sanitizer/asan_interface.h>

#include <cstdint>
#include <cstdio>
#endif

namespace amc {

namespace annotations_test {
/// A SmallHashMap or SmallHashSet may hold poisoned bytes, in its inline storage.
template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N, bool kFlat>
struct HoldsAnnotations<HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, N, kFlat>> : std::bool_constant<N != 0> {};
}  // namespace annotations_test

/// In the inline namespace of the hash tables, where HashTable declares TestAccess its friend (see
/// AMC_HASHTABLE_ABI_NAMESPACE).
inline namespace AMC_HASHTABLE_ABI_NAMESPACE {
namespace hash_details {

/// Access of the tests to the internals of the hash tables (a friend of HashTable).
struct TestAccess {
  /// Whether the AddressSanitizer annotations of 't' are the ones of its state (see HashTable): no byte of its elements
  /// poisoned (unless they may hold poisoned bytes themselves, see annotations_test::HoldsAnnotations), each granule of
  /// 8 bytes inside its slots without element poisoned (the shadow memory of AddressSanitizer tells for each granule
  /// how many of its first bytes may be accessed), and no byte of its inline storage poisoned when it is not annotated
  /// or not used. Prints the first difference. Always true without the annotations.
  template <class Table>
  static bool AnnotationsMatch([[maybe_unused]] const Table& t) {
#ifdef AMC_TEST_ASAN
    if constexpr (kAsanAnnotations) {
      constexpr bool kElementsHoldAnnotations =
          annotations_test::HoldsAnnotations<typename Table::template MutableT<>>::value;
      if constexpr (Table::kInlineCapacity != 0) {
        if ((!t.isSmall() || (!Table::kAsanInline && !kElementsHoldAnnotations)) &&
            __asan_region_is_poisoned(const_cast<std::byte*>(t._in.slots), sizeof(t._in.slots)) != nullptr) {
          std::fprintf(stderr, "poisoned bytes in the inline storage, not annotated or not used\n");
          return false;
        }
      }
      if (!t.annotatesStorage()) {
        return true;
      }
      const auto storage = t.storageSlots();
      constexpr std::size_t kSlotSize = sizeof(*storage.first);
      for (std::size_t i = 0; i < storage.second; ++i) {
        const auto first = reinterpret_cast<std::uintptr_t>(storage.first + i);
        if (!t.isFreeSlot(i)) {
          if (!kElementsHoldAnnotations &&
              __asan_region_is_poisoned(reinterpret_cast<void*>(first), kSlotSize) != nullptr) {
            std::fprintf(stderr, "poisoned bytes in the element of slot %zu of %zu\n", i, storage.second);
            return false;
          }
          continue;
        }
        for (std::uintptr_t granule = (first + 7U) & ~std::uintptr_t{7}; granule + 8U <= first + kSlotSize;
             granule += 8U) {
          if (__asan_address_is_poisoned(reinterpret_cast<const void*>(granule)) == 0) {
            std::fprintf(stderr, "slot %zu of %zu without element not poisoned at its byte %zu\n", i, storage.second,
                         static_cast<std::size_t>(granule - first));
            return false;
          }
        }
      }
    }
#endif
    return true;
  }

  /// Whether clear() of a sparse index of a 'Table' removes its elements one by one rather than zeroing the index (see
  /// HashTable::kClearsByElement).
  template <class Table>
  static constexpr bool ClearsByElement() noexcept {
    return Table::kClearsByElement;
  }

  /// Whether a 'Table' stores the hashes of its heap elements next to them (see HashTable::kCacheHash).
  template <class Table>
  static constexpr bool StoresHashes() noexcept {
    return Table::kCacheHash;
  }

  /// Whether the byte at 'p' is poisoned for AddressSanitizer (false without it).
  static bool Poisoned([[maybe_unused]] const void* p) {
#ifdef AMC_TEST_ASAN
    return __asan_address_is_poisoned(p) != 0;
#else
    return false;
#endif
  }

  /// The salt of the hashes of 't' (see HashTable::_salt).
  template <class Table>
  static std::uint16_t SaltOf(const Table& t) {
    return t._salt;
  }

  /// The overflow counters of group 'g' of the indexed table 't' (see Group::counters).
  template <class Table>
  static std::uint32_t CountersOf(const Table& t, std::size_t g) {
    return t.groupAt(g).counters();
  }

  /// Sets the salt of 't', which must be empty: no hash computed with its previous salt is stored.
  template <class Table>
  static void SetSaltOfEmpty(Table& t, std::uint16_t salt) {
    assert(t.empty());
    t._salt = salt;
  }

  /// Mean number of groups which the successful lookups of the elements of the indexed table 't' read: one plus the
  /// position of the group of each element in the probe sequence of its key (the overflow counters may stop a lookup
  /// sooner).
  template <class Table>
  static double MeanGroupsProbed(const Table& t) {
    std::size_t nbGroups = 0;
    for (std::size_t g = 0, mask = t.heap().mask; g <= mask; ++g) {
      for (LaneMask full = t.groupAt(g).matchFull(); full != 0; full &= full - 1U) {
        const auto& slot = *t.slotAt(g, FirstLane(full));
        std::size_t x = static_cast<std::size_t>(t.hashOf(Table::KeyOf(slot))) & mask;
        std::size_t nbProbed = 1;
        for (; x != g; ++nbProbed) {
          x = NextGroup(x, nbProbed, mask);
        }
        nbGroups += nbProbed;
      }
    }
    return t.size() == 0 ? 0.0 : static_cast<double>(nbGroups) / static_cast<double>(t.size());
  }

  /// The group of the index of 't' holding the element of key 'key', which must be there.
  template <class Table, class K>
  static std::size_t IndexGroupOf(const Table& t, const K& key) {
    for (std::size_t g = 0, mask = t.heap().mask; g <= mask; ++g) {
      for (LaneMask full = t.groupAt(g).matchFull(); full != 0; full &= full - 1U) {
        if (Table::KeyOf(*t.slotAt(g, FirstLane(full))) == key) {
          return g;
        }
      }
    }
    assert(false && "the key is not in the index");
    return 0;
  }

  /// The overflow counters of 't' are the ones its elements imply: for each group and class, the number of elements of
  /// the class whose probe sequence passed over the group, exact below 15. A saturated counter (15) may stand for fewer
  /// elements, as its decrements are lost (see HashTable::uncommitIndexPos). True for a table without index.
  template <class Table>
  static bool CountersMatch(const Table& t) {
    if (!t.hasIndex()) {
      return true;
    }
    const std::size_t mask = t.heap().mask;
    std::vector<std::array<unsigned int, 8>> expected(mask + 1U, std::array<unsigned int, 8>{});
    for (std::size_t g = 0; g <= mask; ++g) {
      for (LaneMask full = t.groupAt(g).matchFull(); full != 0; full &= full - 1U) {
        const std::uint64_t h = t.hashOf(Table::KeyOf(*t.slotAt(g, FirstLane(full))));
        const unsigned int cls = FingerprintOf(h) & 7U;
        std::size_t x = static_cast<std::size_t>(h) & mask;
        for (std::size_t nbProbed = 1; x != g; x = NextGroup(x, nbProbed++, mask)) {
          if (nbProbed > mask) {
            return false;  // 'g' is not on the probe sequence of the key
          }
          ++expected[x][cls];
        }
      }
    }
    for (std::size_t g = 0; g <= mask; ++g) {
      for (unsigned int cls = 0; cls < 8U; ++cls) {
        const unsigned int actual = t.groupAt(g).counter(static_cast<std::uint8_t>(cls));
        const unsigned int nb = std::min(expected[g][cls], 15U);
        if (actual != nb && !(actual == 15U && nb < 15U)) {
          return false;
        }
      }
    }
    return true;
  }

  /// Whether the empty table 't' is in the state clear() leaves (true if it is not empty), as clear() then returns at
  /// once: for the dense storage no position used, no hole and the first position 0, and without lost decrements (see
  /// HashTable::uncommitIndexPos) neither fingerprints nor overflow counters in the index. Prints the first difference.
  template <class Table>
  static bool EmptyIsReset(const Table& t) {
    if (!t.empty()) {
      return true;
    }
    if constexpr (!Table::kFlat) {
      if (t._end != 0 || t._freeHead != Table::kNone) {
        std::fprintf(stderr, "empty table with the end position %zu and the first hole %zu\n",
                     static_cast<std::size_t>(t._end), static_cast<std::size_t>(t._freeHead));
        return false;
      }
      if (t.elems() != nullptr && t.aliveBytes()[0] != kEndByte) {
        std::fprintf(stderr, "empty table whose first alive byte is %u\n", static_cast<unsigned>(t.aliveBytes()[0]));
        return false;
      }
      bool small = false;
      if constexpr (Table::kInlineCapacity != 0) {
        small = t.isSmall();
      }
      if (!small && t.hasIndex() && t.heap().first != 0) {
        std::fprintf(stderr, "empty table whose first position is %zu\n", static_cast<std::size_t>(t.heap().first));
        return false;
      }
    }
    if (t.hasIndex() && t.heap().maxSize == Table::MaxSizeFor(t.groupCount(), t._maxLoad)) {
      for (std::size_t g = 0, mask = t.heap().mask; g <= mask; ++g) {
        if (t.groupAt(g).matchFull() != 0 || t.groupAt(g).counters() != 0) {
          std::fprintf(stderr, "empty table without lost decrements whose group %zu is not zero\n", g);
          return false;
        }
      }
    }
    return true;
  }

  /// When the insertions move the storage of the tables for the invalidation checks (see HashTable::movesForChecks).
  enum class Moves { kSometimes, kNever, kAlways };

  /// The room for elements that the user reserved in 't', kept by the invalidation checks (0 without them).
  template <class Table>
  static std::size_t Reserved([[maybe_unused]] const Table& t) {
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
    return t._reserved;
#else
    return 0;
#endif
  }

  /// Sets the moves of the invalidation checks for its scope: never for the tests of the guarantees of the tables
  /// without the checks, always for the tests of the checks. Nothing without the checks.
  class ChecksMoves {
   public:
    /// No [[maybe_unused]] before 'moves': older GCC versions reject attributes at the start of constructor parameters.
    explicit ChecksMoves(Moves moves) noexcept {
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
      static constexpr ChecksPolicy kPolicies[]{ChecksPolicy::kSometimes, ChecksPolicy::kNever, ChecksPolicy::kAlways};
      _old = std::exchange(checksPolicy, kPolicies[static_cast<int>(moves)]);
#else
      static_cast<void>(moves);
#endif
    }

    ChecksMoves(const ChecksMoves&) = delete;
    ChecksMoves(ChecksMoves&&) noexcept = delete;
    ChecksMoves& operator=(const ChecksMoves&) = delete;
    ChecksMoves& operator=(ChecksMoves&&) noexcept = delete;

    ~ChecksMoves() {
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
      checksPolicy = _old;
#endif
    }

   private:
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
    ChecksPolicy _old;
#endif
  };
};

}  // namespace hash_details
}  // namespace AMC_HASHTABLE_ABI_NAMESPACE

/// Single pass input iterator over the elements of a vector: like the ones of std::istream_iterator, its copies share
/// their position, so that a range can only be iterated once.
template <class T>
class SinglePassIterator {
 public:
  using iterator_category = std::input_iterator_tag;
  using value_type = T;
  using difference_type = std::ptrdiff_t;
  using pointer = const T*;
  using reference = const T&;

  struct Proxy {
    const T& operator*() const { return v; }
    T v;
  };

  /// End of all the ranges.
  SinglePassIterator() noexcept = default;

  SinglePassIterator(const std::vector<T>& values, std::size_t& pos) noexcept : _values(&values), _pos(&pos) {}

  reference operator*() const { return (*_values)[*_pos]; }
  pointer operator->() const { return std::addressof(**this); }

  SinglePassIterator& operator++() {
    ++*_pos;
    return *this;
  }
  Proxy operator++(int) {
    Proxy proxy{**this};
    ++*_pos;
    return proxy;
  }

  friend bool operator==(const SinglePassIterator& lhs, const SinglePassIterator& rhs) {
    return lhs.atEnd() == rhs.atEnd();
  }
  friend bool operator!=(const SinglePassIterator& lhs, const SinglePassIterator& rhs) { return !(lhs == rhs); }

 private:
  bool atEnd() const { return _values == nullptr || *_pos == _values->size(); }

  const std::vector<T>* _values = nullptr;
  std::size_t* _pos = nullptr;
};

/// Model of the iteration order of the dense storage: the key at each position of the array (or a hole), and the stack
/// of the holes (the last one left is the first one reused, all forgotten when the table becomes empty). The current
/// behavior described in docs/containers.md, only partly guaranteed (see CheckDocumentedIterationOrder). Non negative
/// keys.
class DenseOrderModel {
 public:
  bool Contains(int k) const { return _posOf.count(k) != 0; }
  std::size_t Size() const { return _posOf.size(); }
  std::size_t NbPositions() const { return _keys.size(); }

  /// Insertion of 'k', if it is absent: in the last hole left, or after the last position.
  void Insert(int k) {
    if (Contains(k)) {
      return;
    }
    std::size_t pos = _keys.size();
    if (_holes.empty()) {
      _keys.push_back(k);
    } else {
      pos = _holes.back();
      _holes.pop_back();
      _keys[pos] = k;
    }
    _posOf.emplace(k, pos);
  }

  /// Erasure of 'k', if it is present: its position becomes the last hole left, unless the table is then empty (it
  /// forgets its holes, like with clear()), or it is the last used position (the end moves back instead).
  void Erase(int k) {
    const auto it = _posOf.find(k);
    if (it == _posOf.end()) {
      return;
    }
    const std::size_t pos = it->second;
    _posOf.erase(it);
    if (_posOf.empty()) {
      Clear();
      return;
    }
    if (pos + 1U == _keys.size()) {
      _keys.pop_back();
      return;
    }
    _keys[pos] = kHole;
    _holes.push_back(pos);
  }

  /// The elements in the same order, without the holes: the next insertions go after them.
  void Compact() {
    const std::vector<int> keys = Order();
    Clear();
    for (int k : keys) {
      Insert(k);
    }
  }

  void Clear() {
    _keys.clear();
    _holes.clear();
    _posOf.clear();
  }

  /// The keys in the order of the iteration.
  std::vector<int> Order() const {
    std::vector<int> keys;
    std::copy_if(_keys.begin(), _keys.end(), std::back_inserter(keys), [](int k) { return k != kHole; });
    return keys;
  }

 private:
  static constexpr int kHole = -1;

  std::vector<int> _keys;
  std::vector<std::size_t> _holes;
  std::map<int, std::size_t> _posOf;
};

}  // namespace amc
