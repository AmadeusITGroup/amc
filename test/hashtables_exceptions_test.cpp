// Tests of the exception safety of the hash tables: throwing hash functions, allocation failures, throwing moves,
// copies, assignments and swaps.

#include <new>
#include <stdexcept>

#include "hashtablestestcommon.hpp"
#include "testmallocfailure.hpp"

namespace amc {

TEST(HashTableTest, ThrowingHash) {
  FlatHashMap<int, int, ThrowingHash> m;
  HashMap<int, Foo, ThrowingHash> dense;
  for (int i = 0; i < 100; ++i) {
    m[i] = i;
    dense[i] = Foo(i);
  }
  ThrowingHash::ThrowingKey() = 1000;
  EXPECT_THROW(m[1000] = 1, HashException);
  EXPECT_THROW(m.erase(1000), HashException);
  EXPECT_EQ(m.size(), 100U);
  // the hash of the elements throws when the index is rebuilt: it is unchanged
  ThrowingHash::ThrowingKey() = 50;
  const auto nbBuckets = m.bucket_count();
  EXPECT_THROW(m.rehash(SizeOf<decltype(m)>(4U * nbBuckets)), HashException);
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  EXPECT_THROW(m.reserve(1000), HashException);
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  const auto denseBuckets = dense.bucket_count();
  EXPECT_THROW(dense.reserve(1000), HashException);
  EXPECT_EQ(dense.bucket_count(), denseBuckets);
  // the erasure of an element whose hash is not cached hashes its key, before anything changes
  ThrowingHash::ThrowingKey() = -1;
  const auto it = dense.find(50);
  ThrowingHash::ThrowingKey() = 50;
  EXPECT_THROW(dense.erase(it), HashException);
  EXPECT_THROW((void)dense.extract(it), HashException);
  ThrowingHash::ThrowingKey() = -1;
  EXPECT_EQ(dense.size(), 100U);
  // range erasure whose hash throws mid-way erases the elements before the throwing key and keeps size() consistent
  {
    const auto checkEraseRange = [](const auto& src) {
      // prefix range (updates begin()) and middle range
      for (const auto& range :
           std::initializer_list<std::tuple<std::size_t, std::size_t, std::size_t>>{{0U, 5U, 10U}, {10U, 17U, 30U}}) {
        const std::size_t firstPos = std::get<0>(range);
        const std::size_t throwPos = std::get<1>(range);
        const std::size_t lastPos = std::get<2>(range);
        auto copy = src;
        std::vector<int> order;
        for (const auto& kv : copy) {
          order.push_back(kv.first);
        }
        ThrowingHash::ThrowingKey() = order[throwPos];
        EXPECT_THROW(copy.erase(std::next(copy.cbegin(), static_cast<std::ptrdiff_t>(firstPos)),
                                std::next(copy.cbegin(), static_cast<std::ptrdiff_t>(lastPos))),
                     HashException);
        ThrowingHash::ThrowingKey() = -1;
        EXPECT_EQ(copy.size(), order.size() - (throwPos - firstPos));
        if (firstPos == 0U) {
          EXPECT_EQ(copy.begin()->first, order[throwPos]);
        }
        for (std::size_t pos = 0; pos < order.size(); ++pos) {
          const bool erased = pos >= firstPos && pos < throwPos;
          EXPECT_EQ(copy.count(order[pos]), erased ? 0U : 1U) << firstPos << ' ' << throwPos << ' ' << pos;
        }
        CheckLookups(copy);
        EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(copy));
        EXPECT_TRUE(hash_details::TestAccess::CountersMatch(copy));
      }
    };
    checkEraseRange(dense);
    checkEraseRange(m);
    // the flat storage does not hash the elements of an index of a single group
    FlatHashMap<int, int, ThrowingHash> single{{1, 1}, {2, 2}, {3, 3}};
    ASSERT_EQ(single.bucket_count(), 12U);
    ThrowingHash::ThrowingKey() = std::next(single.cbegin())->first;
    EXPECT_NO_THROW(single.erase(std::next(single.cbegin()), single.cend()));
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(single.size(), 1U);
  }
  // erase_if whose hash throws mid-way erases the elements before the throwing key and keeps it and the next ones
  {
    const auto checkEraseIf = [](const auto& src) {
      using MapType = std::decay_t<decltype(src)>;
      std::vector<int> order;
      for (const auto& kv : src) {
        order.push_back(kv.first);
      }
      for (const std::size_t throwPos : {std::size_t{5}, order.size() - 1U}) {
        const auto copy = std::make_unique<MapType>(src);
        ThrowingHash::ThrowingKey() = order[throwPos];
        EXPECT_THROW(erase_if(*copy, [](const typename MapType::value_type&) { return true; }), HashException);
        ThrowingHash::ThrowingKey() = -1;
        EXPECT_EQ(copy->size(), order.size() - throwPos);
        EXPECT_EQ(copy->begin()->first, order[throwPos]);
        for (std::size_t pos = 0; pos < order.size(); ++pos) {
          EXPECT_EQ(copy->count(order[pos]), pos < throwPos ? 0U : 1U) << throwPos << ' ' << pos;
        }
        CheckLookups(*copy);
        EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*copy));
        EXPECT_TRUE(hash_details::TestAccess::CountersMatch(*copy));
      }
    };
    checkEraseIf(dense);
    checkEraseIf(m);
  }
#ifdef AMC_NONSTD_FEATURES
  // compaction of the dense storage: the keys (whose hashes are not cached) are hashed before any element moves
  ASSERT_EQ(dense.erase(10), 1U);
  ThrowingHash::ThrowingKey() = 50;
  EXPECT_THROW(dense.shrink_to_fit(), HashException);
  ThrowingHash::ThrowingKey() = -1;
  EXPECT_EQ(dense.size(), 99U);
  dense[10] = Foo(10);
#endif
  for (int i = 0; i < 100; ++i) {
    ASSERT_EQ(m.at(i), i);
    ASSERT_EQ(static_cast<int>(dense.at(i)), i);
  }
  CheckLookups(m);
  CheckLookups(dense);
}

// Erasing all the elements is clear(), which never throws nor calls the hash function, where erasing them one by one
// hashes keys: the ones of a HashMap or SmallHashMap of integers (their hashes are not stored), with a large index too,
// and the elements of a FlatHashMap out of their home group (a constant hash function).
TEST(HashTableTest, ErasureOfAllTheElementsNeverThrows) {
  struct ThrowingConstantHash {
    std::size_t operator()(int k) const {
      if (k == ThrowingHash::ThrowingKey()) {
        throw HashException();
      }
      return 0;
    }
  };
  const auto check = [](auto& m) {
    for (int i = 0; i < 30; ++i) {
      m.emplace(i, i);
    }
    ThrowingHash::ThrowingKey() = 29;  // the last element: out of its home group with the constant hash function
    typename std::remove_reference_t<decltype(m)>::iterator it;
    EXPECT_NO_THROW(it = m.erase(m.cbegin(), m.cend()));
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_TRUE(it == m.end());
    EXPECT_TRUE(m.empty());
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    for (int i = 0; i < 5; ++i) {
      m.emplace(i, i);
    }
    EXPECT_EQ(m.size(), 5U);
    CheckLookups(m);
  };
  HashMap<int, int, ThrowingHash> dense;
  check(dense);
  HashMap<int, int, ThrowingHash> largeIndex;
  largeIndex.reserve(10000);
  check(largeIndex);
  SmallHashMap<int, int, 4, ThrowingHash> small;
  check(small);
  FlatHashMap<int, int, ThrowingConstantHash> flat;
  check(flat);
}

// An erasure by iterator hashes the key of its element at most once: never if its hash is cached (keys which are not
// trivially copyable), always otherwise, also in the flat storage (triangular probing: the group before an element
// does not tell whether it is at home)
TEST(HashTableTest, HashCallsOfErasures) {
  HashMap<std::string, int, CountingHash<std::string>> cached;
  HashMap<int, Foo, CountingHash<int>> dense;
  FlatHashMap<int, int, CountingHash<int>> flat;
  for (int i = 0; i < 100; ++i) {
    cached[Make<std::string>(i)] = i;
    dense[i] = Foo(i);
    flat[i] = i;
  }
  for (int i = 0; i < 100; i += 2) {
    const auto cachedIt = cached.find(Make<std::string>(i));
    const auto denseIt = dense.find(i);
    const auto flatIt = flat.find(i);
    CountingHash<std::string>::NbCalls() = 0;
    CountingHash<int>::NbCalls() = 0;
    cached.erase(cachedIt);
    EXPECT_EQ(CountingHash<std::string>::NbCalls(), 0);
    dense.erase(denseIt);
    EXPECT_EQ(CountingHash<int>::NbCalls(), 1);
    CountingHash<int>::NbCalls() = 0;
    flat.erase(flatIt);
    EXPECT_EQ(CountingHash<int>::NbCalls(), 1);
  }
}

// An erasure by key hashes the given key once and never the key of the element it finds: erase(k) and extract(k),
// whether the hashes are cached or not, and in the flat storage. An inline SmallHashMap hashes nothing.
TEST(HashTableTest, HashCallsOfErasuresByKey) {
  HashMap<std::string, int, CountingHash<std::string>> cached;
  HashMap<int, Foo, CountingHash<int>> dense;
  FlatHashMap<int, int, CountingHash<int>> flat;
  SmallHashMap<int, int, 8, CountingHash<int>> small;
  for (int i = 0; i < 100; ++i) {
    cached[Make<std::string>(i)] = i;
    dense[i] = Foo(i);
    flat[i] = i;
  }
  for (int i = 0; i < 8; ++i) {
    small[i] = i;
  }
  for (int i = 0; i < 100; i += 2) {
    CountingHash<std::string>::NbCalls() = 0;
    EXPECT_EQ(cached.extract(Make<std::string>(i)).key(), Make<std::string>(i));
    EXPECT_EQ(cached.erase(Make<std::string>(i + 1)), 1U);
    EXPECT_EQ(CountingHash<std::string>::NbCalls(), 2);
    CountingHash<int>::NbCalls() = 0;
    EXPECT_EQ(dense.extract(i).key(), i);
    EXPECT_EQ(dense.erase(i + 1), 1U);
    EXPECT_EQ(CountingHash<int>::NbCalls(), 2);
    CountingHash<int>::NbCalls() = 0;
    EXPECT_EQ(flat.extract(i).mapped(), i);
    EXPECT_EQ(flat.erase(i + 1), 1U);
    EXPECT_EQ(CountingHash<int>::NbCalls(), 2);
  }
  EXPECT_TRUE(cached.empty());
  EXPECT_TRUE(dense.empty());
  EXPECT_TRUE(flat.empty());
  CountingHash<int>::NbCalls() = 0;
  EXPECT_EQ(small.extract(3).mapped(), 3);
  EXPECT_TRUE(small.extract(3).empty());
  EXPECT_EQ(small.erase(4), 1U);
  EXPECT_EQ(CountingHash<int>::NbCalls(), 0);
  EXPECT_EQ(small.size(), 6U);
}

#ifdef AMC_NONSTD_FEATURES
// try_emplace_hashed never hashes its key (but for the assertion checking the given hash), and the given hash finds it
// again: in a table which caches its hashes (keys which are not trivially copyable) or does not grow, the hash function
// is not called at all. A SmallHashMap leaving its inline storage only hashes its inline elements.
TEST(HashTableTest, HashCallsOfTryEmplaceHashed) {
#ifdef NDEBUG
  constexpr int kAssertCalls = 0;
#else
  constexpr int kAssertCalls = 1;  // per call of try_emplace_hashed
#endif
  HashMap<std::string, int, CountingHash<std::string>> cached;
  FlatHashMap<int, int, CountingHash<int>> flat;
  flat.reserve(1000);
  CountingHash<std::string>::NbCalls() = 0;
  CountingHash<int>::NbCalls() = 0;
  int nbEmplaces = 0;
  for (int i = 0; i < 1000; ++i, ++nbEmplaces) {
    const std::string key = Make<std::string>(i);
    ASSERT_TRUE(cached.try_emplace_hashed(std::hash<std::string>()(key), key, i).second);
    ASSERT_TRUE(flat.try_emplace_hashed(std::hash<int>()(i), i, i).second);
  }
  for (int i = 0; i < 1000; i += 7, ++nbEmplaces) {
    const std::string key = Make<std::string>(i);
    const auto cachedRet = cached.try_emplace_hashed(std::hash<std::string>()(key), key, -1);
    ASSERT_FALSE(cachedRet.second);
    ASSERT_EQ(cachedRet.first->second, i);
    const auto flatRet = flat.try_emplace_hashed(std::hash<int>()(i), i, -1);
    ASSERT_FALSE(flatRet.second);
    ASSERT_EQ(flatRet.first->second, i);
  }
  EXPECT_EQ(CountingHash<std::string>::NbCalls(), nbEmplaces * kAssertCalls);
  EXPECT_EQ(CountingHash<int>::NbCalls(), nbEmplaces * kAssertCalls);
  EXPECT_EQ(cached.size(), 1000U);
  EXPECT_EQ(flat.size(), 1000U);
  CheckLookups(cached);
  CheckLookups(flat);

  using SmallMapType = SmallHashMap<std::string, int, 4, CountingHash<std::string>>;
  constexpr int kInlineCapacity = static_cast<int>(SmallMapType::kInlineCapacity);
  SmallMapType smallMap;
  CountingHash<std::string>::NbCalls() = 0;
  for (int i = 0; i <= kInlineCapacity; ++i) {
    const std::string key = Make<std::string>(i);
    ASSERT_TRUE(smallMap.try_emplace_hashed(std::hash<std::string>()(key), key, i).second);
  }
  EXPECT_GT(smallMap.bucket_count(), 0U);
  EXPECT_EQ(CountingHash<std::string>::NbCalls(), kInlineCapacity + (kInlineCapacity + 1) * kAssertCalls);
  CheckLookups(smallMap);

#ifndef NDEBUG
  // the assertion catches a hash which is not the one of the key
  EXPECT_DEATH(cached.try_emplace_hashed(std::hash<std::string>()("other"), std::string("absent"), 0),
               "try_emplace_hashed");
#endif

  // hashes of 64 bits on all platforms, whose high byte is the fingerprint: the given hash is not truncated to a
  // std::size_t on a 32-bit platform
  FlatHashMap<std::uint64_t, int, IdentityHash> wide;
  for (std::uint64_t i = 0; i < 200; ++i) {
    const std::uint64_t key = (i << 56U) | i;
    ASSERT_TRUE(wide.try_emplace_hashed(key, key, static_cast<int>(i)).second);
  }
  for (std::uint64_t i = 0; i < 200; ++i) {
    const auto it = wide.find((i << 56U) | i);
    ASSERT_TRUE(it != wide.end());
    ASSERT_EQ(it->second, static_cast<int>(i));
  }
}

namespace {

/// The checks of PrefetchAndHashedLookups for the map 'm' of keys Make<K>(i) hashed by CountingHash<K>.
template <class MapType>
void CheckPrefetchAndHashedLookups(MapType& m, int kAssertCalls) {
  using K = typename MapType::key_type;
  int& nbCalls = CountingHash<K>::NbCalls();
  const auto hashOf = [](const K& k) { return std::hash<K>()(k); };
  std::map<int, int> expected = ToRef(m);
  for (int i = 0; i < 1100; ++i) {
    const K key = Make<K>(i);
    nbCalls = 0;
    m.prefetch(key);
    EXPECT_EQ(nbCalls, m.bucket_count() == 0 ? 0 : 1);  // no index: nothing to ask for, the key is not hashed
    nbCalls = 0;
    m.prefetch_slot(key);
    // flat storage: prefetch already asks for the element, so prefetch_slot does not hash the key
    EXPECT_EQ(nbCalls, (kFlatStorage<MapType> || m.bucket_count() == 0) ? 0 : 1);
    nbCalls = 0;
    m.prefetch_hashed(hashOf(key));
    m.prefetch_slot_hashed(hashOf(key));
    const auto it = m.find_hashed(hashOf(key), key);
    const auto cit = std::as_const(m).find_hashed(hashOf(key), key);
    const bool contained = m.contains_hashed(hashOf(key), key);
    EXPECT_EQ(nbCalls, 3 * kAssertCalls);
    ASSERT_TRUE(it == m.find(key));
    ASSERT_TRUE(cit == it);
    EXPECT_EQ(contained, m.contains(key));
    EXPECT_EQ(contained, expected.count(i) != 0);
    if (i % 3 == 0) {
      nbCalls = 0;
      EXPECT_EQ(m.erase_hashed(hashOf(key), key), contained ? 1U : 0U);
      EXPECT_EQ(nbCalls, kAssertCalls);
      expected.erase(i);
    }
  }
  EXPECT_EQ(ToRef(m), expected);
  CheckLookups(m);
}

}  // namespace

// prefetch(k) hashes 'k' if the table has an index, and changes nothing; find_hashed, contains_hashed and erase_hashed
// give the results of find, contains and erase without hashing the key (but for the assertion checking the given
// hash), in all the states of the tables: without index (prefetch then reads none of the members of the heap storage,
// over the inline elements of a SmallHashMap: AddressSanitizer would report it), inline, small and large indexes
TEST(HashTableTest, PrefetchAndHashedLookups) {
#ifdef NDEBUG
  constexpr int kAssertCalls = 0;
#else
  constexpr int kAssertCalls = 1;  // per call of a lookup taking a hash
#endif
  for (int size : {0, 3, 100, 1000}) {
    HashMap<std::string, int, CountingHash<std::string>> dense;
    FlatHashMap<int, int, CountingHash<int>> flat;
    SmallHashMap<std::string, int, 4, CountingHash<std::string>> smallMap;
    HashSet<int, CountingHash<int>> set;
    for (int i = 0; i < size; ++i) {
      dense.emplace(Make<std::string>(i * 2), i);
      flat.emplace(i * 2, i);
      smallMap.emplace(Make<std::string>(i * 2), i);
      set.insert(i * 2);
    }
    CheckPrefetchAndHashedLookups(dense, kAssertCalls);
    CheckPrefetchAndHashedLookups(flat, kAssertCalls);
    CheckPrefetchAndHashedLookups(smallMap, kAssertCalls);
    for (int i = 0; i < 100; ++i) {
      set.prefetch(i);
      set.prefetch_slot(i);
      set.prefetch_hashed(std::hash<int>()(i));
      set.prefetch_slot_hashed(std::hash<int>()(i));
      ASSERT_EQ(set.contains_hashed(std::hash<int>()(i), i), set.contains(i));
      ASSERT_TRUE(set.find_hashed(std::hash<int>()(i), i) == set.find(i));
    }
  }

  // large tables, whose lookups prefetch the slots of their flat storage themselves (see kPrefetchMinGroups)
  FlatHashMap<int, int, CountingHash<int>> large;
  large.reserve(100000);
  for (int i = 0; i < 1000; ++i) {
    large.emplace(i * 2, i);
  }
  CheckPrefetchAndHashedLookups(large, kAssertCalls);

  // heterogeneous prefetch and prefetch_slot: the key is not built
  FlatHashMap<IdKey, int, TransparentKeyHash, TransparentKeyEqual> ids;
  ids.emplace(IdKey(IdView{1}), 1);
  HashMap<IdKey, int, TransparentKeyHash, TransparentKeyEqual> denseIds;
  denseIds.emplace(IdKey(IdView{1}), 1);
  const int nbBuilt = IdKey::NbBuilt();
  ids.prefetch(IdView{1});
  ids.prefetch(IdView{2});
  ids.prefetch_slot(IdView{1});
  ids.prefetch_slot(IdView{2});
  denseIds.prefetch(IdView{1});
  denseIds.prefetch_slot(IdView{1});
  denseIds.prefetch_slot(IdView{2});
  EXPECT_EQ(IdKey::NbBuilt(), nbBuilt);
  HashMap<std::string, int, TransparentStringHash, std::equal_to<>> names{{"a", 1}};
  names.prefetch(std::string_view("a"));
  names.prefetch("b");
  names.prefetch_slot(std::string_view("a"));
  names.prefetch_slot("b");
  EXPECT_EQ(names.at("a"), 1);

#ifndef NDEBUG
  // the assertion catches a hash which is not the one of the key
  HashMap<std::string, int> m{{"absent", 0}};
  EXPECT_DEATH(static_cast<void>(m.find_hashed(std::hash<std::string>()("other"), std::string("absent"))),
               "find_hashed");
  EXPECT_DEATH(static_cast<void>(m.erase_hashed(std::hash<std::string>()("other"), std::string("absent"))),
               "erase_hashed");
#endif
}
#endif

// The key of a node, or of an element merged from another table, is hashed before the element moves: if the hash
// function throws, the element stays where it was
TEST(HashTableTest, ThrowingHashOfNodesAndMerges) {
  using MapType = HashMap<int, std::string, ThrowingHash>;
  MapType a;
  MapType b;
  for (int i = 0; i < 20; ++i) {
    a[i] = Make<std::string>(i);
    b[i + 10] = Make<std::string>(i + 10);
  }
  auto nh = a.extract(5);
  ThrowingHash::ThrowingKey() = 5;
  EXPECT_THROW(b.insert(std::move(nh)), HashException);
  ASSERT_FALSE(nh.empty());  // NOLINT(bugprone-use-after-move)
  EXPECT_EQ(nh.key(), 5);
  EXPECT_EQ(nh.mapped(), Make<std::string>(5));
  EXPECT_THROW(b.insert(b.begin(), std::move(nh)), HashException);
  ASSERT_FALSE(nh.empty());         // NOLINT(bugprone-use-after-move)
  ThrowingHash::ThrowingKey() = 3;  // a key of 'a' absent from 'b'
  EXPECT_THROW(b.merge(a), HashException);
  ThrowingHash::ThrowingKey() = -1;
  EXPECT_EQ(a.at(3), Make<std::string>(3));  // not moved from
  EXPECT_EQ(a.size() + b.size(), 39U);
  b.merge(a);
  EXPECT_EQ(a.size(), 10U);
  EXPECT_TRUE(b.insert(std::move(nh)).inserted);
  EXPECT_EQ(b.size(), 30U);
  for (int i = 0; i < 30; ++i) {
    ASSERT_EQ(b.at(i), Make<std::string>(i));
  }
  CheckLookups(a);
  CheckLookups(b);
}

namespace {
/// Inserts elements one by one, the allocations failing after 'nbSuccessful' ones: when an insertion makes the table
/// grow, it throws std::bad_alloc and leaves the map unchanged.
template <class MapType>
void CheckAllocationFailures(int nbSuccessful) {
  using K = typename MapType::key_type;
  MapType m;
  int nbFailures = 0;
  for (int i = 0; i < 300; ++i) {
    const auto ref = ToRef(m);
    const auto nbBuckets = m.bucket_count();
    K k = Make<K>(i);  // allocated before the failures
    try {
      CallWithFailingMalloc([&] { m.try_emplace(std::move(k), i); }, nbSuccessful);
    } catch (const std::bad_alloc&) {
      ++nbFailures;
      ASSERT_EQ(ToRef(m), ref);
      ASSERT_EQ(m.bucket_count(), nbBuckets);
      CheckLookups(m);
      m.try_emplace(Make<K>(i), i);
    }
    ASSERT_EQ(m.size(), static_cast<typename MapType::size_type>(i + 1));
  }
  // without successful allocation, all the growths fail (the index of 300 elements grows 5 times: it is quadrupled
  // while small, and the array of the dense storage doubles 7 times more)
  EXPECT_GE(nbFailures, nbSuccessful == 0 ? 5 : 0);
  CheckLookups(m);
  const auto ref = ToRef(m);
  const auto nbBuckets = m.bucket_count();
  CallWithFailingMalloc([&] { EXPECT_THROW(m.reserve(SizeOf<MapType>(10U * m.size())), std::bad_alloc); });
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  if (!kFlatStorage<MapType>) {
    // the new index is allocated, not the new storage of the elements
    CallWithFailingMalloc([&] { EXPECT_THROW(m.reserve(SizeOf<MapType>(10U * m.size())), std::bad_alloc); }, 1);
    EXPECT_EQ(m.bucket_count(), nbBuckets);
    // copy: the storage of the elements is allocated, not the index (or the copy of a key)
    CallWithFailingMalloc([&] { EXPECT_THROW(MapType copy(m), std::bad_alloc); }, 1);
#ifdef AMC_NONSTD_FEATURES
    // compaction: the new storage is allocated, not the new index
    m.erase(Make<K>(7));
    CallWithFailingMalloc([&] { EXPECT_THROW(m.shrink_to_fit(), std::bad_alloc); }, 1);
    EXPECT_EQ(m.bucket_count(), nbBuckets);
    m.try_emplace(Make<K>(7), 7);
#endif
  }
  CallWithFailingMalloc([&] { EXPECT_THROW(m.rehash(SizeOf<MapType>(10U * m.bucket_count())), std::bad_alloc); });
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  EXPECT_EQ(ToRef(m), ref);
  CheckLookups(m);

  // an empty table without memory gets an index and a storage together (dense storage), or none
  MapType empty;
  CallWithFailingMalloc([&] { EXPECT_THROW(empty.rehash(100), std::bad_alloc); });
  EXPECT_EQ(empty.bucket_count(), 0U);
  if constexpr (!kFlatStorage<MapType> && MapType::kInlineCapacity == 0) {
    // the index is allocated, not the storage
    CallWithFailingMalloc([&] { EXPECT_THROW(empty.rehash(100), std::bad_alloc); }, 1);
    EXPECT_EQ(empty.bucket_count(), 0U);
  }
  empty.rehash(100);
  EXPECT_GE(empty.bucket_count(), 100U);
  empty.try_emplace(Make<K>(1), 1);
  CheckLookups(empty);
}
}  // namespace

TEST(HashTableTest, AllocationFailure) {
  if (!kMallocFailureInjection) {
    GTEST_SKIP() << "no malloc failure injection on this platform";
  }
  for (int nbSuccessful = 0; nbSuccessful < 2; ++nbSuccessful) {
    CheckAllocationFailures<FlatHashMap<int, int>>(nbSuccessful);
    CheckAllocationFailures<HashMap<int, int>>(nbSuccessful);               // dense storage grown with realloc
    CheckAllocationFailures<HashMap<std::string, int>>(nbSuccessful);       // index and elements allocated apart
    CheckAllocationFailures<HashMap<int, ThrowingMoveType>>(nbSuccessful);  // elements copied when the storage grows
    CheckAllocationFailures<SmallHashMap<int, int, 4>>(nbSuccessful);
  }
}

TEST(HashTableTest, FailedInsertionChangesNothing) {
  CheckFailedInsertions<HashMap<int, int>>();
  CheckFailedInsertions<FlatHashMap<int, int>>();
  CheckFailedInsertions<HashMap<int, ComplexNonTriviallyRelocatableType>>();
  CheckFailedInsertions<HashMap<int, ThrowingMoveType>>();
  CheckFailedInsertions<SmallHashMap<int, ComplexTriviallyRelocatableType, 4>>();
  CheckFailedInsertions<SmallHashMap<int, ThrowingMoveType, 4>>();
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

// The elements whose move may throw are copied, never moved, by the hash tables (like by std::vector): a failed copy
// leaves the table unchanged
TEST(HashTableTest, ElementsWhoseMoveMayThrow) {
  using MapType = HashMap<int, ThrowingMoveType>;
  using SmallMapType = SmallHashMap<int, ThrowingMoveType, 4>;
  {
    ThrowingMoveType::NbMovesBeforeThrow() = 0;  // any move throws
    MapType m;
    SmallMapType small;
    for (int i = 0; i < 100; ++i) {
      m.try_emplace(i, i);
      small.try_emplace(i, i);
    }
    MapType other;
    other.merge(m);
    other.rehash(1000);
    other.reserve(2000);
    MapType moved(std::move(other));
    swap(moved, other);
#ifdef AMC_NONSTD_FEATURES
    other.shrink_to_fit();
#endif
    SmallMapType inlineElements{{1, 1}, {2, 2}, {3, 3}};
    SmallMapType movedInline(std::move(inlineElements));
    small.swap(movedInline);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_EQ(other.size(), 100U);
    EXPECT_EQ(small.size(), 3U);
    EXPECT_EQ(movedInline.size(), 100U);
    for (int i = 0; i < 100; ++i) {
      ASSERT_EQ(other.at(i), i);
      ASSERT_EQ(movedInline.at(i), i);
    }
    EXPECT_EQ(small.at(3), 3);
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);

  // a copy throwing when the table grows, at the insertion of a node whose element is copied after the others
  {
    MapType source;
    for (int i = 0; i < 200; ++i) {
      source.try_emplace(i, i);
    }
    MapType m;
    SmallMapType small;
    int nbFailures = 0;
    for (int i = 0; i < 200; ++i) {
      auto node = source.extract(i);
      const auto size = m.size();
      const auto nbBuckets = m.bucket_count();
      ThrowingMoveType::NbCopiesBeforeThrow() = static_cast<int>(size);
      try {
        m.insert(std::move(node));
      } catch (const CopyException&) {
        ++nbFailures;
        ASSERT_FALSE(node.empty());  // NOLINT(bugprone-use-after-move)
        ASSERT_EQ(node.key(), i);
        ASSERT_EQ(m.size(), size);
        ASSERT_EQ(m.bucket_count(), nbBuckets);
      }
      ThrowingMoveType::NbCopiesBeforeThrow() = static_cast<int>(small.size()) / 2;
      try {
        small.try_emplace(i, i);
      } catch (const CopyException&) {
        ++nbFailures;
      }
      ThrowingMoveType::NbCopiesBeforeThrow() = -1;
      if (!node.empty()) {
        m.insert(std::move(node));
      }
      small.try_emplace(i, i);
    }
    EXPECT_GE(nbFailures, 10);
    EXPECT_EQ(m.size(), 200U);
    EXPECT_EQ(small.size(), 200U);
    for (int i = 0; i < 200; ++i) {
      ASSERT_EQ(m.at(i), i);
      ASSERT_EQ(small.at(i), i);
    }

    // inline elements: the moved from map is unchanged
    SmallMapType inlineElements{{1, 1}, {2, 2}, {3, 3}};
    ThrowingMoveType::NbCopiesBeforeThrow() = 1;
    EXPECT_THROW(SmallMapType moved(std::move(inlineElements)), CopyException);
    EXPECT_EQ(inlineElements.size(), 3U);  // NOLINT(bugprone-use-after-move)
    SmallMapType target{{7, 7}};
    ThrowingMoveType::NbCopiesBeforeThrow() = 1;
    EXPECT_THROW(target = std::move(inlineElements), CopyException);
    // the inline elements are copied aside first (their move may throw), before the destination destroys its own:
    // nothing changed
    EXPECT_EQ(target.size(), 1U);
    EXPECT_EQ(target.at(7), 7);
    EXPECT_EQ(inlineElements.size(), 3U);  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(inlineElements.at(2), 2);
    // an empty destination cannot hold the source: the elements are copied once, directly into it
    SmallMapType empty;
    ThrowingMoveType::NbCopiesBeforeThrow() = 1;
    EXPECT_THROW(empty = std::move(inlineElements), CopyException);
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(inlineElements.size(), 3U);  // NOLINT(bugprone-use-after-move)
    // the second copy (from aside into the destination) throws: the destination is left empty, and so is the source
    // of a move (documented exceptions to the strong guarantee)
    ThrowingMoveType::NbCopiesBeforeThrow() = 4;
    EXPECT_THROW(target = inlineElements, CopyException);
    EXPECT_TRUE(target.empty());
    EXPECT_EQ(inlineElements.size(), 3U);
    SmallMapType inlineCopy = inlineElements;
    target[7] = 7;
    ThrowingMoveType::NbCopiesBeforeThrow() = 4;
    EXPECT_THROW(target = std::move(inlineCopy), CopyException);
    EXPECT_TRUE(target.empty());
    EXPECT_TRUE(inlineCopy.empty());  // NOLINT(bugprone-use-after-move)
    target[7] = 7;
    // a swap of inline elements empties both maps if a copy throws
    target = {{8, 8}};
    ThrowingMoveType::NbCopiesBeforeThrow() = 1;
    EXPECT_THROW(target.swap(inlineElements), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_TRUE(target.empty());
    EXPECT_TRUE(inlineElements.empty());
    target[1] = 1;
    EXPECT_EQ(target.at(1), 1);

    // back to the inline storage, compaction, element built aside then copied into its place
    SmallMapType indexed{{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}};
    indexed.erase(5);
    ThrowingMoveType::NbCopiesBeforeThrow() = 1;
    EXPECT_THROW(indexed.rehash(0), CopyException);
    EXPECT_GT(indexed.bucket_count(), 0U);
    EXPECT_EQ(indexed.size(), 4U);
    EXPECT_EQ(indexed.at(4), 4);
    MapType holes;
    for (int i = 0; i < 20; ++i) {
      holes.try_emplace(i, i);
    }
    holes.erase(3);
#ifdef AMC_NONSTD_FEATURES
    ThrowingMoveType::NbCopiesBeforeThrow() = 3;
    EXPECT_THROW(holes.shrink_to_fit(), CopyException);
    EXPECT_EQ(holes.size(), 19U);
    EXPECT_GT(holes.capacity(), 19U);
#endif
    ThrowingMoveType::NbCopiesBeforeThrow() = 0;
    EXPECT_THROW(holes.emplace(std::piecewise_construct, std::forward_as_tuple(3), std::forward_as_tuple(3)),
                 CopyException);
    EXPECT_EQ(holes.size(), 19U);
    EXPECT_FALSE(holes.contains(3));
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_TRUE(holes.emplace(std::piecewise_construct, std::forward_as_tuple(3), std::forward_as_tuple(3)).second);
    CheckLookups(holes);
    CheckLookups(indexed);
    SmallMapType withRoom{{1, 1}};
    ThrowingMoveType::NbCopiesBeforeThrow() = 0;
    EXPECT_THROW(withRoom.emplace(std::piecewise_construct, std::forward_as_tuple(2), std::forward_as_tuple(2)),
                 CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(withRoom.size(), 1U);
    EXPECT_TRUE(withRoom.emplace(std::piecewise_construct, std::forward_as_tuple(2), std::forward_as_tuple(2)).second);
    EXPECT_EQ(withRoom.at(2), 2);

    // nodes: a failed move leaves the target node empty and the source node unchanged
    auto n1 = holes.extract(1);
    auto n2 = holes.extract(2);
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW(n2 = std::move(n1), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_TRUE(n2.empty());
    ASSERT_FALSE(n1.empty());  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(n1.mapped(), 1);
    // also its key, which is copied rather than moved when the move of the mapped value may throw (std::pair moves its
    // key first): a node given back by the insertion of a present key keeps its element if this move throws
    using StringMapType = HashMap<std::string, ThrowingMoveType>;
    StringMapType strings;
    for (int i = 0; i < 3; ++i) {
      strings.try_emplace(Make<std::string>(i), i);
    }
    StringMapType::node_type s1 = strings.extract(Make<std::string>(1));
    StringMapType::node_type s2 = strings.extract(Make<std::string>(2));
    strings.try_emplace(Make<std::string>(1), 10);
    ThrowingMoveType::NbMovesBeforeThrow() = 0;  // the next move throws, once
    EXPECT_THROW(s2 = std::move(s1), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW(StringMapType::node_type moved(std::move(s1)), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW(strings.insert(std::move(s1)), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_TRUE(s2.empty());
    ASSERT_FALSE(s1.empty());  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(s1.key(), Make<std::string>(1));
    EXPECT_EQ(s1.mapped(), 1);
    EXPECT_EQ(strings.at(Make<std::string>(1)), 10);
    StringMapType::insert_return_type ret = strings.insert(std::move(s1));
    EXPECT_FALSE(ret.inserted);
    ASSERT_FALSE(ret.node.empty());
    EXPECT_EQ(ret.node.key(), Make<std::string>(1));
    EXPECT_EQ(ret.node.mapped(), 1);
    // a key whose move may throw moves with its mapped value, whose move cannot throw: neither moves if the key throws
    HashMap<ThrowingMoveType, int, ConvHash> throwingKeys{{1, 1}, {2, 2}};
    auto k1 = throwingKeys.extract(1);
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW(auto moved(std::move(k1)), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    ASSERT_FALSE(k1.empty());  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(static_cast<int32_t>(k1.key()), 1);
    EXPECT_EQ(k1.mapped(), 1);
    HashSet<ThrowingMoveType, ConvHash> set{1, 2, 3};
    ThrowingMoveType::NbCopiesBeforeThrow() = 0;
    EXPECT_THROW((void)set.extract(2), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(set.size(), 3U);
    EXPECT_TRUE(set.contains(2));
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

#ifdef AMC_NONSTD_FEATURES
namespace {
/// Element whose moves may throw, declared trivially relocatable: the hash tables relocate it with memcpy, but copy it
/// out of a node handle (see ThrowingMoveType).
struct RelocatableThrowingMoveType : ThrowingMoveType {
  using trivially_relocatable = std::true_type;
  using ThrowingMoveType::ThrowingMoveType;
};

namespace {
struct FirstOfPairHash {
  template <class P>
  std::size_t operator()(const P& p) const {
    return std::hash<int>()(static_cast<int>(p.second));
  }
};
}  // namespace

// The node of a set of pairs moves both members, also when the move of the second one may throw: only the node of a map
// copies its key then. The first one here cannot be copied, although it is said to be copy constructible.
TEST(HashTableTest, NodesOfSetsOfPairsAreMoved) {
  using Pair = std::pair<std::vector<std::unique_ptr<int>>, ThrowingMoveType>;
  static_assert(std::is_copy_constructible<Pair::first_type>::value, "std::vector does not look at its elements");
  using SetType = HashSet<Pair, FirstOfPairHash>;
  static SetType::node_type node;  // GCC 13 warns that a local one moves an uninitialized element
  EXPECT_TRUE(node.empty());
  SetType::node_type other(std::move(node));
  EXPECT_TRUE(other.empty());
  other = SetType::node_type();
  EXPECT_TRUE(other.empty());

  using CountedPair = std::pair<std::shared_ptr<int>, ThrowingMoveType>;
  using CountedSet = HashSet<CountedPair, FirstOfPairHash>;
  const auto counted = std::make_shared<int>(1);
  CountedSet::node_type counting;
  {
    CountedSet s;
    s.emplace(counted, 1);
    counting = s.extract(s.begin());
  }
  EXPECT_EQ(counted.use_count(), 2);
  ThrowingMoveType::NbMovesBeforeThrow() = 0;
  EXPECT_THROW(CountedSet::node_type moved(std::move(counting)), MoveForbiddenException);
  ThrowingMoveType::NbMovesBeforeThrow() = -1;
  EXPECT_EQ(counting.value().first, nullptr);  // moved, not copied  NOLINT(bugprone-use-after-move)
}

// The element of a node is copied (its move may throw) before a full table grows for it: if the copy throws, the table
// is unchanged (same buckets, elements in place, still inline for a SmallHashMap), and so is the node
template <class MapType>
void CheckFailedNodeInsertionIntoFullTable() {
  MapType source{{1000, 1000}};
  typename MapType::node_type nh = source.extract(1000);
  MapType m{{0, 0}};
  while (m.size() < m.capacity()) {
    m.try_emplace(static_cast<int>(m.size()), static_cast<int>(m.size()));
  }
  const auto nbBuckets = m.bucket_count();
  const auto* first = &*m.begin();
  ThrowingMoveType::NbCopiesBeforeThrow() = 0;
  EXPECT_THROW(m.insert(std::move(nh)), CopyException);
  ThrowingMoveType::NbCopiesBeforeThrow() = -1;
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  EXPECT_EQ(&*m.begin(), first);
  ASSERT_FALSE(nh.empty());  // NOLINT(bugprone-use-after-move)
  EXPECT_EQ(nh.key(), 1000);
  EXPECT_EQ(nh.mapped(), 1000);
  EXPECT_TRUE(m.insert(std::move(nh)).inserted);
  EXPECT_EQ(m.at(1000), 1000);
  CheckLookups(m);
}
}  // namespace

TEST(HashTableTest, FailedNodeInsertionIntoFullTable) {
  CheckFailedNodeInsertionIntoFullTable<FlatHashMap<int, RelocatableThrowingMoveType>>();
  CheckFailedNodeInsertionIntoFullTable<HashMap<int, RelocatableThrowingMoveType>>();
  CheckFailedNodeInsertionIntoFullTable<SmallHashMap<int, RelocatableThrowingMoveType, 4>>();
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}
#endif

// emplace with other arguments than a key and a mapped value builds the element aside before searching its key
TEST(HashTableTest, EmplaceOfOtherArguments) {
  HashMap<int, std::string, ThrowingHash> m;
  for (int i = 0; i < 3; ++i) {
    EXPECT_TRUE(m.emplace(std::piecewise_construct, std::forward_as_tuple(i), std::forward_as_tuple(3, 'a')).second);
  }
  auto ret = m.emplace(std::piecewise_construct, std::forward_as_tuple(1), std::forward_as_tuple(3, 'b'));
  EXPECT_FALSE(ret.second);
  EXPECT_EQ(ret.first->second, "aaa");
  ThrowingHash::ThrowingKey() = 5;
  EXPECT_THROW(m.emplace(std::piecewise_construct, std::forward_as_tuple(5), std::forward_as_tuple(3, 'c')),
               HashException);
  ThrowingHash::ThrowingKey() = -1;
  EXPECT_EQ(m.size(), 3U);
  CheckLookups(m);
  while (m.size() < 100) {
    ret = m.emplace(std::piecewise_construct, std::forward_as_tuple(static_cast<int>(m.size()) + 10),
                    std::forward_as_tuple(3, 'b'));
    EXPECT_TRUE(ret.second);
  }
  EXPECT_EQ(m.at(50), "bbb");
  CheckLookups(m);

  // non const at() and an absent key
  EXPECT_THROW(m.at(1000) = "x", std::out_of_range);
  // move construction with an equal allocator: the storage is taken
  const auto nbBuckets = m.bucket_count();
  HashMap<int, std::string, ThrowingHash> moved(std::move(m), m.get_allocator());
  EXPECT_TRUE(m.empty());  // NOLINT(bugprone-use-after-move)
  EXPECT_EQ(moved.bucket_count(), nbBuckets);
  EXPECT_EQ(moved.at(50), "bbb");
}

// The assignments leave the map unchanged if an exception is thrown
TEST(HashTableTest, ThrowingAssignments) {
  using MapType = HashMap<int, ComplexTriviallyRelocatableType>;
  MapType m;
  MapType other;
  for (int i = 0; i < 20; ++i) {
    m.try_emplace(i, static_cast<uint32_t>(i));
    other.try_emplace(-i, static_cast<uint32_t>(i));
  }
  TypeStats::_stats._nbCopiesBeforeThrow = 5;
  EXPECT_THROW(other = m, CopyException);
  TypeStats::_stats._nbCopiesBeforeThrow = -1;
  EXPECT_EQ(other.size(), 20U);  // the copy is built aside: nothing changed
  EXPECT_EQ(static_cast<uint32_t>(other.at(-3)), 3U);
  EXPECT_EQ(m.size(), 20U);
  other[3] = 3U;
  CheckLookups(other);

  // elements copied one by one between unequal allocators (their move may throw): both maps are unchanged
  using Arena = ArenaAllocatorOf<std::pair<const int, ThrowingMoveType>>;
  using ArenaMap = HashMap<int, ThrowingMoveType, std::hash<int>, std::equal_to<int>, Arena>;
  {
    ArenaMap a(Arena(ArenaAllocator(1)));
    ArenaMap b(Arena(ArenaAllocator(2)));
    for (int i = 0; i < 20; ++i) {
      a.try_emplace(i, i);
      b.try_emplace(i + 100, i);
    }
    ThrowingMoveType::NbCopiesBeforeThrow() = 3;
    EXPECT_THROW(b = std::move(a), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(a.size(), 20U);  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(b.size(), 20U);
    EXPECT_EQ(b.at(101), 1);
    b[1] = 1;
    CheckLookups(b);
    ThrowingMoveType::NbCopiesBeforeThrow() = 3;
    EXPECT_THROW(ArenaMap c(std::move(a), Arena(ArenaAllocator(3))), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(a.size(), 20U);  // NOLINT(bugprone-use-after-move)
    b = std::move(a);
    EXPECT_EQ(b.size(), 20U);
    EXPECT_TRUE(a.empty());  // NOLINT(bugprone-use-after-move)

    // extraction of an element whose copy throws: nothing changed
    ThrowingMoveType::NbCopiesBeforeThrow() = 0;
    EXPECT_THROW((void)b.extract(1), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(b.size(), 20U);
    EXPECT_EQ(b.at(1), 1);
    CheckLookups(b);
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

namespace {
/// Hash of integers with a seed per table: a table whose elements are indexed with the hash of another table finds
/// nothing (and an erasure may never stop). Its copies or its assignments may throw.
struct SeededHash {
  static int& NbCopiesBeforeThrow() {
    static int nbCopiesBeforeThrow = -1;
    return nbCopiesBeforeThrow;
  }
  static bool& AssignmentThrows() {
    static bool assignmentThrows = false;
    return assignmentThrows;
  }

  explicit SeededHash(std::size_t seed = 0) : _seed(seed) {}
  SeededHash(const SeededHash& o) : _seed(o._seed) {
    int& nbCopies = NbCopiesBeforeThrow();
    if (nbCopies >= 0 && nbCopies-- == 0) {
      throw HashException();
    }
  }
  SeededHash(SeededHash&&) = default;
  SeededHash& operator=(const SeededHash& o) {
    if (AssignmentThrows()) {
      throw HashException();
    }
    SeededHash copy(o);
    _seed = copy._seed;
    return *this;
  }
  SeededHash& operator=(SeededHash&&) = default;
  ~SeededHash() = default;

  std::size_t operator()(int k) const noexcept {
    return std::hash<int>()(k) ^ static_cast<std::size_t>(_seed * 0x9E3779B97F4A7C15ULL);
  }

  std::size_t _seed;
};
}  // namespace

// A failed assignment never leaves the elements of a table indexed with the hash function of another one: the hash
// function, the key equality predicate and the maximum load factor are only replaced once the old elements are gone
TEST(HashTableTest, FailedAssignmentKeepsItsHashFunction) {
  using Arena = ArenaAllocatorOf<std::pair<const int, ThrowingMoveType>>;
  using MapType = HashMap<int, ThrowingMoveType, SeededHash, std::equal_to<int>, Arena>;
  const auto check = [](const MapType& m, int nbElements) {
    ASSERT_EQ(m.size(), static_cast<typename MapType::size_type>(nbElements));
    for (int i = 0; i < nbElements; ++i) {
      ASSERT_EQ(m.at(i), i) << "the elements are not indexed with the hash function of the map";
    }
    CheckLookups(m);
  };
  {
    // unequal allocators which do not propagate: the elements are copied one by one (their move may throw)
    MapType a(0, SeededHash(1), std::equal_to<int>(), Arena(ArenaAllocator(1)));
    MapType b(0, SeededHash(2), std::equal_to<int>(), Arena(ArenaAllocator(2)));
    for (int i = 0; i < 40; ++i) {
      a.try_emplace(i, i);
      b.try_emplace(i, i);
    }
    ThrowingMoveType::NbCopiesBeforeThrow() = 10;
    EXPECT_THROW(b = std::move(a), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    check(b, 40);
    check(a, 40);  // NOLINT(bugprone-use-after-move)
    // the copy of the hash function of the source throws, before anything else
    SeededHash::NbCopiesBeforeThrow() = 0;
    EXPECT_THROW(b = std::move(a), HashException);
    SeededHash::NbCopiesBeforeThrow() = -1;
    check(b, 40);
    SeededHash::NbCopiesBeforeThrow() = 0;
    EXPECT_THROW(b = a, HashException);
    SeededHash::NbCopiesBeforeThrow() = -1;
    check(b, 40);
    // the copy of an element throws
    ThrowingMoveType::NbCopiesBeforeThrow() = 10;
    EXPECT_THROW(b = a, CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    check(b, 40);
    // the allocation of the copy fails
    if (kMallocFailureInjection) {
      CallWithFailingMalloc([&] { EXPECT_THROW(b = a, std::bad_alloc); });
      check(b, 40);
    }
    b = std::move(a);  // and the assignment finally succeeds, with the hash function of the source
    check(b, 40);
    EXPECT_TRUE(a.empty());  // NOLINT(bugprone-use-after-move)
  }
  {
    // equal allocators: the storage of the source is taken aside, then the assignment of the hash function throws
    // once the old elements are destroyed: the elements of the source are destroyed with the table aside (no leak)
    MapType a(0, SeededHash(1), std::equal_to<int>(), Arena(ArenaAllocator(3)));
    MapType b(0, SeededHash(2), std::equal_to<int>(), Arena(ArenaAllocator(3)));
    for (int i = 0; i < 40; ++i) {
      a.try_emplace(i, i);
      b.try_emplace(i, i);
    }
    MapType c = a;
    SeededHash::AssignmentThrows() = true;
    EXPECT_THROW(b = std::move(a), HashException);
    EXPECT_TRUE(b.empty());  // documented: both tables are left empty
    EXPECT_TRUE(a.empty());  // NOLINT(bugprone-use-after-move)
    EXPECT_THROW(a = c, HashException);
    EXPECT_TRUE(a.empty());
    check(c, 40);
    // an empty table takes the storage of the source directly: the source is unchanged if the assignment throws
    EXPECT_THROW(b = std::move(c), HashException);
    SeededHash::AssignmentThrows() = false;
    check(c, 40);  // NOLINT(bugprone-use-after-move)
    for (int i = 0; i < 10; ++i) {
      b.try_emplace(i, i);
    }
    check(b, 10);
    b = std::move(c);
    check(b, 40);
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

namespace {
struct SwapException {};

/// std::equal_to<int> whose swap throws SwapException while 'Throws()' is set: a swap of tables exchanges their hash
/// functions first.
struct ThrowingSwapEqual {
  static bool& Throws() {
    static bool throws = false;
    return throws;
  }

  bool operator()(int lhs, int rhs) const noexcept { return lhs == rhs; }

  friend void swap(ThrowingSwapEqual&, ThrowingSwapEqual&) {
    if (Throws()) {
      throw SwapException();
    }
  }
};

/// Swaps tables of 'nbElements' elements with the SeededHash of other seeds, whose exchange of the predicates throws
/// once the hash functions are exchanged: both are emptied, then filled again with their new hash functions. Room for
/// 'reserved' elements makes the index of a dense storage sparse enough for clear() to remove the elements from it one
/// by one: looked up with the other hash function, they would never be found. The tables are on the heap, for their
/// annotations (see AsanAnnotationsOfFailures).
template <class MapType>
void CheckFailedSwapOfThePredicates(int nbElements, typename MapType::size_type reserved) {
  const auto pA = std::make_unique<MapType>(0, SeededHash(1));
  const auto pB = std::make_unique<MapType>(0, SeededHash(2));
  MapType& a = *pA;
  MapType& b = *pB;
  a.reserve(reserved);
  b.reserve(reserved);
  for (int i = 0; i < nbElements; ++i) {
    a.try_emplace(i, i);
    b.try_emplace(100 + i, i);
  }
  ThrowingSwapEqual::Throws() = true;
  EXPECT_THROW(a.swap(b), SwapException);
  ThrowingSwapEqual::Throws() = false;
  EXPECT_TRUE(a.empty());
  EXPECT_TRUE(b.empty());
  CheckLookups(a);
  CheckLookups(b);
  for (int i = 0; i < 40; ++i) {
    a.try_emplace(i, i);
    b.try_emplace(i, i);
  }
  EXPECT_EQ(a.size(), 40U);
  EXPECT_EQ(b.size(), 40U);
  CheckLookups(a);
  CheckLookups(b);
}
}  // namespace

// A swap whose exchange of the key equality predicates throws, after the one of the hash functions, empties both
// tables without looking up their elements (which would never stop).
TEST(HashTableTest, FailedSwapOfThePredicates) {
  CheckFailedSwapOfThePredicates<HashMap<int, int, SeededHash, ThrowingSwapEqual>>(3, 1000);
  CheckFailedSwapOfThePredicates<HashMap<int, int, SeededHash, ThrowingSwapEqual>>(300, 300);
  CheckFailedSwapOfThePredicates<FlatHashMap<int, int, SeededHash, ThrowingSwapEqual>>(3, 1000);
  CheckFailedSwapOfThePredicates<SmallHashMap<int, int, 4, SeededHash, ThrowingSwapEqual>>(3, 0);
  CheckFailedSwapOfThePredicates<SmallHashMap<int, int, 4, SeededHash, ThrowingSwapEqual>>(3, 1000);
}

// A swap of a SmallHashMap whose elements are inline with one whose elements are not, whose copy of the inline
// elements throws (their move may throw): both are emptied without looking up their elements with the exchanged hash
// functions, and the heap storage is deallocated by an allocator of the arena it comes from (the allocators propagate
// on swap, and are exchanged once the inline elements are aside).
TEST(HashTableTest, FailedSwapOfInlineElements) {
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  using Alloc = PropagatingArenaAllocator<std::pair<const int, ThrowingMoveType>>;
  using MapType = SmallHashMap<int, ThrowingMoveType, 4, SeededHash, std::equal_to<int>, Alloc>;
  const auto nbMismatches = ArenaAllocator::NbArenaMismatches();
  const auto nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  // the copies of the inline elements into a table aside (0 to 2), then from it into the inline storage of the other
  // table, once the allocators and the heap storage changed hands (3 to 5)
  for (int nbCopies = 0; nbCopies < 6; ++nbCopies) {
    // on the heap, for the annotations of their inline storages (see AsanAnnotationsOfFailures)
    const auto pSmall = std::make_unique<MapType>(0, SeededHash(1), std::equal_to<int>(), Alloc(ArenaAllocator(1)));
    const auto pLarge = std::make_unique<MapType>(0, SeededHash(2), std::equal_to<int>(), Alloc(ArenaAllocator(2)));
    MapType& small = *pSmall;
    MapType& large = *pLarge;
    large.reserve(1000);  // a sparse index (see CheckFailedSwapOfThePredicates)
    for (int i = 0; i < 3; ++i) {
      small.try_emplace(i, i);
    }
    for (int i = 0; i < 6; ++i) {
      large.try_emplace(100 + i, i);
    }
    ThrowingMoveType::NbCopiesBeforeThrow() = nbCopies;
    EXPECT_THROW(small.swap(large), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_TRUE(small.empty());
    EXPECT_TRUE(large.empty());
    for (int i = 0; i < 20; ++i) {
      small.try_emplace(i, i);
      large.try_emplace(i, i);
    }
    CheckLookups(small);
    CheckLookups(large);
    small.swap(large);
    CheckLookups(small);
    EXPECT_EQ(large.size(), 20U);
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbMismatches);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

namespace {
/// Hash function whose swap cannot throw, unlike its copy.
struct ThrowingCopyNothrowSwapHash : ThrowingCopyHash {
  friend void swap(ThrowingCopyNothrowSwapHash&, ThrowingCopyNothrowSwapHash&) noexcept {}
};

// A failed assignment of a braced list changes nothing, whatever fails, and a successful one keeps the buckets, hence
// the room given to reserve.
template <class MapType>
void CheckBracedListAssignments() {
  using V = typename MapType::mapped_type;
  const std::pair<const int, V> elems[] = {{100, V(1)}, {101, V(2)}, {102, V(3)}, {103, V(4)}, {104, V(5)}};
  for (const int nbElements : {0, 3, 20}) {
    for (const int reserved : {0, 100}) {
      const auto pMap = std::make_unique<MapType>();  // on the heap, see FailedSwapOfInlineElements
      MapType& m = *pMap;
      m.reserve(SizeOf<MapType>(static_cast<std::size_t>(reserved)));
      for (int i = 0; i < nbElements; ++i) {
        m.try_emplace(i, i);
      }
      const auto nbBuckets = m.bucket_count();
      for (int nbCopies = 5; nbCopies < 9; ++nbCopies) {  // the first ones build the list
        ThrowingMoveType::NbCopiesBeforeThrow() = nbCopies;
        EXPECT_THROW((m = {elems[0], elems[1], elems[2], elems[3], elems[4]}), CopyException);
        ThrowingMoveType::NbCopiesBeforeThrow() = -1;
        EXPECT_EQ(m.size(), static_cast<std::size_t>(nbElements));
        EXPECT_EQ(m.bucket_count(), nbBuckets);
        for (int i = 0; i < nbElements; ++i) {
          EXPECT_EQ(m.at(i), i);
        }
      }
      m = {elems[0], elems[1], elems[2], elems[3], elems[4], elems[0]};
      EXPECT_EQ(m.size(), 5U);
      EXPECT_EQ(m.at(104), 5);
      EXPECT_GE(m.bucket_count(), nbBuckets);
      CheckLookups(m);
      if (reserved != 0) {
        EXPECT_EQ(m.bucket_count(), nbBuckets);
        const auto* const pFirst = std::addressof(m.at(100));
        for (int i = 0; i < reserved - 5; ++i) {
          m.try_emplace(i, i);
        }
        EXPECT_EQ(std::addressof(m.at(100)), pFirst);
      }
      const auto nbBucketsBefore = m.bucket_count();
      m = {};
      EXPECT_TRUE(m.empty());
      EXPECT_EQ(m.bucket_count(), nbBucketsBefore);
    }
  }
}

// Copying an element may throw, but not moving it: a list which fits goes to the storage reserved.
template <class MapType>
void CheckBracedListAssignmentsInPlace() {
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  m.reserve(1000);
  m.try_emplace(Make<K>(1), Make<V>(1));
  const auto* const pElem = std::addressof(*m.begin());
  const typename MapType::value_type elems[] = {{Make<K>(1), Make<V>(10)}, {Make<K>(2), Make<V>(20)}};
  int& nbCopiesBeforeThrow = TypeStats::_stats._nbCopiesBeforeThrow;
  constexpr int kNbListCopies = 3;  // to build the list: GCC before 12 leaks its first elements if a next one throws
  int nbFailures = 0;
  for (bool failed = true; failed; nbFailures += static_cast<int>(failed)) {
    nbCopiesBeforeThrow = kNbListCopies + nbFailures;
    try {
      m = {elems[0], elems[1], elems[0]};
      failed = false;
    } catch (const CopyException&) {
      ASSERT_EQ(m.size(), 1U);
      ASSERT_EQ(std::addressof(*m.find(Make<K>(1))), pElem);
      ASSERT_EQ(ToInt(pElem->second), 1);
    }
    nbCopiesBeforeThrow = -1;
  }
  EXPECT_GE(nbFailures, 2);
  EXPECT_EQ(m.size(), 2U);
  EXPECT_EQ(ToInt(m.at(Make<K>(1))), 10);
  EXPECT_EQ(ToInt(m.at(Make<K>(2))), 20);
  CheckLookups(m);
  m = {elems[0]};
  EXPECT_EQ(m.size(), 1U);
  EXPECT_EQ(std::addressof(*m.begin()), pElem);
  CheckLookups(m);
}
}  // namespace

TEST(HashTableTest, BracedListAssignmentsInPlace) {
  using Complex = ComplexNonTriviallyRelocatableType;
  CheckBracedListAssignmentsInPlace<HashMap<int, Complex>>();
  CheckBracedListAssignmentsInPlace<HashMap<Complex, int, ConvHash>>();
  CheckBracedListAssignmentsInPlace<SmallHashMap<int, Complex, 4>>();
  CheckBracedListAssignmentsInPlace<FlatHashMap<int, ComplexTriviallyRelocatableType>>();
}

namespace {
// The mapped values which move without exception are moved, not copied, even if the key is const in the element (their
// pair is not a standard layout type): the references to the elements of the inner containers stay valid.
template <class MapType>
void CheckMappedValuesMove() {
  using Inner = typename MapType::mapped_type;
  MapType m;
  std::vector<const void*> addresses;
  constexpr int kNbElements = 100;
  const auto add = [&](int i) {
    Inner& inner = m[Make<std::string>(i)];
    inner.emplace(i, Make<std::string>(i));
    addresses.push_back(std::addressof(*inner.begin()));
  };
  const auto check = [&](MapType& map) {
    ASSERT_EQ(map.size(), addresses.size());
    for (std::size_t i = 0; i < addresses.size(); ++i) {
      const Inner& inner = map.at(Make<std::string>(static_cast<int>(i)));
      ASSERT_EQ(std::addressof(*inner.begin()), addresses[i]) << i;
      ASSERT_EQ(inner.begin()->second, Make<std::string>(static_cast<int>(i)));
    }
    CheckLookups(map);
  };
  for (int i = 0; i < kNbElements; ++i) {
    add(i);
    if (i < 10) {
      check(m);
    }
  }
  check(m);
  m.reserve(1000);
  m.rehash(0);
  check(m);
  auto node = m.extract(Make<std::string>(3));
  ASSERT_FALSE(node.empty());
  EXPECT_TRUE(m.insert(std::move(node)).inserted);
  check(m);
  MapType other;
  other.try_emplace("other");
  other.merge(m);
  EXPECT_TRUE(m.empty());
  EXPECT_EQ(other.erase("other"), 1U);
  check(other);
  // an element built from another one of the table, when it grows
  MapType copies;
  copies[Make<std::string>(0)].emplace(0, Make<std::string>(0));
  for (int i = 1; i < 40; ++i) {
    copies.try_emplace(Make<std::string>(i), copies.at(Make<std::string>(i - 1)));
    ASSERT_EQ(copies.at(Make<std::string>(i)).at(0), Make<std::string>(0));
    ASSERT_EQ(copies.at(Make<std::string>(i - 1)).at(0), Make<std::string>(0));
  }
}
}  // namespace

TEST(HashTableTest, MappedValuesMoveOnGrowth) {
  CheckMappedValuesMove<HashMap<std::string, HashMap<int, std::string>>>();
  CheckMappedValuesMove<SmallHashMap<std::string, HashMap<int, std::string>, 4>>();
  if constexpr (std::is_nothrow_move_constructible<std::map<int, std::string>>::value) {  // not with MSVC
    CheckMappedValuesMove<HashMap<std::string, std::map<int, std::string>>>();
    CheckMappedValuesMove<SmallHashMap<std::string, std::map<int, std::string>, 4>>();
  }
}

namespace {
// std::is_copy_constructible is true for the inner maps, but their copy does not compile.
template <class MapType>
void CheckMapsOfMoveOnlyValues() {
  using K = typename MapType::key_type;
  MapType a;
  for (int i = 0; i < 20; ++i) {
    a[Make<K>(i)].emplace(i, std::make_unique<int>(i));
  }
  auto node = a.extract(Make<K>(3));
  ASSERT_FALSE(node.empty());
  EXPECT_TRUE(a.insert(std::move(node)).inserted);
  MapType b;
  b.merge(a);
  EXPECT_TRUE(a.empty());
  a = std::move(b);
  const MapType c(std::move(a), typename MapType::allocator_type());
  ASSERT_EQ(c.size(), 20U);
  for (int i = 0; i < 20; ++i) {
    EXPECT_EQ(*c.at(Make<K>(i)).at(i), i);
  }
}
}  // namespace

TEST(HashTableTest, MapsOfMoveOnlyValues) {
  CheckMapsOfMoveOnlyValues<HashMap<std::string, HashMap<int, std::unique_ptr<int>>>>();
  CheckMapsOfMoveOnlyValues<SmallHashMap<std::string, HashMap<int, std::unique_ptr<int>>, 4>>();
  CheckMapsOfMoveOnlyValues<HashMap<ComplexTriviallyRelocatableType, HashMap<int, std::unique_ptr<int>>, ConvHash>>();
  CheckMapsOfMoveOnlyValues<
      FlatHashMap<ComplexTriviallyRelocatableType, HashMap<int, std::unique_ptr<int>>, ConvHash>>();
  CheckMapsOfMoveOnlyValues<
      SmallHashMap<ComplexTriviallyRelocatableType, HashMap<int, std::unique_ptr<int>>, 4, ConvHash>>();
}

TEST(HashTableTest, BracedListAssignments) {
  CheckBracedListAssignments<HashMap<int, ThrowingMoveType>>();
  CheckBracedListAssignments<SmallHashMap<int, ThrowingMoveType, 8>>();
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);

  // nothing can throw and the list fits: in place, without allocation
  HashMap<int, int> dense;
  dense.reserve(10);
  FlatHashMap<int, int> flat;
  flat.reserve(10);
  dense[1] = 1;
  flat[1] = 1;
  const auto* const pDense = std::addressof(*dense.begin());
  dense = {{2, 2}, {3, 3}};
  flat = {{2, 2}, {3, 3}};
  EXPECT_EQ(std::addressof(*dense.begin()), pDense);
  EXPECT_EQ(dense.size(), 2U);
  EXPECT_EQ(flat.size(), 2U);
  EXPECT_EQ(dense.at(3), 3);
  EXPECT_EQ(flat.at(3), 3);
  EXPECT_FALSE(dense.contains(1) || flat.contains(1));
}

// The swap of inline elements which are moved one by one does not copy the hash functions: it is noexcept as soon as
// their swap is, even if their copy throws.
TEST(HashTableTest, SwapDoesNotCopyTheFunctions) {
  using MapType = SmallHashMap<NothrowMoveType, NothrowMoveType, 4, ThrowingCopyNothrowSwapHash>;
  static_assert(amc::is_nothrow_swappable<MapType>::value, "");
  for (const int nbOther : {0, 3, 20}) {
    MapType lhs;
    MapType rhs;
    for (int i = 0; i < 3; ++i) {
      lhs.try_emplace(NothrowMoveType(i), i);
    }
    for (int i = 0; i < nbOther; ++i) {
      rhs.try_emplace(NothrowMoveType(100 + i), i);
    }
    ThrowingCopyHash::Throws() = true;
    lhs.swap(rhs);
    EXPECT_EQ(lhs.size(), static_cast<std::size_t>(nbOther));
    EXPECT_EQ(rhs.size(), 3U);
    rhs.swap(lhs);
    ThrowingCopyHash::Throws() = false;
    EXPECT_EQ(lhs.size(), 3U);
    EXPECT_EQ(rhs.size(), static_cast<std::size_t>(nbOther));
    CheckLookups(lhs);
    CheckLookups(rhs);
    EXPECT_EQ(lhs.at(NothrowMoveType(2)), 2);
  }
}

namespace {
/// Element which cannot be copied, whose moves may throw (see ThrowingMoveType::NbMovesBeforeThrow), after leaving -1
/// in their source: a failed move changes the moved element, which cannot be copied instead.
struct MoveOnlyThrowingType {
  MoveOnlyThrowingType(int32_t i = 0) noexcept : _i(i) {}  // NOLINT(google-explicit-constructor)
  MoveOnlyThrowingType(const MoveOnlyThrowingType&) = delete;
  MoveOnlyThrowingType(MoveOnlyThrowingType&& o) : _i(o._i) {
    o._i = -1;
    ThrowingMoveType::Move();
  }
  MoveOnlyThrowingType& operator=(const MoveOnlyThrowingType&) = delete;
  MoveOnlyThrowingType& operator=(MoveOnlyThrowingType&&) = delete;
  ~MoveOnlyThrowingType() = default;

  operator int32_t() const noexcept { return _i; }  // NOLINT(google-explicit-constructor)

  int32_t _i;
};

/// MoveOnlyThrowingType declared trivially relocatable: it can be an element of the flat storage.
struct RelocatableMoveOnlyThrowingType : MoveOnlyThrowingType {
  using trivially_relocatable = std::true_type;
  using MoveOnlyThrowingType::MoveOnlyThrowingType;
};

/// Extracts the element of the key 3 out of a set of the keys 0 to 9, whose move throws: it is erased. The set is on
/// the heap, for the annotations of its inline storage (see AsanAnnotationsOfFailures).
template <class SetType>
void CheckFailedSetExtraction() {
  const auto pSet = std::make_unique<SetType>();
  SetType& s = *pSet;
  for (int i = 0; i < 10; ++i) {
    s.emplace(i);
  }
  ThrowingMoveType::NbMovesBeforeThrow() = 0;
  EXPECT_THROW((void)s.extract(s.find(3)), MoveForbiddenException);
  ThrowingMoveType::NbMovesBeforeThrow() = -1;
  EXPECT_EQ(s.size(), 9U);
  EXPECT_FALSE(s.contains(3));
  CheckSetLookups(s);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(s));
  const auto nh = s.extract(4);
  ASSERT_FALSE(nh.empty());
  EXPECT_EQ(static_cast<int32_t>(nh.value()), 4);
  EXPECT_EQ(s.size(), 8U);
}
}  // namespace

static_assert(!std::is_copy_constructible<MoveOnlyThrowingType>::value &&
                  !std::is_nothrow_move_constructible<MoveOnlyThrowingType>::value &&
                  !is_trivially_relocatable<MoveOnlyThrowingType>::value,
              "");

namespace {
/// Trivially relocatable element which cannot be copied, whose moves may throw.
struct RelocatableThrowingMove : MoveOnlyThrowingType {
  using trivially_relocatable = std::true_type;
  using MoveOnlyThrowingType::MoveOnlyThrowingType;
};

template <class SetType>
void CheckFailedMergeIntoSetWithoutStorage() {
  SetType src;
  for (int i = 0; i < 8; ++i) {
    src.emplace(i);
  }
  SetType dst;
  ThrowingMoveType::NbMovesBeforeThrow() = 4;
  EXPECT_THROW(dst.merge(src), MoveForbiddenException);
  ThrowingMoveType::NbMovesBeforeThrow() = -1;
  EXPECT_EQ(src.size() + dst.size(), 7U);  // only the element whose move threw is lost
  CheckSetLookups(src);
  CheckSetLookups(dst);
}
}  // namespace

TEST(HashTableTest, FailedMergeIntoSetWithoutStorage) {
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  CheckFailedMergeIntoSetWithoutStorage<HashSet<RelocatableThrowingMove, ConvHash>>();
  CheckFailedMergeIntoSetWithoutStorage<FlatHashSet<RelocatableThrowingMove, ConvHash>>();
}

// shrink_to_fit (an extension) of a HashMap whose keys are hashed again (they are not stored) and whose elements can
// neither be copied nor moved without exception, with a hole or without (the elements keep their positions): the new
// index is built first, nothing changed if the hash function throws then. If a move throws, the elements cannot be
// copied instead: the map is emptied.
#ifdef AMC_NONSTD_FEATURES
TEST(HashTableTest, FailedCompactionOfElementsWhichCannotBeCopied) {
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  using MapType = HashMap<int, MoveOnlyThrowingType, ThrowingHash>;
  for (const int erasedKey : {3, 19}) {  // a hole, which shrink_to_fit fills, or the last position (no hole)
    SCOPED_TRACE(erasedKey);
    MapType m;
    m.reserve(40);
    for (int i = 0; i < 20; ++i) {
      m.try_emplace(i, i);
    }
    EXPECT_EQ(m.erase(erasedKey), 1U);
    const auto capacity = m.capacity();
    ThrowingHash::ThrowingKey() = 7;
    EXPECT_THROW(m.shrink_to_fit(), HashException);
    ThrowingHash::ThrowingKey() = -1;
    ASSERT_EQ(m.size(), 19U);
    EXPECT_EQ(m.capacity(), capacity);
    for (int i = 0; i < 20; ++i) {
      if (i != erasedKey) {
        ASSERT_EQ(m.at(i), i);
      }
    }
    CheckLookups(m);
    ThrowingMoveType::NbMovesBeforeThrow() = 5;
    EXPECT_THROW(m.shrink_to_fit(), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_TRUE(m.empty());
    CheckLookups(m);
    m.try_emplace(1, 1);
    m.shrink_to_fit();
    EXPECT_EQ(m.at(1), 1);
    EXPECT_EQ(m.capacity(), 1U);
  }
}
#endif

// The extraction of an element which can neither be copied nor moved without exception never leaves an element whose
// key changed where its former key is indexed: its key is copied if it can be (it then stays the key of the element if
// the move of the mapped value throws), otherwise the element is erased if its move throws.
TEST(HashTableTest, FailedExtractionOfElementsWhichCannotBeCopied) {
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  {
    using MapType = HashMap<std::string, MoveOnlyThrowingType>;
    MapType m;
    for (int i = 0; i < 10; ++i) {
      m.try_emplace(Make<std::string>(i), i);
    }
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW((void)m.extract(Make<std::string>(3)), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_EQ(m.size(), 10U);
    ASSERT_TRUE(m.contains(Make<std::string>(3)));
    EXPECT_EQ(m.at(Make<std::string>(3)), -1);  // left by the failed move
    CheckLookups(m);
    auto nh = m.extract(Make<std::string>(4));
    ASSERT_FALSE(nh.empty());
    EXPECT_EQ(nh.key(), Make<std::string>(4));
    EXPECT_EQ(nh.mapped(), 4);
    EXPECT_EQ(m.size(), 9U);
    // the insertion of the node copies its key too: the node keeps it if the move of its mapped value throws
    MapType other;
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW(other.insert(std::move(nh)), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_TRUE(other.empty());
    ASSERT_FALSE(nh.empty());  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(nh.key(), Make<std::string>(4));
    EXPECT_EQ(nh.mapped(), -1);  // left by the failed move
    EXPECT_TRUE(other.insert(std::move(nh)).inserted);
    EXPECT_EQ(other.at(Make<std::string>(4)), -1);
    CheckLookups(other);
  }
  {
    using MapType = HashMap<MoveOnlyThrowingType, int, ConvHash>;
    MapType m;
    for (int i = 0; i < 10; ++i) {
      m.try_emplace(i, i);
    }
    ThrowingMoveType::NbMovesBeforeThrow() = 0;
    EXPECT_THROW((void)m.extract(m.find(3)), MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_EQ(m.size(), 9U);
    EXPECT_FALSE(m.contains(3));
    CheckLookups(m);
  }
  {
    // inline, then indexed (on the heap, see CheckFailedSetExtraction)
    using MapType = SmallHashMap<MoveOnlyThrowingType, int, 4, ConvHash>;
    const auto pMap = std::make_unique<MapType>();
    MapType& m = *pMap;
    for (int nbElements = 4; nbElements <= 10; nbElements += 6) {
      for (int i = 0; i < nbElements; ++i) {
        m.try_emplace(i, i);
      }
      ThrowingMoveType::NbMovesBeforeThrow() = 0;
      EXPECT_THROW((void)m.extract(m.find(3)), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      EXPECT_EQ(m.size(), static_cast<std::size_t>(nbElements) - 1U);
      EXPECT_FALSE(m.contains(3));
      CheckLookups(m);
    }
  }
  CheckFailedSetExtraction<HashSet<MoveOnlyThrowingType, ConvHash>>();
  CheckFailedSetExtraction<SmallHashSet<MoveOnlyThrowingType, 16, ConvHash>>();
  CheckFailedSetExtraction<FlatHashSet<RelocatableMoveOnlyThrowingType, ConvHash>>();
}

// A merge whose move of an element which can neither be copied nor moved without exception throws: the element keeps
// its key in the source (copied), or is erased from it if its key can only be moved, so that both tables stay
// consistent, and no key is in both.
TEST(HashTableTest, FailedMergeOfElementsWhichCannotBeCopied) {
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  for (int nbMoves = 0; nbMoves < 5; ++nbMoves) {
    {
      // the destinations are empty: they reserve room for all the elements of the source, which move one by one (the
      // SmallHashMap on the heap, see CheckFailedSetExtraction)
      HashMap<std::string, MoveOnlyThrowingType> src;
      HashMap<std::string, MoveOnlyThrowingType> dst;
      const auto pSmall = std::make_unique<SmallHashMap<std::string, MoveOnlyThrowingType, 4>>();
      auto& small = *pSmall;
      for (int i = 0; i < 10; ++i) {
        src.try_emplace(Make<std::string>(i), i);
      }
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(dst.merge(src), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(small.merge(src), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      CheckLookups(src);
      CheckLookups(dst);
      CheckLookups(small);
      for (int i = 0; i < 10; ++i) {
        const auto key = Make<std::string>(i);
        ASSERT_EQ(src.count(key) + dst.count(key) + small.count(key), 1U) << i;
      }
      EXPECT_EQ(dst.size(), static_cast<std::size_t>(nbMoves));
      EXPECT_EQ(small.size(), static_cast<std::size_t>(nbMoves));
      EXPECT_EQ(src.at(Make<std::string>(2 * nbMoves)), -1);  // left by the failed move
    }
    {
      HashSet<MoveOnlyThrowingType, ConvHash> src;
      HashSet<MoveOnlyThrowingType, ConvHash> dst;
      for (int i = 0; i < 10; ++i) {
        src.emplace(i);
      }
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(dst.merge(src), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      CheckSetLookups(src);
      CheckSetLookups(dst);
      EXPECT_EQ(dst.size(), static_cast<std::size_t>(nbMoves));
      EXPECT_EQ(src.size(), 9U - static_cast<std::size_t>(nbMoves));
      for (int i = 0; i < 10; ++i) {
        ASSERT_EQ(src.count(i) + dst.count(i), i == nbMoves ? 0U : 1U) << i;
      }
    }
  }
  {
    // a destination leaving its inline storage hashes the key of the element to move first: if the hash function
    // throws, the element stays in the source, intact (the destination on the heap, see CheckFailedSetExtraction)
    HashSet<MoveOnlyThrowingType, ConvHash> src;
    for (int i = 0; i < 10; ++i) {
      src.emplace(i);
    }
    const auto pDst = std::make_unique<SmallHashSet<MoveOnlyThrowingType, 4, ThrowingHash>>();
    auto& dst = *pDst;
    dst.emplace(100);  // not empty: no room reserved, the first elements go inline
    ThrowingHash::ThrowingKey() = 3;
    EXPECT_THROW(dst.merge(src), HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(dst.size(), 4U);
    EXPECT_EQ(src.size(), 7U);
    EXPECT_TRUE(src.contains(3));
    CheckSetLookups(src);
    CheckSetLookups(dst);
    dst.merge(src);
    EXPECT_EQ(dst.size(), 11U);
    EXPECT_TRUE(src.empty());
    CheckSetLookups(dst);
  }
}

// The moves one by one of elements which can neither be copied nor moved without exception: back into the inline
// storage (rehash(0) of a SmallHashMap), out of it (move construction from an inline SmallHashMap), and between unequal
// allocators which do not propagate (move assignment, move construction with an allocator). A failed move changed an
// element of the source, which could not be copied instead: the source is emptied, the destination of an assignment is
// unchanged. The SmallHashMaps on the heap, see CheckFailedSetExtraction.
TEST(HashTableTest, FailedMovesOfElementsWhichCannotBeCopied) {
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  using SmallMap = SmallHashMap<int, MoveOnlyThrowingType, 4>;
  using Arena = ArenaAllocatorOf<std::pair<const int, MoveOnlyThrowingType>>;
  using ArenaMap = HashMap<int, MoveOnlyThrowingType, std::hash<int>, std::equal_to<int>, Arena>;
  const int64_t nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  const int64_t nbMismatches = ArenaAllocator::NbArenaMismatches();
  for (int nbMoves = 0; nbMoves < 3; ++nbMoves) {
    SCOPED_TRACE(nbMoves);
    {
      const auto pMap = std::make_unique<SmallMap>();
      SmallMap& m = *pMap;
      for (int i = 0; i < 10; ++i) {
        m.try_emplace(i, i);
      }
      for (int i = 3; i < 10; ++i) {
        ASSERT_EQ(m.erase(i), 1U);
      }
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(m.rehash(0), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      EXPECT_TRUE(m.empty());
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
      m.try_emplace(1, 1);
      EXPECT_EQ(m.at(1), 1);
      CheckLookups(m);
    }
    {
      const auto pSrc = std::make_unique<SmallMap>();
      SmallMap& src = *pSrc;
      for (int i = 0; i < 3; ++i) {
        src.try_emplace(i, i);
      }
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(SmallMap moved(std::move(src)), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      EXPECT_TRUE(src.empty());  // NOLINT(bugprone-use-after-move)
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(src));
      src.try_emplace(2, 2);
      EXPECT_EQ(src.at(2), 2);
      CheckLookups(src);
    }
    {
      ArenaMap src(Arena(ArenaAllocator(1)));
      ArenaMap dst(Arena(ArenaAllocator(2)));
      for (int i = 0; i < 10; ++i) {
        src.try_emplace(i, i);
      }
      dst.try_emplace(100, 100);
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(dst = std::move(src), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      EXPECT_TRUE(src.empty());  // NOLINT(bugprone-use-after-move)
      ASSERT_EQ(dst.size(), 1U);
      EXPECT_EQ(dst.at(100), 100);
      for (int i = 0; i < 10; ++i) {
        src.try_emplace(i, i);
      }
      ThrowingMoveType::NbMovesBeforeThrow() = nbMoves;
      EXPECT_THROW(ArenaMap moved(std::move(src), Arena(ArenaAllocator(3))), MoveForbiddenException);
      ThrowingMoveType::NbMovesBeforeThrow() = -1;
      EXPECT_TRUE(src.empty());  // NOLINT(bugprone-use-after-move)
      src.try_emplace(1, 1);
      EXPECT_EQ(src.at(1), 1);
      CheckLookups(src);
      CheckLookups(dst);
    }
  }
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbMismatches);
}

namespace {
/// Map of the keys 0, 10, 20... (the 'nbKept' first ones) out of 300 inserted ones: its holes are more than half of the
/// positions of a dense storage, which its copies leave out.
template <class MapType>
MapType DrainedMap(std::size_t nbKept) {
  MapType m;
  for (int i = 0; i < 300; ++i) {
    m.try_emplace(i, i);
  }
  for (int i = 0; i < 300; ++i) {
    if (i % 10 != 0) {
      m.erase(i);
    }
  }
  for (int i = 290; m.size() > nbKept; i -= 10) {
    m.erase(i);
  }
  return m;
}
}  // namespace

// A copy which leaves out the holes builds its index (hashing the keys) before its elements: the source is unchanged
// and nothing leaks if a hash function or a copy of an element throws. Between unequal allocators, the elements are
// moved only once the memory of the destination is allocated, also without holes to leave out.
TEST(HashTableTest, FailingCopiesWhichLeaveOutTheHoles) {
  {
    const auto drained = DrainedMap<HashMap<int, ThrowingMoveType>>(30);
    const auto drainedSmall = DrainedMap<SmallHashMap<int, ThrowingMoveType, 4>>(3);
    ASSERT_EQ(drained.size(), 30U);
    ASSERT_EQ(drainedSmall.size(), 3U);
    ThrowingMoveType::NbCopiesBeforeThrow() = 10;
    EXPECT_THROW(auto copy(drained), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = 1;
    EXPECT_THROW(auto copy(drainedSmall), CopyException);  // into the inline storage
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(ThrowingMoveType::NbLive(), 33);
    CheckLookups(drained);
    CheckLookups(drainedSmall);
    const auto copySmall(drainedSmall);
    EXPECT_EQ(copySmall.bucket_count(), 0U);
    EXPECT_TRUE(copySmall == drainedSmall);
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
  {
    using MapType = HashMap<int, int, ThrowingHash>;
    const MapType drained = DrainedMap<MapType>(30);
    MapType other;
    other[1] = 1;
    ThrowingHash::ThrowingKey() = 150;
    EXPECT_THROW(MapType copy(drained), HashException);
    EXPECT_THROW(other = drained, HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(other.size(), 1U);
    EXPECT_EQ(other.at(1), 1);
    EXPECT_EQ(drained.size(), 30U);
    CheckLookups(drained);
  }
  if (kMallocFailureInjection) {
    using Arena = ArenaAllocatorOf<std::pair<const std::string, std::string>>;
    using MapType = HashMap<std::string, std::string, std::hash<std::string>, std::equal_to<std::string>, Arena>;
    const auto longString = [](int i) { return std::string(40, 'a') + std::to_string(i); };  // never inline
    for (const bool withHoles : {false, true}) {
      SCOPED_TRACE(withHoles);
      MapType a(Arena(ArenaAllocator(1)));
      for (int i = 0; i < 100; ++i) {
        a.emplace(longString(i), longString(-i));
      }
      for (int i = 0; withHoles && i < 100; ++i) {
        if (i % 4 != 0) {
          a.erase(longString(i));
        }
      }
      MapType b(Arena(ArenaAllocator(2)));
      b.emplace("x", "y");
      // the storage of the elements is allocated, not their index
      CallWithFailingMalloc([&] { EXPECT_THROW(b = std::move(a), std::bad_alloc); }, 1);
      EXPECT_EQ(b.size(), 1U);
      ASSERT_EQ(a.size(), withHoles ? 25U : 100U);  // NOLINT(bugprone-use-after-move)
      for (int i = 0; i < 100; i += withHoles ? 4 : 1) {
        const auto it = a.find(longString(i));
        ASSERT_TRUE(it != a.end()) << "the elements of the source were moved from";
        EXPECT_EQ(it->second, longString(-i));
      }
      CheckLookups(a);
      b = std::move(a);
      EXPECT_EQ(b.size(), withHoles ? 25U : 100U);
      CheckLookups(b);
    }
  }
}

// Moved to another allocator, a table whose holes are left out hashes all its keys before it moves an element: if the
// hash function throws, the source keeps its mapped values.
TEST(HashTableTest, ThrowingHashOfMovesBetweenAllocators) {
  const auto check = [](const auto* type) {
    static_cast<void>(type);  // MSVC refuses [[maybe_unused]] there in C++17
    using MapType = std::remove_cv_t<std::remove_pointer_t<decltype(type)>>;
    using Alloc = typename MapType::allocator_type;
    MapType m(Alloc(ArenaAllocator(1)));
    for (int i = 0; i < 100; ++i) {
      m.try_emplace(i, std::make_unique<int>(i));
    }
    for (int i = 0; i < 99; ++i) {
      if (i % 4 != 0) {
        m.erase(i);
      }
    }
    const auto size = m.size();
    MapType other(Alloc(ArenaAllocator(2)));
    ThrowingHash::ThrowingKey() = 60;
    EXPECT_THROW(MapType moved(std::move(m), Alloc(ArenaAllocator(2))), HashException);
    EXPECT_THROW(other = std::move(m), HashException);
    ThrowingHash::ThrowingKey() = -1;
    ASSERT_EQ(m.size(), size);  // NOLINT(bugprone-use-after-move)
    for (const auto& [key, value] : m) {
      ASSERT_TRUE(value != nullptr) << key;
      EXPECT_EQ(*value, key);
    }
    CheckLookups(m);
    other = std::move(m);
    EXPECT_EQ(other.size(), size);
    EXPECT_EQ(*other.at(60), 60);
    CheckLookups(other);
  };
  using Arena = ArenaAllocatorOf<std::pair<const int, std::unique_ptr<int>>>;
  check(static_cast<const HashMap<int, std::unique_ptr<int>, ThrowingHash, std::equal_to<int>, Arena>*>(nullptr));
  check(
      static_cast<const SmallHashMap<int, std::unique_ptr<int>, 4, ThrowingHash, std::equal_to<int>, Arena>*>(nullptr));
}

// The hash functions (and key equality predicates) whose copies or swaps throw leave the tables valid
TEST(HashTableTest, ThrowingHashFunctionCopies) {
  using MapType = HashMap<int, int, ThrowingCopyHash>;
  MapType m;
  for (int i = 0; i < 50; ++i) {
    m[i] = i;
  }
  MapType other{{1000, 1}};
  ThrowingCopyHash::Throws() = true;
  EXPECT_THROW(MapType copy(m), HashException);
  EXPECT_THROW(MapType moved(std::move(m)), HashException);  // copies the hash function, so that 'm' stays usable
  EXPECT_EQ(m.size(), 50U);                                  // NOLINT(bugprone-use-after-move)
  EXPECT_THROW(other = m, HashException);
  EXPECT_EQ(other.size(), 1U);  // unchanged: the hash function is copied before anything else
  EXPECT_EQ(other.at(1000), 1);
  other[1] = 1;
  EXPECT_THROW(other = std::move(m), HashException);
  EXPECT_EQ(other.size(), 2U);
  EXPECT_EQ(m.size(), 50U);  // NOLINT(bugprone-use-after-move)
  m.swap(m);                 // no-op
  EXPECT_EQ(m.size(), 50U);
  other[2] = 2;
  EXPECT_THROW(other.swap(m), HashException);
  ThrowingCopyHash::Throws() = false;
  EXPECT_TRUE(m.empty());
  EXPECT_TRUE(other.empty());
  m[3] = 3;
  other[4] = 4;
  EXPECT_EQ(m.at(3), 3);
  EXPECT_EQ(other.at(4), 4);
  other = m;
  EXPECT_TRUE(other == m);
}

}  // namespace amc
