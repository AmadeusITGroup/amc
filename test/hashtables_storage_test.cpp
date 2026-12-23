// Tests of the storages of the hash tables: small tables without index, copies and swaps, overflow counters and lost
// decrements, growth, sizes and their limits.

#include <array>
#include <stdexcept>
#ifdef __linux__
#include <pthread.h>
#endif

#include "hashtablestestcommon.hpp"

namespace amc {

// Without index, the elements are found by a linear search: no hash, no allocation
TEST(HashTableTest, SmallStateHasNoIndexNorAllocation) {
  using Alloc = BasicAllocatorWrapper<std::pair<const int, int>, CountingAllocator>;
  using MapType = SmallHashMap<int, int, 6, ThrowingHash, std::equal_to<int>, Alloc>;
  const int64_t nbLive = CountingAllocator::NbLiveAllocations();
  {
    MapType m;
    ThrowingHash::ThrowingKey() = 3;  // the key is not hashed while the map is small
    for (int i = 0; i < static_cast<int>(MapType::kInlineCapacity); ++i) {
      m[i] = i;
    }
    EXPECT_TRUE(m.contains(3));
    EXPECT_EQ(m.bucket_count(), 0U);
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLive);
    EXPECT_THROW(m[100] = 1, HashException);  // indexing all the elements hashes 3
    EXPECT_EQ(m.size(), MapType::kInlineCapacity);
    EXPECT_EQ(m.bucket_count(), 0U);
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLive);
    ThrowingHash::ThrowingKey() = -1;
    m[100] = 1;
    EXPECT_GT(m.bucket_count(), 0U);
    EXPECT_GT(CountingAllocator::NbLiveAllocations(), nbLive);
    for (int i = 0; i < static_cast<int>(MapType::kInlineCapacity); ++i) {
      EXPECT_EQ(m.at(i), i);
    }
    m.erase(100);
#ifdef AMC_NONSTD_FEATURES
    m.shrink_to_fit();  // back to the small state
    EXPECT_EQ(m.bucket_count(), 0U);
    EXPECT_EQ(m.capacity(), MapType::kInlineCapacity);
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLive);
    EXPECT_EQ(m.at(2), 2);
#endif
    m.rehash(0);  // back to the small state too
    EXPECT_EQ(m.bucket_count(), 0U);
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLive);
    EXPECT_EQ(m.at(5), 5);
  }
  EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLive);
  ThrowingHash::ThrowingKey() = -1;
}

// The transitions of a SmallHashMap between its inline and heap storages, which share their bytes, leave it unchanged
// if the copy of an element throws: when it leaves its inline storage, and when it goes back (rehash(0),
// shrink_to_fit).
TEST(HashTableTest, FailedTransitionsOfSmallTables) {
  using MapType = SmallHashMap<int, ThrowingMoveType, 4>;
  const auto check = [](const MapType& m) {
    ASSERT_EQ(m.size(), 4U);
    for (int i = 0; i < 4; ++i) {
      ASSERT_EQ(static_cast<int32_t>(m.at(i)), i);
    }
    CheckLookups(m);
  };
  {
    MapType m;
    for (int i = 0; i < 4; ++i) {
      m.try_emplace(i, i);
    }
    for (int nbCopies = 0; nbCopies < 4; ++nbCopies) {
      ThrowingMoveType::NbCopiesBeforeThrow() = nbCopies;
      EXPECT_THROW(m.try_emplace(10, 10), CopyException);
      ThrowingMoveType::NbCopiesBeforeThrow() = -1;
      EXPECT_EQ(m.bucket_count(), 0U);
      check(m);
    }
    m.try_emplace(10, 10);
    ASSERT_GT(m.bucket_count(), 0U);
    ASSERT_EQ(m.erase(10), 1U);
    const auto nbBuckets = m.bucket_count();
    for (int nbCopies = 0; nbCopies < 4; ++nbCopies) {
      ThrowingMoveType::NbCopiesBeforeThrow() = nbCopies;
      EXPECT_THROW(m.rehash(0), CopyException);
#ifdef AMC_NONSTD_FEATURES
      ThrowingMoveType::NbCopiesBeforeThrow() = nbCopies;
      EXPECT_THROW(m.shrink_to_fit(), CopyException);
#endif
      ThrowingMoveType::NbCopiesBeforeThrow() = -1;
      EXPECT_EQ(m.bucket_count(), nbBuckets);
      check(m);
    }
    m.rehash(0);
    EXPECT_EQ(m.bucket_count(), 0U);
    check(m);
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

// The copies of trivially copy constructible elements are copies of the bytes of their slots: with the links of the
// holes, the cached hashes, the empty slots of the flat storage, and the inline elements.
TEST(HashTableTest, CopiesOfTriviallyCopyableElements) {
  using BigKey = std::array<uint64_t, 3>;
  struct BigKeyHash {
    std::size_t operator()(const BigKey& k) const noexcept { return std::hash<uint64_t>()(k[0] ^ (k[1] << 1U)); }
  };
  const auto bigKey = [](int i) { return BigKey{static_cast<uint64_t>(i), static_cast<uint64_t>(i) * 3U, 7U}; };
  HashMap<BigKey, int, BigKeyHash> cached;
  FlatHashMap<uint64_t, uint64_t> flat;
  SmallHashMap<uint32_t, uint32_t, 8> small;
  for (int i = 0; i < 300; ++i) {
    cached[bigKey(i)] = i;
    flat[static_cast<uint64_t>(i)] = static_cast<uint64_t>(i);
  }
  for (uint32_t i = 0; i < 6; ++i) {
    small[i] = i;
  }
  for (int i = 0; i < 300; i += 3) {
    ASSERT_EQ(cached.erase(bigKey(i)), 1U);
    ASSERT_EQ(flat.erase(static_cast<uint64_t>(i)), 1U);
  }
  ASSERT_EQ(small.erase(2), 1U);
  auto cachedCopy = cached;
  auto flatCopy = flat;
  auto smallCopy = small;
  EXPECT_TRUE(cachedCopy == cached);
  EXPECT_TRUE(flatCopy == flat);
  EXPECT_TRUE(smallCopy == small);
  // the last hole (of the key 297) is reused first, in the copy like in the original
  cachedCopy[bigKey(1000)] = 1000;
  cached[bigKey(1000)] = 1000;
  EXPECT_TRUE(std::next(cached.find(bigKey(296))) == cached.find(bigKey(1000)));
  EXPECT_TRUE(std::next(cachedCopy.find(bigKey(296))) == cachedCopy.find(bigKey(1000)));
  for (int i = 300; i < 400; ++i) {
    cachedCopy[bigKey(i)] = i;
    flatCopy[static_cast<uint64_t>(i)] = static_cast<uint64_t>(i);
  }
  smallCopy[100] = 100;  // in the hole of the inline storage
  EXPECT_EQ(smallCopy.bucket_count(), 0U);
  EXPECT_EQ(cachedCopy.size(), 301U);
  EXPECT_EQ(flatCopy.size(), 300U);
  EXPECT_EQ(smallCopy.size(), 6U);
  CheckLookups(cachedCopy);
  CheckLookups(flatCopy);
  CheckLookups(smallCopy);
}

#ifdef AMC_NONSTD_FEATURES
namespace {
// Reservations growing little by little do not move the elements at each of them
template <class MapType>
void CheckReservationsBeforeBatches() {
  MapType m;
  m.reserve(100);
  EXPECT_GE(m.capacity(), 100U);
  EXPECT_LT(m.capacity(), 200U);  // no element to move: not more than needed, except the room of the index
  int nbGrowths = 0;
  for (int i = 0; i < 20000; i += 10) {
    const auto capacity = m.capacity();
    m.reserve(m.size() + 10U);
    nbGrowths += m.capacity() != capacity ? 1 : 0;
    ASSERT_GE(m.capacity(), m.size() + 10U);
    for (int j = i; j < i + 10; ++j) {
      m.try_emplace(j, j);
    }
  }
  EXPECT_LT(nbGrowths, 20);
  EXPECT_EQ(m.size(), 20000U);
  CheckLookups(m);
}
}  // namespace

TEST(HashTableTest, ReservationsBeforeBatches) {
  CheckReservationsBeforeBatches<HashMap<int, int>>();
  CheckReservationsBeforeBatches<FlatHashMap<int, int>>();
  CheckReservationsBeforeBatches<SmallHashMap<int, int, 4>>();
}
#endif

// The swap of a SmallHashMap of trivially relocatable elements without index with an indexed one exchanges the bytes of
// its inline elements (holes included) with the members of the heap storage of the other one, in both directions
TEST(HashTableTest, SwapOfInlineAndIndexedSmallTables) {
  using MapType = SmallHashMap<uint32_t, uint64_t, 4>;
  MapType small;
  MapType big;
  for (uint32_t i = 0; i < 3; ++i) {
    small[i] = i;
  }
  ASSERT_EQ(small.erase(1), 1U);  // a hole in the inline storage
  for (uint32_t i = 0; i < 100; ++i) {
    big[100U + i] = i;
  }
  const auto nbBuckets = big.bucket_count();
  small.swap(big);
  EXPECT_EQ(big.size(), 2U);
  EXPECT_EQ(big.bucket_count(), 0U);
  EXPECT_EQ(small.size(), 100U);
  EXPECT_EQ(small.bucket_count(), nbBuckets);
  EXPECT_EQ(big.at(2), 2U);
  EXPECT_EQ(small.at(150), 50U);
  swap(small, big);  // the indexed one first
  EXPECT_EQ(small.size(), 2U);
  EXPECT_EQ(small.bucket_count(), 0U);
  EXPECT_EQ(big.size(), 100U);
  small[7] = 7;  // in the hole of the inline storage
  EXPECT_EQ(small.bucket_count(), 0U);
  EXPECT_EQ(small.at(0), 0U);
  EXPECT_EQ(small.at(7), 7U);
  CheckLookups(small);
  CheckLookups(big);
  big.clear();
  big.rehash(0);
  EXPECT_EQ(big.bucket_count(), 0U);
}

#ifdef __linux__
// The swap of tables whose inline storage is large does not need room for both of them in the stack
TEST(HashTableTest, SwapOfLargeInlineStorages) {
  if (hash_details::kAsanAnnotations) {
    GTEST_SKIP() << "the inline elements go aside with the annotations";
  }
  struct Element {
    std::array<unsigned char, 4000> bytes;
  };
  using MapType = SmallHashMap<int, Element, 256>;  // 1 MB
  struct Maps {
    MapType a, b, indexed;
  };
  // allocated before the stack of the thread, hence not below it: an overflow of this stack is not left unnoticed
  const auto pMaps = std::make_unique<Maps>();
  auto& [a, b, indexed] = *pMaps;
  a[1].bytes[7] = 1;
  b[2].bytes[7] = 2;
  b[3].bytes[7] = 3;
  for (int i = 0; i < 300; ++i) {
    indexed[i].bytes[7] = static_cast<unsigned char>(i);
  }
  pthread_attr_t attributes;
  ASSERT_EQ(pthread_attr_init(&attributes), 0);
  ASSERT_EQ(pthread_attr_setstacksize(&attributes, 1536U * 1024U), 0);
  const auto swapMaps = [](void* pArg) -> void* {
    auto& maps = *static_cast<Maps*>(pArg);
    maps.a.swap(maps.b);
    maps.a.swap(maps.indexed);
    return nullptr;
  };
  pthread_t thread;
  ASSERT_EQ(pthread_create(&thread, &attributes, swapMaps, pMaps.get()), 0);
  EXPECT_EQ(pthread_join(thread, nullptr), 0);
  EXPECT_EQ(pthread_attr_destroy(&attributes), 0);
  EXPECT_EQ(a.size(), 300U);
  EXPECT_EQ(a.at(299).bytes[7], 299U % 256U);
  EXPECT_EQ(b.size(), 1U);
  EXPECT_EQ(b.at(1).bytes[7], 1U);
  EXPECT_EQ(indexed.size(), 2U);
  EXPECT_EQ(indexed.at(2).bytes[7], 2U);
  EXPECT_EQ(indexed.at(3).bytes[7], 3U);
}
#endif

// The elements of the flat storage which are not trivially copy constructible are copied one by one: if a copy throws,
// the copies already made are destroyed, and the source is unchanged
TEST(HashTableTest, FlatCopiesOfElementsOwningMemory) {
  using MapType = FlatHashMap<int, ComplexTriviallyRelocatableType>;
  MapType m;
  for (int i = 0; i < 200; ++i) {
    m.try_emplace(i, static_cast<uint32_t>(i + 1));
  }
  const MapType copy(m);
  EXPECT_TRUE(copy == m);
  for (const int nbCopies : {0, 1, 100, 199}) {
    TypeStats::_stats._nbCopiesBeforeThrow = nbCopies;
    EXPECT_THROW(MapType failed(m), CopyException);
    TypeStats::_stats._nbCopiesBeforeThrow = -1;
  }
  MapType assigned;
  assigned = copy;
  EXPECT_TRUE(assigned == m);
  CheckLookups(assigned);
}

// A polymorphic value declared trivially relocatable: the flat storage moves its bytes, vtable pointer included
TEST(HashTableTest, FlatStorageOfPolymorphicElements) {
  struct Square {
    using trivially_relocatable = std::true_type;
    explicit Square(int s) : side(s) {}
    Square(const Square&) = default;
    Square& operator=(const Square&) = default;
    virtual ~Square() = default;
    virtual int area() const { return side * side; }
    int side;
  };
  FlatHashMap<int, Square> m;
  for (int i = 0; i < 1000; ++i) {
    m.emplace(i, Square(i));
  }
  m.rehash(4096);
  const FlatHashMap<int, Square> copy(m);
  for (int i = 0; i < 1000; ++i) {
    ASSERT_EQ(copy.at(i).area(), i * i);
  }
}

// A map works with any hash function, more slowly: a constant one, the identity on aligned keys
TEST(HashTableTest, DegenerateHashFunctions) {
  HashMap<uint64_t, uint64_t, ConstantHash> constant;
  for (uint64_t k = 0; k < 2000; ++k) {
    constant[k] = k;
  }
  EXPECT_LE(constant.bucket_count(), 4096U);
  for (uint64_t k = 0; k < 2000; k += 2) {
    ASSERT_EQ(constant.erase(k), 1U);
  }
  for (uint64_t k = 0; k < 2000; ++k) {
    ASSERT_EQ(constant.contains(k), k % 2 == 1);
  }
  // the overflow counters saturated: absent keys are searched in all the groups
  constant.clear();
  EXPECT_FALSE(constant.contains(3));
  constant[3] = 3;
  EXPECT_EQ(constant.at(3), 3U);

  HashSet<uint64_t> aligned;  // std::hash, the identity in libstdc++ and libc++
  for (uint64_t i = 0; i < 100000; ++i) {
    aligned.insert(i * 4096);
  }
  EXPECT_LE(aligned.bucket_count(), 262144U);
  for (uint64_t i = 0; i < 100000; ++i) {
    ASSERT_TRUE(aligned.contains(i * 4096));
  }
}

// The decrements lost by saturated overflow counters lower the growth threshold: under churn, the index is rebuilt at
// the same size, with exact counters, instead of growing.
TEST(HashTableTest, SaturatedCountersRecoverUnderChurn) {
  HashMap<uint64_t, uint64_t, ConstantHash> m;
  for (uint64_t k = 0; k < 100; ++k) {
    m[k] = k;
  }
  const auto nbBuckets = m.bucket_count();
  for (uint64_t round = 1; round < 40; ++round) {
    for (uint64_t k = 0; k < 50; ++k) {
      ASSERT_EQ(m.erase((round - 1U) * 50U + k), 1U);
      m[(round + 1U) * 50U + k] = k;
    }
    ASSERT_EQ(m.size(), 100U);
    ASSERT_EQ(m.bucket_count(), nbBuckets);
    for (uint64_t k = round * 50U; k < (round + 2U) * 50U; ++k) {
      ASSERT_TRUE(m.contains(k));
    }
    ASSERT_FALSE(m.contains(0));
  }
}

/// Keys of IdentityHash with the same home group (0) and class of fingerprints: they fill the groups 0, 1,
/// 2... of an index of at most 256 groups in their order of insertion, and saturate the overflow counters of the first
/// groups.
std::uint64_t CrowdedKey(std::uint64_t i) { return (std::uint64_t{1} << 56U) | ((i + 1U) << 8U); }

/// 40 crowded keys (see CrowdedKey) in groups 0 to 3 of a table with room for 'nbReserved' elements: the counters of
/// the groups 0 and 1 saturate (28 and 16 elements overflowed them).
template <class MapType>
void InsertCrowdedKeys(MapType& m, typename MapType::size_type nbReserved) {
  m.reserve(nbReserved);
  for (std::uint64_t i = 0; i < 40; ++i) {
    m[CrowdedKey(i)] = i;
  }
}

// The decrements lost by saturated counters lower the growth threshold below the one of the number of groups: reserve
// then rebuilds the index at the same size, and the insertions up to the reserved size do not grow it
template <class MapType>
void CheckReserveAfterLostDecrements() {
  MapType m;
  InsertCrowdedKeys(m, 40);  // 8 groups, holding 72 elements
  const auto nbBuckets = m.bucket_count();
  for (std::uint64_t i = 12; i < 40; ++i) {
    ASSERT_EQ(m.erase(CrowdedKey(i)), 1U);  // groups 1 to 3: 44 decrements lost, the threshold is 28
  }
  m.reserve(60);
  EXPECT_EQ(m.bucket_count(), nbBuckets);
#ifdef AMC_NONSTD_FEATURES
  EXPECT_GE(m.capacity(), 60U);
#endif
  const std::uint64_t* first = &m.at(CrowdedKey(0));
  for (std::uint64_t i = 100; i < 148; ++i) {
    m[CrowdedKey(i)] = i;
    ASSERT_EQ(m.bucket_count(), nbBuckets);
  }
  EXPECT_EQ(m.size(), 60U);
  EXPECT_EQ(&m.at(CrowdedKey(0)), first);  // no element moved
}

TEST(HashTableTest, ReserveAfterLostDecrements) {
  CheckReserveAfterLostDecrements<FlatHashMap<std::uint64_t, std::uint64_t, IdentityHash>>();
  CheckReserveAfterLostDecrements<HashMap<std::uint64_t, std::uint64_t, IdentityHash>>();
}

// An index rebuilt because saturated counters lost decrements keeps its size: the insertions under churn never shrink
// an index made larger by reserve. 'nbMoves' counts the rebuilds which moved the elements: they invalidate the
// references of the flat storage without growing the table, not the ones of the dense storage.
template <class MapType>
void CheckLostDecrementsKeepReservedIndex(int& nbMoves) {
  MapType m;
  InsertCrowdedKeys(m, 1000);  // 128 groups
  const auto nbBuckets = m.bucket_count();
  // the last crowded key is replaced: each erasure loses 2 decrements (groups 0 and 1), until an insertion rebuilds
  // the index (about every 560 replacements)
  std::uint64_t last = 39;
#ifdef AMC_NONSTD_FEATURES
  int nbRebuilds = 0;
#endif
  for (std::uint64_t i = 40; i < 2000; ++i) {
    ASSERT_EQ(m.erase(CrowdedKey(last)), 1U);
#ifdef AMC_NONSTD_FEATURES
    ASSERT_GE(m.capacity(), m.size());  // also when the lost decrements lowered the growth threshold below the size
#endif
    const std::uint64_t* first = &m.at(CrowdedKey(0));
#ifdef AMC_NONSTD_FEATURES
    const auto capacity = m.capacity();
#endif
    m[CrowdedKey(i)] = i;
    last = i;
    ASSERT_EQ(m.bucket_count(), nbBuckets);
    if (&m.at(CrowdedKey(0)) != first) {
      ++nbMoves;
    }
#ifdef AMC_NONSTD_FEATURES
    if (m.capacity() > capacity) {
      ++nbRebuilds;  // the growth threshold lowered by the lost decrements is restored
    }
#endif
  }
#ifdef AMC_NONSTD_FEATURES
  EXPECT_GE(nbRebuilds, 2);
#endif
  EXPECT_EQ(m.size(), 40U);
  for (std::uint64_t i = 0; i < 39; ++i) {
    ASSERT_EQ(m.at(CrowdedKey(i)), i);
  }
  EXPECT_EQ(m.at(CrowdedKey(last)), last);
}

TEST(HashTableTest, LostDecrementsKeepReservedIndex) {
  int nbMoves = 0;
  CheckLostDecrementsKeepReservedIndex<FlatHashMap<std::uint64_t, std::uint64_t, IdentityHash>>(nbMoves);
  EXPECT_GE(nbMoves, 2);  // the flat storage moves its elements to each new index
  nbMoves = 0;
  CheckLostDecrementsKeepReservedIndex<HashMap<std::uint64_t, std::uint64_t, IdentityHash>>(nbMoves);
  EXPECT_EQ(nbMoves, 0);  // the dense storage keeps them in its array
}

#ifdef AMC_NONSTD_FEATURES
// The growth threshold lowered by the decrements lost by saturated counters is kept by a copy (which copies the
// counters) and when the maximum load factor is set
template <class MapType>
void CheckLoweredThresholdKept() {
  MapType m;
  InsertCrowdedKeys(m, 70);  // 8 groups, holding 72 elements
  for (std::uint64_t i = 24; i < 40; ++i) {
    ASSERT_EQ(m.erase(CrowdedKey(i)), 1U);  // groups 2 and 3: 32 decrements lost, the threshold is 40
  }
  const auto capacity = m.capacity();
  EXPECT_EQ(capacity, 40U);
  const MapType copy(m);  // the same index (the holes of the dense storage are less than half of its positions)
  EXPECT_EQ(copy.capacity(), capacity);
  CheckLookups(copy);
  m.max_load_factor(m.max_load_factor());
  EXPECT_EQ(m.capacity(), capacity);
  CheckLookups(m);
}

TEST(HashTableTest, LoweredThresholdKept) {
  CheckLoweredThresholdKept<FlatHashMap<std::uint64_t, std::uint64_t, IdentityHash>>();
  CheckLoweredThresholdKept<HashMap<std::uint64_t, std::uint64_t, IdentityHash>>();
}
#endif

// The growth of the flat storage doubles or quadruples its index: the elements of an old group in their home group go
// to the new group g + k * old count (see rehashFlat), the other ones (overflowed, also around the end of the index, or
// whose new home group is full) are placed like insertions. Keys crowding the first and the last home groups, compared
// with std::set, in the growing table and in copies whose index quadruples, then doubles.
TEST(HashTableTest, FlatGrowthWithOverflows) {
  using SetType = FlatHashSet<std::uint64_t, IdentityHash>;
  SetType s;
  std::set<std::uint64_t> ref;
  std::mt19937_64 rng(42);
  const auto checkSet = [&](const SetType& t) {
    ASSERT_EQ(t.size(), ref.size());
    for (std::uint64_t k : ref) {
      ASSERT_TRUE(t.contains(k));
    }
    for (std::uint64_t k : t) {
      ASSERT_EQ(ref.count(k), 1U);
    }
    for (int i = 0; i < 100; ++i) {
      const std::uint64_t absent = rng() | 0x8000U;  // low bits 0x8000: never inserted below
      ASSERT_FALSE(t.contains(absent));
    }
  };
  const auto check = [&] { checkSet(s); };
  std::size_t nbBuckets = s.bucket_count();
  int nbGrowths = 0;
  for (int i = 0; i < 30000; ++i) {
    const std::uint64_t r = rng();
    std::uint64_t k = r & ~std::uint64_t{0xFFFF};  // random fingerprint (high byte)
    switch (r % 40U) {
      case 0:
        k |= 0xFFFFU;  // home group: the last one of the index (up to 65536 groups), overflowing to the first one
        break;
      case 1:
        k |= 0x0000U;  // home group: the first one
        break;
      default:
        k |= (r >> 24U) & 0x7FFFU;
        break;
    }
    ASSERT_EQ(s.insert(k).second, ref.insert(k).second);
    if (s.bucket_count() != nbBuckets) {
      nbBuckets = s.bucket_count();
      ++nbGrowths;
      check();
      if (::testing::Test::HasFatalFailure()) {
        return;
      }
    }
    if (i % 3000 == 2999) {
      // erase about a third of the elements: the overflow counters of the moved elements must be exact
      for (auto it = ref.begin(); it != ref.end();) {
        if (*it % 3U == 0) {
          ASSERT_EQ(s.erase(*it), 1U);
          it = ref.erase(it);
        } else {
          ++it;
        }
      }
      check();
      if (::testing::Test::HasFatalFailure()) {
        return;
      }
      SetType quadrupled(s);
      quadrupled.rehash(4U * quadrupled.bucket_count());
      ASSERT_EQ(quadrupled.bucket_count(), 4U * s.bucket_count());
      checkSet(quadrupled);
      if (::testing::Test::HasFatalFailure()) {
        return;
      }
      // beyond kPrefetchMinGroups groups, the elements do not keep their lanes
      quadrupled.rehash(2U * quadrupled.bucket_count());
      ASSERT_EQ(quadrupled.bucket_count(), 8U * s.bucket_count());
      checkSet(quadrupled);
      if (::testing::Test::HasFatalFailure()) {
        return;
      }
    }
  }
  EXPECT_GE(nbGrowths, 10);
  check();
}

// Large indexes (the lookups of the flat storage prefetch the preferred block of their key)
TEST(HashTableTest, LargeTables) {
  HashSet<std::string> strings;
  for (int i = 0; i < 10000; ++i) {
    strings.insert(Make<std::string>(i));
  }
  strings.rehash(12U * 70000U);  // more than 8 192 groups: the elements are indexed with their hashes known ahead
  for (int i = 0; i < 10000; ++i) {
    ASSERT_TRUE(strings.contains(Make<std::string>(i)));
  }
  EXPECT_FALSE(strings.contains(Make<std::string>(10000)));

  FlatHashMap<uint32_t, uint32_t> ints;
  ints.max_load_factor(0.25F);  // an index of more than 4096 groups for fewer elements
  for (uint32_t i = 0; i < 200000; ++i) {
    ints[i * 7919U] = i;
  }
  EXPECT_GT(ints.bucket_count(), 12U * 4096U);
  for (uint32_t i = 0; i < 200000; ++i) {
    ASSERT_EQ(ints.at(i * 7919U), i);
    ASSERT_FALSE(ints.contains(i * 7919U + 1U));
  }
  CheckLookups(ints);
  for (uint32_t i = 0; i < 200000; i += 2) {
    ASSERT_EQ(ints.erase(i * 7919U), 1U);
  }
  EXPECT_EQ(ints.size(), 100000U);
  CheckLookups(ints);

  // dense storage without cached hashes: the keys are hashed ahead when a large index is rebuilt
  HashMap<uint32_t, Foo> denseInts;
  for (uint32_t i = 0; i < 60000; ++i) {
    denseInts.try_emplace(i * 7919U, static_cast<int32_t>(i % 16U));
  }
  denseInts.rehash(12U * 70000U);
  EXPECT_GE(denseInts.bucket_count(), 12U * 65536U);
  for (uint32_t i = 0; i < 60000; ++i) {
    ASSERT_EQ(static_cast<int32_t>(denseInts.at(i * 7919U)), static_cast<int32_t>(i % 16U));
  }
  CheckLookups(denseInts);
}

// The counters of a probe sequence may all be positive (they count the elements which probed past a group on their own
// sequences): a lookup still stops, after having visited all the groups.
TEST(HashTableTest, LookupStopsWhenAllCountersArePositive) {
  // With 4 groups, the home group of a key is given by its 2 low bits (identity hash), its fingerprint by its high byte
  const auto key = [](uint64_t group, uint64_t i) { return (uint64_t{0x11} << 56U) | (i << 8U) | group; };
  SmallHashSet<uint64_t, 1, IdentityHash> s;
  s.rehash(48);
  ASSERT_EQ(s.bucket_count(), 48U);
  // For each group: fill it with keys of fingerprint 0x11 (besides the one which overflowed the previous group), insert
  // one more which probes past it, and erase the fillers.
  std::vector<uint64_t> remaining;
  for (uint64_t group = 0; group < 4; ++group) {
    const uint64_t nbFillers = group == 0 ? 12 : 11;
    for (uint64_t i = 0; i <= nbFillers; ++i) {
      ASSERT_TRUE(s.insert(key(group, i)).second);
    }
    for (uint64_t i = 0; i < nbFillers; ++i) {
      ASSERT_EQ(s.erase(key(group, i)), 1U);
    }
    remaining.push_back(key(group, nbFillers));
  }
  ASSERT_EQ(s.bucket_count(), 48U);
  ASSERT_EQ(s.size(), 4U);
  for (std::size_t group = 0; group < 4; ++group) {
    EXPECT_TRUE(s.contains(remaining[group]));
    EXPECT_FALSE(s.contains(key(group, 100)));
    EXPECT_EQ(s.erase(key(group, 100)), 0U);  // the search of the insertions and erasures stops too
  }
  EXPECT_TRUE(s.insert(key(0, 100)).second);
  EXPECT_FALSE(s.insert(key(0, 100)).second);
  EXPECT_EQ(s.size(), 5U);
  CheckSetLookups(s);
}

TEST(HashTableTest, SizeTypeLimit) {
  HashSet<uint32_t, std::hash<uint32_t>, std::equal_to<uint32_t>, amc::allocator<uint32_t>, uint8_t> s;
  const auto maxSize = s.max_size();
  EXPECT_EQ(maxSize, 72U);  // 8 groups of 12 slots, 3 / 4 full: the positions in the index (16 per group) fit in 8 bits
  EXPECT_EQ(s.max_bucket_count(), 96U);
  for (uint32_t i = 0; i < maxSize; ++i) {
    s.insert(i);
  }
  EXPECT_EQ(s.size(), maxSize);
  EXPECT_THROW(s.insert(1000), std::overflow_error);
  EXPECT_EQ(s.size(), maxSize);
  EXPECT_FALSE(s.contains(1000));
  for (uint32_t i = 0; i < maxSize; ++i) {
    ASSERT_TRUE(s.contains(i));
  }
  EXPECT_THROW(s.reserve(250), std::overflow_error);
  EXPECT_THROW(s.rehash(250), std::overflow_error);
  // a maximum load factor too low for the elements: unchanged
  EXPECT_THROW(s.max_load_factor(0.5F), std::overflow_error);
  EXPECT_EQ(s.max_load_factor(), 0.75F);
  EXPECT_EQ(s.max_size(), maxSize);
  CheckSetLookups(s);

  // the inline elements of a SmallHashSet count in its maximum size, even beyond the one of its index
  using Small8 =
      SmallHashSet<uint32_t, 100, std::hash<uint32_t>, std::equal_to<uint32_t>, amc::allocator<uint32_t>, uint8_t>;
  Small8 small;
  EXPECT_EQ(small.max_size(), 100U);
  for (uint32_t i = 0; i < 100; ++i) {
    small.insert(i);
  }
  EXPECT_THROW(small.insert(1000), std::overflow_error);
  EXPECT_EQ(small.size(), 100U);
  EXPECT_EQ(small.bucket_count(), 0U);
  EXPECT_LE(small.size(), small.max_size());
  CheckSetLookups(small);

  // sized range constructors with a bucket count and flat-range pre-reservations cap estimates at the index limit, not
  // the larger inline capacity
  const std::vector<uint32_t> eightyCopies(80, 7U);
  const Small8 fromCopies(eightyCopies.begin(), eightyCopies.end(), 12);
  EXPECT_EQ(fromCopies.size(), 1U);
  EXPECT_EQ(fromCopies.bucket_count(), 12U);
  EXPECT_TRUE(fromCopies.contains(7U));
  CheckSetLookups(fromCopies);

  std::vector<uint32_t> estimatedDupes(300, 0U);
  for (uint32_t i = 0; i < 9; ++i) {
    estimatedDupes[i] = i;
  }
  const Small8 fromEstimated(estimatedDupes.begin(), estimatedDupes.end(), 12);
  EXPECT_EQ(fromEstimated.size(), 9U);
  EXPECT_EQ(fromEstimated.bucket_count(), 12U);
  for (uint32_t i = 0; i < 9; ++i) {
    EXPECT_TRUE(fromEstimated.contains(i));
  }
  CheckSetLookups(fromEstimated);

  std::vector<uint32_t> eightyDistinct(80);
  for (uint32_t i = 0; i < 80; ++i) {
    eightyDistinct[i] = i;
  }
  const Small8 inlineDistinct(eightyDistinct.begin(), eightyDistinct.end());
  EXPECT_EQ(inlineDistinct.size(), 80U);
  EXPECT_EQ(inlineDistinct.bucket_count(), 0U);
  EXPECT_THROW((Small8(eightyDistinct.begin(), eightyDistinct.end(), 12)), std::overflow_error);

  struct Mod10Hash {
    std::size_t operator()(uint32_t v) const noexcept { return std::hash<uint32_t>{}(v % 10U); }
  };
  struct Mod10Eq {
    bool operator()(uint32_t a, uint32_t b) const noexcept { return (a % 10U) == (b % 10U); }
  };
  FlatHashSet<uint32_t> flatSource(eightyDistinct.begin(), eightyDistinct.end());
  SmallHashSet<uint32_t, 100, Mod10Hash, Mod10Eq, amc::allocator<uint32_t>, uint8_t> indexedSmall(12);
  indexedSmall.insert(flatSource.begin(), flatSource.end());
  EXPECT_EQ(indexedSmall.size(), 10U);
  EXPECT_GE(indexedSmall.bucket_count(), 12U);
  CheckSetLookups(indexedSmall);

#ifdef AMC_NONSTD_FEATURES
  // a merge into a full array of elements which are copied on growth (their move may throw) counts the elements to
  // move before building them: beyond max_size(), both tables are unchanged
  HashMap<int, ThrowingMoveType, std::hash<int>, std::equal_to<int>,
          amc::allocator<std::pair<const int, ThrowingMoveType>>, uint8_t>
      full;
  for (int i = 0; i < 8; ++i) {
    full.try_emplace(i, i);
  }
  ASSERT_EQ(full.size(), full.capacity());
  HashMap<int, ThrowingMoveType> source;
  for (int i = 1000; i < 1100; ++i) {
    source.try_emplace(i, i);
  }
  EXPECT_THROW(full.merge(source), std::overflow_error);
  EXPECT_EQ(full.size(), 8U);
  EXPECT_EQ(source.size(), 100U);
  CheckLookups(full);
  CheckLookups(source);
#endif
}

namespace {

template <std::size_t N>
struct HugeKey {
  char data[N];
  bool operator==(const HugeKey&) const noexcept { return true; }
};

template <std::size_t N>
struct HugeKeyHash {
  std::size_t operator()(const HugeKey<N>&) const noexcept { return 0; }
};

template <std::size_t N>
void CheckOversizedFlatSet() {
  using SetType = FlatHashSet<HugeKey<N>, HugeKeyHash<N>>;
  SetType s;
  EXPECT_EQ(s.max_size(), 0U);
  EXPECT_EQ(s.max_bucket_count(), 0U);
  EXPECT_EQ(s.bucket_count(), 0U);
  EXPECT_TRUE(s.empty());
  EXPECT_EQ(s.begin(), s.end());
  s.reserve(0);
  s.rehash(0);
  s.clear();
  EXPECT_THROW(s.reserve(1), std::overflow_error);
  EXPECT_THROW(s.rehash(1), std::overflow_error);
  EXPECT_THROW((SetType(1)), std::overflow_error);
  EXPECT_EQ(s.bucket_count(), 0U);
  EXPECT_TRUE(s.empty());
}

}  // namespace

TEST(HashTableTest, FlatSizingOverflow) {
  using Sizing32 = hash_details::TableSizing<std::uint32_t>;
  using Sizing8 = hash_details::TableSizing<std::uint8_t>;
  using Sizing64 = hash_details::TableSizing<std::uint64_t>;
  constexpr std::size_t kMaxIndexBytes = Sizing32::kMaxIndexBytes;
  constexpr std::size_t kMaxFlatSlot = (kMaxIndexBytes - sizeof(hash_details::Group)) / hash_details::kGroupLanes;
  // Slot size where sizeof(Group) + kGroupLanes * slotBytes wraps around std::size_t to 0 (and +1 wraps to 12).
  constexpr std::size_t kWrapZeroSlot =
      (std::numeric_limits<std::size_t>::max() - sizeof(hash_details::Group) + 1U) / hash_details::kGroupLanes;
  constexpr std::size_t kMaxSizeT = std::numeric_limits<std::size_t>::max();

  static_assert(Sizing32::MaxGroupCountFor(0) == 0U, "");
  static_assert(Sizing32::MaxGroupCountFor(kMaxIndexBytes) == 1U, "");
  static_assert(Sizing32::MaxGroupCountFor(kMaxIndexBytes + 1U) == 0U, "");
  static_assert(Sizing32::MaxFlatGroupCount(kMaxFlatSlot) == 1U, "");
  static_assert(Sizing32::MaxFlatGroupCount(kMaxFlatSlot + 1U) == 0U, "");
  static_assert(Sizing32::MaxFlatGroupCount(kWrapZeroSlot) == 0U, "");
  static_assert(Sizing32::MaxFlatGroupCount(kWrapZeroSlot + 1U) == 0U, "");
  static_assert(Sizing32::MaxFlatGroupCount(kMaxSizeT) == 0U, "");

  // Runtime calls as well so coverage exercises every branch.
  volatile std::size_t zero = 0;
  volatile std::size_t maxIndexBytes = kMaxIndexBytes;
  volatile std::size_t maxFlatSlot = kMaxFlatSlot;
  volatile std::size_t wrapZeroSlot = kWrapZeroSlot;
  EXPECT_EQ(Sizing32::MaxGroupCountFor(zero), 0U);
  EXPECT_EQ(Sizing32::MaxGroupCountFor(maxIndexBytes), 1U);
  EXPECT_EQ(Sizing32::MaxGroupCountFor(maxIndexBytes + 1U), 0U);
  EXPECT_EQ(Sizing32::MaxGroupCountFor(maxIndexBytes / 2U), 2U);
  EXPECT_EQ(Sizing32::MaxGroupCountFor(kMaxSizeT), 0U);
  EXPECT_EQ(Sizing32::MaxFlatGroupCount(maxFlatSlot), 1U);
  EXPECT_EQ(Sizing32::MaxFlatGroupCount(maxFlatSlot + 1U), 0U);
  EXPECT_EQ(Sizing32::MaxFlatGroupCount(wrapZeroSlot), 0U);
  EXPECT_EQ(Sizing32::MaxFlatGroupCount(wrapZeroSlot + 1U), 0U);
  EXPECT_EQ(Sizing32::MaxFlatGroupCount(kMaxSizeT), 0U);

  EXPECT_EQ(Sizing8::MaxFlatGroupCount(1), 8U);
  EXPECT_EQ(Sizing8::MaxFlatGroupCount(maxFlatSlot), 1U);
  EXPECT_EQ(Sizing8::MaxFlatGroupCount(maxFlatSlot + 1U), 0U);
  EXPECT_EQ(Sizing64::MaxFlatGroupCount(maxFlatSlot), 1U);
  EXPECT_EQ(Sizing64::MaxFlatGroupCount(maxFlatSlot + 1U), 0U);

  // MSVC caps array sizes at 2 GiB - 1 even on 64-bit targets (error C2148).
#if !defined(_MSC_VER) || SIZE_MAX <= 0xFFFFFFFFULL
  using BoundarySet = FlatHashSet<HugeKey<kMaxFlatSlot>, HugeKeyHash<kMaxFlatSlot>>;
  BoundarySet boundary;
  EXPECT_EQ(boundary.max_size(), 9U);
  EXPECT_EQ(boundary.max_bucket_count(), 12U);
  boundary.reserve(0);
  boundary.rehash(0);
  EXPECT_THROW(boundary.reserve(10), std::overflow_error);
  EXPECT_THROW(boundary.rehash(13), std::overflow_error);

  CheckOversizedFlatSet<kMaxFlatSlot + 1U>();
  // Clang warns (-Warray-bounds) that the row increments of the flat iteration overflow a 32-bit address space for
  // such slots, which a table that can never allocate an index never executes
#if !defined(__clang__) && (SIZE_MAX <= 0xFFFFFFFFULL || defined(__GNUC__))
  CheckOversizedFlatSet<kWrapZeroSlot>();
  CheckOversizedFlatSet<kWrapZeroSlot + 1U>();
#endif
#endif
}

// reserve, rehash and shrink_to_fit give the smallest index: only the growth of an insertion quadruples a small index,
// of the dense storage or of the flat storage of slots of at most 16 bytes
TEST(HashTableTest, AskedSizesGiveTheSmallestIndex) {
  HashMap<int, int> reserved;
  reserved.reserve(10);
  EXPECT_EQ(reserved.bucket_count(), 24U);  // 2 groups of 12 slots, the smallest for 10 elements
  SmallHashMap<int, int, 4> reservedSmall;
  reservedSmall.reserve(10);
  EXPECT_EQ(reservedSmall.bucket_count(), 24U);
  HashMap<int, int> grown;
  FlatHashMap<int, int> flat;
  FlatHashMap<std::uint64_t, std::uint64_t> flat16;                 // slots of 16 bytes
  FlatHashMap<std::uint64_t, std::array<std::uint64_t, 2>> flat24;  // slots of 24 bytes
  for (int i = 0; i < 10; ++i) {
    grown[i] = i;
    flat[i] = i;
    flat16[static_cast<std::uint64_t>(i)] = 0;
    flat24[static_cast<std::uint64_t>(i)] = {};
  }
  static_assert(sizeof(decltype(flat16)::value_type) == 16U && sizeof(decltype(flat24)::value_type) == 24U, "");
  EXPECT_EQ(grown.bucket_count(), 48U);  // quadrupled from 1 group by the insertion of the 10th element
  EXPECT_EQ(flat.bucket_count(), 48U);
  EXPECT_EQ(flat16.bucket_count(), 48U);
  EXPECT_EQ(flat24.bucket_count(), 24U);  // doubled
  flat.rehash(0);
  EXPECT_EQ(flat.bucket_count(), 24U);
  CheckLookups(flat);
  grown.rehash(0);
  EXPECT_EQ(grown.bucket_count(), 24U);
  for (int i = 10; i < 40; ++i) {
    grown[i] = i;
  }
  EXPECT_EQ(grown.bucket_count(), 192U);  // 2, then 4 and 16 groups
#ifdef AMC_NONSTD_FEATURES
  grown.shrink_to_fit();
  EXPECT_EQ(grown.bucket_count(), 96U);  // 8 groups hold 72 elements
#endif
  CheckLookups(grown);
}

}  // namespace amc
