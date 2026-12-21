#include <set>
#include <stdexcept>
#include <tuple>

#include "hashtablestestcommon.hpp"

namespace amc {

TypeStats TypeStats::_stats;

template <typename T>
class HashMapTest : public ::testing::Test {};

// Each type exercises a distinct combination of what the tables dispatch on: storage (dense or flat), inline storage
// and size type, cached hashes, relocation of the elements (trivially relocatable, moved, or copied when their move may
// throw), allocator (with or without realloc), and mixing of the hash (std::hash of integers and ConvHash are the
// identity).
typedef ::testing::Types<
    HashMap<uint32_t, uint32_t>, FlatHashMap<uint32_t, uint32_t>, HashMap<std::string, std::string>,
    HashMap<int64_t, Foo, std::hash<int64_t>, std::equal_to<int64_t>, std::allocator<std::pair<const int64_t, Foo>>>,
    HashMap<ComplexTriviallyRelocatableType, ComplexTriviallyRelocatableType, ConvHash>,
    SmallHashMap<uint32_t, ThrowingMoveType, 4>,
    SmallHashMap<std::string, int, 8, std::hash<std::string>, std::equal_to<std::string>,
                 amc::allocator<std::pair<const std::string, int>>, uint16_t>,
    SmallHashMap<ComplexNonTriviallyRelocatableType, int, 2, ConvHash>>
    HashMapTypes;
TYPED_TEST_SUITE(HashMapTest, HashMapTypes, );

TYPED_TEST(HashMapTest, DefaultConstructor) {
  const TypeParam m;
  EXPECT_TRUE(m.empty());
  EXPECT_EQ(m.size(), 0U);
  EXPECT_TRUE(m.begin() == m.end());
  EXPECT_EQ(m.bucket_count(), 0U);
  EXPECT_EQ(m.load_factor(), 0.0F);
  EXPECT_EQ(m.max_load_factor(), 0.75F);
  EXPECT_TRUE(m.find(Make<typename TypeParam::key_type>(3)) == m.end());
  EXPECT_FALSE(m.contains(Make<typename TypeParam::key_type>(3)));
  EXPECT_GT(m.max_size(), 1000U);
}

// Same member types as std::unordered_map
TYPED_TEST(HashMapTest, MemberTypes) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  static_assert(std::is_same<typename MapType::value_type, std::pair<const K, V>>::value, "");
  static_assert(std::is_same<typename MapType::reference, std::pair<const K, V>&>::value, "");
  static_assert(std::is_same<typename MapType::const_reference, const std::pair<const K, V>&>::value, "");
  static_assert(std::is_same<decltype(*std::declval<MapType&>().begin()), std::pair<const K, V>&>::value, "");
  static_assert(std::is_same<decltype(*std::declval<const MapType&>().begin()), const std::pair<const K, V>&>::value,
                "");
  static_assert(std::is_same<decltype(std::declval<MapType&>().begin()->first), const K>::value, "");
  static_assert(std::is_convertible<typename MapType::iterator, typename MapType::const_iterator>::value, "");
  static_assert(!std::is_convertible<typename MapType::const_iterator, typename MapType::iterator>::value, "");
  using Traits = std::iterator_traits<typename MapType::iterator>;
  static_assert(std::is_same<typename Traits::iterator_category, std::forward_iterator_tag>::value, "");
  static_assert(std::is_same<typename Traits::value_type, std::pair<const K, V>>::value, "");
  static_assert(std::is_same<typename MapType::node_type::key_type, K>::value, "");
  static_assert(std::is_same<typename MapType::node_type::mapped_type, V>::value, "");
  static_assert(std::is_nothrow_default_constructible<typename MapType::node_type>::value, "");
}

// Random operations, checked against std::map at each step
TYPED_TEST(HashMapTest, RandomOperations) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  std::map<int, int> ref;
  std::mt19937 rng(42);
  for (int i = 0; i < 6000; ++i) {
    const int k = static_cast<int>(rng() % 400);
    const int v = static_cast<int>(rng() % 10000);
    switch (rng() % 9) {
      case 0: {
        m[Make<K>(k)] = Make<V>(v);
        ref[k] = v;
        break;
      }
      case 1: {
        std::pair<typename MapType::iterator, bool> ret;
#ifdef AMC_NONSTD_FEATURES
        // half of them with the hash computed by the caller, of a copied or a moved key
        if (v % 2 != 0) {
          const K key = Make<K>(k);
          ret = v % 4 == 1 ? m.try_emplace_hashed(m.hash_function()(key), key, Make<V>(v))
                           : m.try_emplace_hashed(m.hash_function()(key), Make<K>(k), Make<V>(v));
        } else {
          ret = m.try_emplace(Make<K>(k), Make<V>(v));
        }
#else
        ret = m.try_emplace(Make<K>(k), Make<V>(v));
#endif
        const auto refRet = ref.try_emplace(k, v);
        ASSERT_EQ(ret.second, refRet.second);
        ASSERT_EQ(ToInt(ret.first->second), refRet.first->second);
        break;
      }
      case 2: {
        const auto ret = m.insert_or_assign(Make<K>(k), Make<V>(v));
        const auto refRet = ref.insert_or_assign(k, v);
        ASSERT_EQ(ret.second, refRet.second);
        ASSERT_EQ(ToInt(ret.first->second), v);
        break;
      }
      case 3: {
        const auto ret = m.emplace(Make<K>(k), Make<V>(v));
        const auto refRet = ref.emplace(k, v);
        ASSERT_EQ(ret.second, refRet.second);
        ASSERT_EQ(ToInt(ret.first->first), k);
        break;
      }
      case 4: {
        const auto ret = m.insert(typename MapType::value_type(Make<K>(k), Make<V>(v)));
        ASSERT_EQ(ret.second, ref.insert({k, v}).second);
        break;
      }
      case 5: {
        ASSERT_EQ(m.erase(Make<K>(k)), ref.erase(k));
        break;
      }
      case 6: {
        const auto it = m.find(Make<K>(k));
        if (it == m.end()) {
          ASSERT_EQ(ref.count(k), 0U);
        } else {
          ASSERT_EQ(ToInt(it->second), ref.at(k));
          const auto expectedNext = std::next(it);
          const auto next = m.erase(it);
          ASSERT_TRUE(next == expectedNext);  // the erasure does not invalidate the other iterators
          ref.erase(k);
        }
        break;
      }
      case 7: {
        ASSERT_EQ(m.count(Make<K>(k)), ref.count(k));
        ASSERT_EQ(m.contains(Make<K>(k)), ref.count(k) == 1);
        break;
      }
      default: {
        const auto range = m.equal_range(Make<K>(k));
        const auto constRange = static_cast<const MapType&>(m).equal_range(Make<K>(k));
        ASSERT_EQ(std::distance(range.first, range.second), static_cast<std::ptrdiff_t>(ref.count(k)));
        ASSERT_TRUE(constRange.first == range.first && constRange.second == range.second);
        break;
      }
    }
    ASSERT_EQ(m.size(), ref.size());
  }
  EXPECT_EQ(ToRef(m), ref);
  CheckLookups(m);
  EXPECT_LE(m.load_factor(), m.max_load_factor());
}

// The dense storage iterates over its elements in the order of the current behavior described in docs/containers.md
// (see DenseOrderModel), after any sequence of operations
TYPED_TEST(HashMapTest, IterationOrderOfTheDenseStorage) {
  if constexpr (kFlatStorage<TypeParam>) {
    GTEST_SKIP() << "the iteration order of the flat storage is unspecified";
  } else {
    CheckDenseIterationOrder<TypeParam>(42);
  }
}

// A table emptied by erasures forgets its holes, like with clear(): it iterates over its next elements in the order of
// their insertion, also inline (SmallHashMap), and keeps its memory
TYPED_TEST(HashMapTest, EmptiedTableForgetsItsHoles) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  if constexpr (kFlatStorage<MapType>) {
    GTEST_SKIP() << "the iteration order of the flat storage is unspecified";
  } else {
    const auto insert = [](MapType& m, int first, int n) {
      std::vector<int> keys;
      for (int k = first; k < first + n; ++k) {
        m.try_emplace(Make<K>(k), Make<V>(k));
        keys.push_back(k);
      }
      return keys;
    };
    // inline elements (SmallHashMap) and an index
    for (const int n : {2, std::max(2, static_cast<int>(MapType::kInlineCapacity)), 50}) {
      for (int way = 0; way < 5; ++way) {
        SCOPED_TRACE(::testing::Message() << n << " elements, emptied in the way " << way);
        MapType m;
        insert(m, 0, n);
        m.erase(Make<K>(n / 2));  // a hole, filled again
        m.try_emplace(Make<K>(1000), Make<V>(1000));
        const auto nbBuckets = m.bucket_count();
        std::vector<typename MapType::node_type> nodes;
        switch (way) {
          case 0:
            EXPECT_EQ(erase_if(m, [](const typename MapType::value_type&) { return true; }),
                      static_cast<typename MapType::size_type>(n));
            break;
          case 1:
            m.erase(m.begin(), m.end());
            break;
          case 2:
            while (!m.empty()) {
              m.erase(m.begin());
            }
            break;
          case 3:
            while (!m.empty()) {
              nodes.push_back(m.extract(m.begin()));
            }
            break;
          default:
            // by key, in the order of the positions: the table would fill these holes from the last one
            for (int k = 0; k < n; ++k) {
              m.erase(Make<K>(k == n / 2 ? 1000 : k));
            }
            break;
        }
        ASSERT_TRUE(m.empty());
        EXPECT_TRUE(m.begin() == m.end());
        EXPECT_EQ(m.bucket_count(), nbBuckets);
        EXPECT_EQ(KeysInOrder(m), std::vector<int>{});
        const std::vector<int> keys = insert(m, 100, n + 1);
        EXPECT_EQ(KeysInOrder(m), keys);
        CheckLookups(m);
      }
    }
  }
}

TYPED_TEST(HashMapTest, InitializerListAndEquality) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  const MapType m{{Make<K>(1), Make<V>(10)}, {Make<K>(2), Make<V>(20)}, {Make<K>(1), Make<V>(11)}};
  EXPECT_EQ(m.size(), 2U);
  EXPECT_EQ(ToInt(m.at(Make<K>(1))), 10);  // the first one is kept
  EXPECT_EQ(ToInt(m.at(Make<K>(2))), 20);
  EXPECT_THROW((void)m.at(Make<K>(3)), std::out_of_range);

  // equal whatever the order of the elements
  const MapType other{{Make<K>(2), Make<V>(20)}, {Make<K>(1), Make<V>(10)}};
  EXPECT_TRUE(m == other);
  EXPECT_FALSE(m != other);
  EXPECT_FALSE(m == (MapType{{Make<K>(2), Make<V>(20)}, {Make<K>(1), Make<V>(12)}}));
  EXPECT_FALSE(m == (MapType{{Make<K>(2), Make<V>(20)}}));
  EXPECT_TRUE(m != (MapType{{Make<K>(2), Make<V>(20)}, {Make<K>(3), Make<V>(10)}}));

  MapType assigned;
  assigned = {{Make<K>(5), Make<V>(50)}};
  EXPECT_EQ(ToRef(assigned), (std::map<int, int>{{5, 50}}));
  assigned.insert({{Make<K>(6), Make<V>(60)}, {Make<K>(5), Make<V>(51)}});
  EXPECT_EQ(ToRef(assigned), (std::map<int, int>{{5, 50}, {6, 60}}));
}

// operator== looks the keys up ahead in a large index of another salt (see HashTable::flatEqualsAhead): the same
// results, whether the difference is among the first elements, the last ones (looked up after the loop), or in the
// middle, and whether it is a missing key or another value.
TYPED_TEST(HashMapTest, EqualityWithALargeIndex) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  constexpr std::size_t kLargeIndexSize = 300000;  // 65 536 groups at the default maximum load factor
  if (MapType().max_size() < kLargeIndexSize) {
    GTEST_SKIP() << "size type too small for a large index";
  }
  for (const int nbElements : {0, 1, 5, 16, 17, 31, 32, 33, 40, 100}) {
    for (const bool withHoles : {false, true}) {
      if (withHoles && nbElements < 2) {
        continue;
      }
      MapType large;
      large.reserve(SizeOf<MapType>(kLargeIndexSize));
      MapType smallIndex;
      for (int i = 0; i < nbElements; ++i) {
        large.try_emplace(Make<K>(i), Make<V>(i));
        smallIndex.try_emplace(Make<K>(nbElements - 1 - i), Make<V>(nbElements - 1 - i));
      }
      if (withHoles) {
        for (int i = 0; i + 1 < nbElements; i += 3) {
          large.erase(Make<K>(i));
          smallIndex.erase(Make<K>(i));
        }
      }
      MapType largeToo(large);
      EXPECT_TRUE(large == smallIndex) << nbElements << ' ' << withHoles;
      EXPECT_TRUE(smallIndex == large) << nbElements << ' ' << withHoles;
      EXPECT_TRUE(large == largeToo) << nbElements << ' ' << withHoles;
      // each element in turn has another value, then another key
      for (int changed = 0; changed < nbElements; ++changed) {
        if (withHoles && changed + 1 < nbElements && changed % 3 == 0) {
          continue;
        }
        MapType other(smallIndex);
        other.erase(Make<K>(changed));
        other.try_emplace(Make<K>(changed), Make<V>(changed + 1000));
        ASSERT_FALSE(large == other) << nbElements << ' ' << withHoles << ' ' << changed;
        ASSERT_FALSE(other == large) << nbElements << ' ' << withHoles << ' ' << changed;
        other.erase(Make<K>(changed));
        other.try_emplace(Make<K>(changed + 1000), Make<V>(changed));
        ASSERT_FALSE(large == other) << nbElements << ' ' << withHoles << ' ' << changed;
        ASSERT_FALSE(other == large) << nbElements << ' ' << withHoles << ' ' << changed;
      }
    }
  }
}

// The rebuild of a large index (look-ahead loops of HashTable::indexAllElements) keeps the elements, with or without
// holes in the dense storage, and with fewer elements than the look-ahead distance.
TYPED_TEST(HashMapTest, RehashOfALargeIndex) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  constexpr std::size_t kLargeIndexSize = 300000;  // 65 536 groups at the default maximum load factor
  if (MapType().max_size() < kLargeIndexSize) {
    GTEST_SKIP() << "size type too small for a large index";
  }
  for (const int nbElements : {1, 5, 16, 17, 40, 100}) {
    for (const bool withHoles : {false, true}) {
      MapType m;
      m.reserve(SizeOf<MapType>(kLargeIndexSize));
      std::map<int, int> ref;
      for (int i = 0; i < nbElements; ++i) {
        m.try_emplace(Make<K>(i), Make<V>(i));
        ref.emplace(i, i);
      }
      if (withHoles) {
        for (int i = 0; i + 1 < nbElements; i += 3) {
          m.erase(Make<K>(i));
          ref.erase(i);
        }
      }
      m.rehash(2U * m.bucket_count());
      EXPECT_EQ(ToRef(m), ref) << nbElements << ' ' << withHoles;
      for (int i = 0; i < nbElements; ++i) {
        ASSERT_EQ(m.count(Make<K>(i)), ref.count(i)) << nbElements << ' ' << withHoles << ' ' << i;
      }
    }
  }
}

TYPED_TEST(HashMapTest, ConstructFromRange) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  std::vector<std::pair<K, V>> values;
  std::map<int, int> ref;
  for (int i = 0; i < 100; ++i) {
    values.emplace_back(Make<K>(i % 70), Make<V>(i));
    ref.emplace(i % 70, i);
  }
  const MapType m(values.begin(), values.end());
  EXPECT_EQ(ToRef(m), ref);
  CheckLookups(m);

  const MapType withBuckets(values.begin(), values.end(), 1000);
  EXPECT_GE(withBuckets.bucket_count(), 1000U);
  EXPECT_EQ(ToRef(withBuckets), ref);
  const MapType fromEmpty(values.end(), values.end());
  EXPECT_TRUE(fromEmpty.empty());
  EXPECT_EQ(fromEmpty.bucket_count(), 0U);

  // single pass input iterators: iterated once
  std::vector<typename MapType::value_type> list;
  for (int i : {3, 1, 3, 2}) {
    list.emplace_back(Make<K>(i), Make<V>(i));
  }
  std::size_t pos = 0;
  const MapType fromInput(SinglePassIterator<typename MapType::value_type>(list, pos),
                          SinglePassIterator<typename MapType::value_type>());
  EXPECT_EQ(ToRef(fromInput), (std::map<int, int>{{1, 1}, {2, 2}, {3, 3}}));
  EXPECT_EQ(pos, list.size());
  pos = 0;
  MapType inserted;
  inserted.insert(SinglePassIterator<typename MapType::value_type>(list, pos),
                  SinglePassIterator<typename MapType::value_type>());
  EXPECT_TRUE(inserted == fromInput);
}

TYPED_TEST(HashMapTest, CopyMoveAndSwap) {
  using MapType = TypeParam;
  MapType m;
  for (int i = 0; i < 50; ++i) {
    m[Make<typename MapType::key_type>(i)] = Make<typename MapType::mapped_type>(i * 2);
  }
  const auto ref = ToRef(m);

  MapType copy(m);
  EXPECT_TRUE(copy == m);
  EXPECT_TRUE(std::equal(copy.begin(), copy.end(), m.begin()));  // same order
  EXPECT_EQ(copy.bucket_count(), m.bucket_count());
  CheckLookups(copy);

  MapType moved(std::move(copy));
  EXPECT_TRUE(copy.empty());  // NOLINT(bugprone-use-after-move)
  EXPECT_EQ(copy.bucket_count(), 0U);
  EXPECT_EQ(ToRef(moved), ref);
  copy[Make<typename MapType::key_type>(1)];  // a moved from map is usable
  EXPECT_EQ(copy.size(), 1U);

  MapType assigned = MakeMap<MapType>({{1000, 1}});
  assigned = m;
  EXPECT_TRUE(assigned == m);
  CheckLookups(assigned);
  assigned = MakeMap<MapType>({{7, 70}});
  EXPECT_EQ(ToRef(assigned), (std::map<int, int>{{7, 70}}));
  CheckLookups(assigned);
  assigned = std::move(moved);
  EXPECT_EQ(ToRef(assigned), ref);
  EXPECT_TRUE(moved.empty());  // NOLINT(bugprone-use-after-move)

  // self assignments and self swaps are no-ops
  MapType& self = assigned;
  assigned = self;
  EXPECT_EQ(ToRef(assigned), ref);
  assigned = std::move(self);
  EXPECT_EQ(ToRef(assigned), ref);
  assigned.swap(self);
  EXPECT_EQ(ToRef(assigned), ref);
  CheckLookups(assigned);

  MapType small = MakeMap<MapType>({{1, 2}});
  assigned.swap(small);
  EXPECT_EQ(ToRef(small), ref);
  EXPECT_EQ(ToRef(assigned), (std::map<int, int>{{1, 2}}));
  swap(small, assigned);
  EXPECT_EQ(ToRef(assigned), ref);
  CheckLookups(assigned);
  CheckLookups(small);
  MapType empty;
  swap(empty, small);
  EXPECT_TRUE(small.empty());
  EXPECT_EQ(ToRef(empty), (std::map<int, int>{{1, 2}}));
}

// An erasure does not move the other elements: their iterators and references stay valid. The erased places are
// reused by the next insertions, without growth.
TYPED_TEST(HashMapTest, ErasureKeepsTheOtherElementsInPlace) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  // the insertions into the holes keep the references: not with the invalidation checks, which move the storage
  const hash_details::TestAccess::ChecksMoves noMoves(hash_details::TestAccess::Moves::kNever);
  MapType m;
  for (int i = 0; i < 100; ++i) {
    m.try_emplace(Make<K>(i), Make<V>(i));
  }
  std::vector<std::pair<typename MapType::iterator, const typename MapType::value_type*>> kept;
  for (auto it = m.begin(); it != m.end(); ++it) {
    if (ToInt(it->first) % 3 != 0) {
      kept.emplace_back(it, std::addressof(*it));
    }
  }
  for (int i = 0; i < 100; i += 3) {
    ASSERT_EQ(m.erase(Make<K>(i)), 1U);
  }
  const auto checkKept = [&] {
    for (const auto& itAndAddress : kept) {
      ASSERT_EQ(std::addressof(*itAndAddress.first), itAndAddress.second);
      ASSERT_TRUE(m.find(itAndAddress.first->first) == itAndAddress.first);
      ASSERT_EQ(ToInt(itAndAddress.first->second), ToInt(itAndAddress.first->first));
    }
  };
  checkKept();
  const auto nbBuckets = m.bucket_count();
  for (int i = 0; i < 100; i += 3) {
    m.try_emplace(Make<K>(i), Make<V>(i));
  }
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  checkKept();
  CheckLookups(m);

  // erasure loop visiting all the elements
  std::set<int> visited;
  for (auto it = m.begin(); it != m.end();) {
    visited.insert(ToInt(it->first));
    it = ToInt(it->first) % 3 == 0 ? m.erase(it) : std::next(it);
  }
  EXPECT_EQ(visited.size(), 100U);
  EXPECT_EQ(m.size(), 66U);
  for (const auto& kv : m) {
    EXPECT_NE(ToInt(kv.first) % 3, 0);
  }
  checkKept();
  CheckLookups(m);
}

TYPED_TEST(HashMapTest, EraseRange) {
  using MapType = TypeParam;
  for (int size : {0, 1, 5, 12, 40}) {
    for (int first = 0; first <= size; first += 3) {
      for (int last = first; last <= size; last += 4) {
        MapType m;
        for (int i = 0; i < size; ++i) {
          m.try_emplace(Make<typename MapType::key_type>(i), Make<typename MapType::mapped_type>(i));
        }
        std::map<int, int> ref = ToRef(m);
        const auto firstIt = std::next(m.cbegin(), first);
        const auto lastIt = std::next(m.cbegin(), last);
        for (auto it = firstIt; it != lastIt; ++it) {
          ref.erase(ToInt(it->first));
        }
        const auto it = m.erase(firstIt, lastIt);
        EXPECT_TRUE(it == lastIt);
        EXPECT_EQ(std::distance(m.begin(), it), first);
        EXPECT_EQ(ToRef(m), ref) << size << ' ' << first << ' ' << last;
        CheckLookups(m);
      }
    }
  }
}

TYPED_TEST(HashMapTest, EraseIf) {
  using MapType = TypeParam;
  MapType m;
  for (int i = 0; i < 100; ++i) {
    m[Make<typename MapType::key_type>(i)] = Make<typename MapType::mapped_type>(i);
  }
  // the elements are given like the iterators give them: the mapped values can be modified
  EXPECT_EQ(erase_if(m,
                     [](typename MapType::value_type& kv) {
                       kv.second = Make<typename MapType::mapped_type>(ToInt(kv.second) + 1);
                       return ToInt(kv.first) % 4 != 0;
                     }),
            75U);
  EXPECT_EQ(m.size(), 25U);
  for (const auto& kv : m) {
    EXPECT_EQ(ToInt(kv.first) % 4, 0);
    EXPECT_EQ(ToInt(kv.second), ToInt(kv.first) + 1);
  }
  CheckLookups(m);
  EXPECT_EQ(erase_if(m, [](const typename MapType::value_type&) { return true; }), 25U);
  EXPECT_TRUE(m.empty());
  EXPECT_TRUE(m.begin() == m.end());
}

// Like the loop of the standard ('it = c.erase(it)' over the iterators), erase_if calls the predicate once per element
// in the order of the iterators, and if it throws, the elements found before are erased, the other ones kept (the flat
// storage walks its groups instead of using its iterators)
TYPED_TEST(HashMapTest, EraseIfFollowsTheIterationOrder) {
  using MapType = TypeParam;
  using V = typename MapType::value_type;
  MapType m;
  for (int i = 0; i < 100; ++i) {
    m[Make<typename MapType::key_type>(i)] = Make<typename MapType::mapped_type>(i);
  }
  std::vector<int> order;
  for (const auto& kv : m) {
    order.push_back(ToInt(kv.first));
  }

  MapType copy(m);
  std::vector<int> visited;
  EXPECT_EQ(erase_if(copy,
                     [&visited](const V& kv) {
                       visited.push_back(ToInt(kv.first));
                       return ToInt(kv.first) % 3 == 0;
                     }),
            34U);
  EXPECT_EQ(visited, order);

  for (std::size_t nbCalls : {1U, 2U, 13U, 50U, 99U, 100U}) {
    MapType t(m);
    std::size_t calls = 0;
    EXPECT_THROW(erase_if(t,
                          [&calls, nbCalls](const V& kv) {
                            if (++calls == nbCalls) {
                              throw std::runtime_error("predicate");
                            }
                            return ToInt(kv.first) % 2 == 0;
                          }),
                 std::runtime_error);
    std::map<int, int> expected;
    for (std::size_t pos = 0; pos < order.size(); ++pos) {
      if (pos + 1U >= nbCalls || order[pos] % 2 != 0) {
        expected.emplace(order[pos], order[pos]);
      }
    }
    EXPECT_EQ(ToRef(t), expected) << nbCalls;
    CheckLookups(t);
  }
}

TYPED_TEST(HashMapTest, EraseIfPredicateSeesTheTableAsTheLoopOfErase) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::value_type;
  MapType m;
  for (int i = 0; i < 100; ++i) {
    m[Make<K>(i)] = Make<typename MapType::mapped_type>(i);
  }
  // what a predicate reading the table sees at each call: its size, its first element, the previous key
  using Seen = std::tuple<std::size_t, int, std::size_t>;
  const auto erased = [](int k) { return k % 3 != 1; };  // a prefix of the dense storage, then 2 keys of 3
  MapType byLoop(m);
  std::vector<Seen> loopSeen;
  int previous = 1000;
  for (auto it = byLoop.begin(); it != byLoop.end();) {
    loopSeen.emplace_back(byLoop.size(), ToInt(byLoop.begin()->first), byLoop.count(Make<K>(previous)));
    previous = ToInt(it->first);
    if (erased(previous)) {
      it = byLoop.erase(it);
    } else {
      ++it;
    }
  }
  MapType byEraseIf(m);
  std::vector<Seen> eraseIfSeen;
  previous = 1000;
  EXPECT_EQ(erase_if(byEraseIf,
                     [&](const V& kv) {
                       eraseIfSeen.emplace_back(byEraseIf.size(), ToInt(byEraseIf.begin()->first),
                                                byEraseIf.count(Make<K>(previous)));
                       previous = ToInt(kv.first);
                       return erased(previous);
                     }),
            67U);
  EXPECT_EQ(eraseIfSeen, loopSeen);

  // same iteration order, also after insertions reusing the freed places
  const auto keysOf = [](const MapType& t) {
    std::vector<int> keys;
    for (const auto& kv : t) {
      keys.push_back(ToInt(kv.first));
    }
    return keys;
  };
  EXPECT_EQ(keysOf(byEraseIf), keysOf(byLoop));
  for (int i = 200; i < 230; ++i) {
    byLoop[Make<K>(i)];
    byEraseIf[Make<K>(i)];
  }
  EXPECT_EQ(keysOf(byEraseIf), keysOf(byLoop));
  CheckLookups(byEraseIf);

  // an erase_if erasing nothing keeps the holes, also the one which the last erasure left before the end
  MapType withHoles(m);
  MapType reference(m);
  for (MapType* pMap : {&withHoles, &reference}) {
    for (int i : {50, 98, 99}) {
      pMap->erase(Make<K>(i));
    }
  }
  EXPECT_EQ(erase_if(withHoles, [](const V&) { return false; }), 0U);
  for (int i = 300; i < 303; ++i) {
    withHoles[Make<K>(i)];
    reference[Make<K>(i)];
  }
  EXPECT_EQ(keysOf(withHoles), keysOf(reference));

  // a predicate erasing other elements, also the last ones, as with the loop of erase(it): it is not called on them
  const auto eraseOthers = [](MapType& t, std::set<int>& erasedByPredicate, int k) {
    EXPECT_EQ(erasedByPredicate.count(k), 0U) << k;
    const auto eraseKey = [&](int i) {
      if (t.erase(Make<K>(i)) != 0) {
        erasedByPredicate.insert(i);
      }
    };
    if (k == 96) {
      for (int i : {97, 98, 99}) {
        eraseKey(i);
      }
    } else if (k % 10 == 0) {
      eraseKey(k + 1);
    }
    return k % 3 == 0;
  };
  MapType loop(m);
  std::set<int> erasedInLoop;
  for (auto it = loop.begin(); it != loop.end();) {
    if (eraseOthers(loop, erasedInLoop, ToInt(it->first))) {
      it = loop.erase(it);
    } else {
      ++it;
    }
  }
  MapType withErasures(m);
  std::set<int> erasedInEraseIf;
  EXPECT_EQ(
      erase_if(withErasures, [&](const V& kv) { return eraseOthers(withErasures, erasedInEraseIf, ToInt(kv.first)); }),
      m.size() - loop.size());
  EXPECT_EQ(erasedInEraseIf, erasedInLoop);
  EXPECT_EQ(keysOf(withErasures), keysOf(loop));
  for (int i = 300; i < 330; ++i) {
    loop[Make<K>(i)];
    withErasures[Make<K>(i)];
  }
  EXPECT_EQ(keysOf(withErasures), keysOf(loop));
  CheckLookups(withErasures);

  // the first call erases all the other elements, the ones of its group too: no other call
  MapType single(m);
  int nbCalls = 0;
  EXPECT_EQ(erase_if(single,
                     [&](const V& kv) {
                       if (nbCalls++ == 0) {
                         for (int i = 0; i < 100; ++i) {
                           if (i != ToInt(kv.first)) {
                             single.erase(Make<K>(i));
                           }
                         }
                       }
                       return false;
                     }),
            99U);
  EXPECT_EQ(nbCalls, 1);
  EXPECT_EQ(single.size(), 1U);
  CheckLookups(single);
}

TYPED_TEST(HashMapTest, ReserveRehashAndClear) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  MapType m;
  m.reserve(100);
  const auto nbBuckets = m.bucket_count();
  EXPECT_GE(static_cast<float>(nbBuckets) * m.max_load_factor(), 100.0F);
  m[Make<K>(0)];
  const auto* firstElem = std::addressof(*m.find(Make<K>(0)));
  const auto endBefore = m.cend();
  for (int i = 1; i < 100; ++i) {
    m[Make<K>(i)];
  }
  // neither the index nor the storage grew: the elements did not move, and end() was not invalidated
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  EXPECT_EQ(std::addressof(*m.find(Make<K>(0))), firstElem);
  EXPECT_TRUE(m.cend() == endBefore);
  EXPECT_TRUE(m.find(Make<K>(1)) != endBefore);
  EXPECT_TRUE(m.find(Make<K>(99)) != endBefore);

  m.rehash(SizeOf<MapType>(4U * nbBuckets));
  EXPECT_GE(m.bucket_count(), 4U * nbBuckets);
  if (!kFlatStorage<MapType>) {
    EXPECT_EQ(std::addressof(*m.find(Make<K>(0))), firstElem);  // the dense storage does not move
  }
  CheckLookups(m);
  m.rehash(0);
  EXPECT_EQ(m.bucket_count(), nbBuckets);  // the smallest index for the elements
  CheckLookups(m);

  m.clear();
  EXPECT_TRUE(m.empty());
  EXPECT_TRUE(m.begin() == m.end());
  EXPECT_EQ(m.bucket_count(), nbBuckets);  // the index is kept
  EXPECT_TRUE(m.find(Make<K>(3)) == m.end());
  m[Make<K>(3)];
  CheckLookups(m);

  m.clear();
  m.rehash(0);
  EXPECT_EQ(m.bucket_count(), 0U);  // no index any more
  m[Make<K>(4)];
  EXPECT_EQ(m.size(), 1U);
  CheckLookups(m);
}

// Empty tables with an index (bucket count constructor, rehash, reserve): a HashMap or HashSet then has an elements
// array too, and copies, moves, swaps, rehash(0) and shrink_to_fit keep both or neither
TYPED_TEST(HashMapTest, EmptyTablesWithBuckets) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType withBuckets(100);
  EXPECT_GE(withBuckets.bucket_count(), 100U);
  EXPECT_TRUE(withBuckets.empty());
  EXPECT_TRUE(withBuckets.begin() == withBuckets.end());
  EXPECT_TRUE(withBuckets.find(Make<K>(1)) == withBuckets.end());
  EXPECT_EQ(withBuckets.erase(Make<K>(1)), 0U);
  const MapType copy(withBuckets);
  EXPECT_EQ(copy.bucket_count(), withBuckets.bucket_count());  // the same buckets
  EXPECT_TRUE(copy.begin() == copy.end());
  MapType moved(std::move(withBuckets));
  EXPECT_EQ(moved.bucket_count(), copy.bucket_count());
  EXPECT_EQ(withBuckets.bucket_count(), 0U);  // NOLINT(bugprone-use-after-move)

  MapType rehashed;
  rehashed.rehash(50);
  EXPECT_GE(rehashed.bucket_count(), 50U);
  rehashed.rehash(200);
  EXPECT_GE(rehashed.bucket_count(), 200U);
  rehashed.reserve(0);  // nothing to do
  EXPECT_GE(rehashed.bucket_count(), 200U);
  MapType reserved;
  reserved.reserve(0);
  EXPECT_EQ(reserved.bucket_count(), 0U);
  reserved.reserve(1);
  EXPECT_EQ(reserved.bucket_count() == 0U, MapType::kInlineCapacity >= 1U);  // a SmallHashMap stays unindexed
  MapType assigned = MakeMap<MapType>({{1, 1}});
  assigned = copy;
  EXPECT_EQ(assigned.bucket_count(), copy.bucket_count());
  EXPECT_TRUE(assigned.empty());
  MapType moveAssigned = MakeMap<MapType>({{1, 1}});
  moveAssigned = std::move(rehashed);
  EXPECT_GE(moveAssigned.bucket_count(), 200U);
  swap(moved, reserved);
  EXPECT_GE(reserved.bucket_count(), 100U);

  for (MapType* m : {&withBuckets, &moved, &rehashed, &reserved, &assigned, &moveAssigned}) {
    EXPECT_TRUE(m->empty());
    for (int i = 0; i < 50; ++i) {
      m->try_emplace(Make<K>(i), Make<V>(i));
    }
    EXPECT_EQ(m->size(), 50U);
    CheckLookups(*m);
    m->clear();
    m->rehash(0);  // frees the memory
    EXPECT_EQ(m->bucket_count(), 0U);
    EXPECT_TRUE(m->begin() == m->end());
  }
#ifdef AMC_NONSTD_FEATURES
  MapType shrunk(100);
  shrunk.shrink_to_fit();
  EXPECT_EQ(shrunk.bucket_count(), 0U);
  EXPECT_EQ(shrunk.capacity(), MapType::kInlineCapacity);
  shrunk[Make<K>(3)];
  CheckLookups(shrunk);
#endif
}

// Draining a table with erase(begin()) is linear, like with std::unordered_map: begin() does not scan the holes left
// behind (the position of the first element is known). The elements of a hole reused before it are found again.
TYPED_TEST(HashMapTest, DrainWithEraseOfBegin) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  for (int i = 0; i < 2000; ++i) {
    m.try_emplace(Make<K>(i), Make<V>(i));
  }
  // the first elements are erased, then new ones take their holes (the last one freed first)
  for (int i = 0; i < 1000; ++i) {
    m.erase(m.begin());
  }
  EXPECT_EQ(m.size(), 1000U);
  CheckLookups(m);
  for (int i = 2000; i < 2300; ++i) {
    m.try_emplace(Make<K>(i), Make<V>(i));
    ASSERT_EQ(ToInt(m.find(Make<K>(i))->second), i);
    CheckLookups(m);
  }
  EXPECT_EQ(m.size(), 1300U);
  // a drain of the whole table visits each element once
  std::size_t nbErased = 0;
  while (!m.empty()) {
    const auto next = m.erase(m.begin());
    ASSERT_TRUE(next == m.begin());
    ++nbErased;
  }
  EXPECT_EQ(nbErased, 1300U);
  EXPECT_TRUE(m.begin() == m.end());
  m[Make<K>(7)];
  CheckLookups(m);
}

TYPED_TEST(HashMapTest, MaxLoadFactor) {
  using MapType = TypeParam;
  MapType m;
  for (int i = 0; i < 200; ++i) {
    m[Make<typename MapType::key_type>(i)];
  }
  m.max_load_factor(0.25F);
  EXPECT_EQ(m.max_load_factor(), 0.25F);
  EXPECT_LE(m.load_factor(), 0.25F);
  CheckLookups(m);
  m.max_load_factor(2.0F);
  EXPECT_EQ(m.max_load_factor(), 0.875F);
  m.max_load_factor(0.0F);
  EXPECT_EQ(m.max_load_factor(), 0.0625F);
  EXPECT_LE(m.load_factor(), 0.0625F);
  CheckLookups(m);
  EXPECT_LE(m.size(), m.max_size());
  // kept in 1/65536, rounded down: the load stays below the value given
  m.max_load_factor(0.7F);
  EXPECT_EQ(m.max_load_factor(), 45875.0F / 65536.0F);
  EXPECT_LT(m.max_load_factor(), 0.7F);
  for (int i = 200; i < 2000; ++i) {
    m[Make<typename MapType::key_type>(i)];
    ASSERT_LE(m.load_factor(), 0.7F);
  }
  CheckLookups(m);
}

TYPED_TEST(HashMapTest, NodeHandles) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  for (int i = 0; i < 20; ++i) {
    m.try_emplace(Make<K>(i), Make<V>(i));
  }
  auto node = m.extract(Make<K>(4));
  ASSERT_FALSE(node.empty());
  EXPECT_TRUE(static_cast<bool>(node));
  EXPECT_EQ(ToInt(node.key()), 4);
  EXPECT_EQ(ToInt(node.mapped()), 4);
  EXPECT_TRUE(node.get_allocator() == m.get_allocator());
  EXPECT_EQ(m.size(), 19U);
  EXPECT_FALSE(m.contains(Make<K>(4)));
  CheckLookups(m);
  EXPECT_TRUE(m.extract(Make<K>(4)).empty());

  // the key of a node can be changed
  node.key() = Make<K>(100);
  auto ret = m.insert(std::move(node));
  EXPECT_TRUE(ret.inserted);
  EXPECT_TRUE(ret.node.empty());
  EXPECT_TRUE(node.empty());  // NOLINT(bugprone-use-after-move)
  EXPECT_EQ(ToInt(ret.position->first), 100);
  EXPECT_EQ(ToInt(m.at(Make<K>(100))), 4);

  // failed insertion: the node is returned
  auto node2 = m.extract(m.find(Make<K>(5)));
  node2.key() = Make<K>(6);
  ret = m.insert(std::move(node2));
  EXPECT_FALSE(ret.inserted);
  ASSERT_FALSE(ret.node.empty());
  EXPECT_EQ(ToInt(ret.node.mapped()), 5);
  EXPECT_EQ(ToInt(ret.position->first), 6);

  // with a hint: unchanged if it fails
  auto it = m.insert(m.begin(), std::move(ret.node));
  EXPECT_EQ(ToInt(it->first), 6);
  EXPECT_FALSE(ret.node.empty());
  ret.node.key() = Make<K>(5);
  it = m.insert(m.begin(), std::move(ret.node));
  EXPECT_EQ(ToInt(it->second), 5);
  EXPECT_TRUE(ret.node.empty());

  // empty nodes
  ret = m.insert(typename MapType::node_type());
  EXPECT_FALSE(ret.inserted);
  EXPECT_TRUE(ret.position == m.end());
  EXPECT_TRUE(m.insert(m.begin(), typename MapType::node_type()) == m.end());

  // moves and swaps of nodes
  typename MapType::node_type n1 = m.extract(Make<K>(1));
  typename MapType::node_type n2;
  n2 = std::move(n1);       // into an empty node
  EXPECT_TRUE(n1.empty());  // NOLINT(bugprone-use-after-move)
  ASSERT_FALSE(n2.empty());
  EXPECT_EQ(ToInt(n2.key()), 1);
  swap(n1, n2);  // empty with non empty
  EXPECT_TRUE(n2.empty());
  EXPECT_EQ(ToInt(n1.mapped()), 1);
  swap(n1, n2);  // non empty with empty
  EXPECT_TRUE(n1.empty());
  EXPECT_EQ(ToInt(n2.key()), 1);
  n1 = m.extract(Make<K>(2));
  n1.swap(n2);  // both non empty
  EXPECT_EQ(ToInt(n1.key()), 1);
  EXPECT_EQ(ToInt(n2.key()), 2);
  n2 = typename MapType::node_type();  // destroys its element
  EXPECT_TRUE(n2.empty());
  n2 = std::move(n1);
  EXPECT_EQ(ToInt(n2.key()), 1);
  EXPECT_TRUE(m.insert(std::move(n2)).inserted);

  // to another map
  MapType other;
  other.insert(m.extract(m.begin()));
  EXPECT_EQ(other.size(), 1U);
  EXPECT_EQ(m.size(), 18U);
  CheckLookups(m);
  CheckLookups(other);
}

TYPED_TEST(HashMapTest, Merge) {
  using MapType = TypeParam;
  MapType m1 = MakeMap<MapType>({{1, 1}, {2, 2}, {3, 3}});
  MapType m2 = MakeMap<MapType>({{3, 30}, {4, 40}, {5, 50}, {1, 10}});
  m1.merge(m2);
  EXPECT_EQ(ToRef(m1), (std::map<int, int>{{1, 1}, {2, 2}, {3, 3}, {4, 40}, {5, 50}}));
  EXPECT_EQ(ToRef(m2), (std::map<int, int>{{1, 10}, {3, 30}}));  // the elements already present stay
  CheckLookups(m1);
  CheckLookups(m2);
  m1.merge(m1);
  EXPECT_EQ(m1.size(), 5U);
  m1.merge(MakeMap<MapType>({{6, 6}}));
  EXPECT_EQ(m1.size(), 6U);
  CheckLookups(m1);

  // into a growing table
  MapType big;
  for (int i = 0; i < 300; ++i) {
    big.try_emplace(Make<typename MapType::key_type>(i), Make<typename MapType::mapped_type>(i));
  }
  m1.merge(big);
  EXPECT_EQ(m1.size(), 300U);
  EXPECT_EQ(big.size(), 6U);
  CheckLookups(m1);
  CheckLookups(big);
}

// Into a large index (8 192 groups for the range insertions, 65 536 for the merges), the range insertions and the
// merges hash the keys ahead (when the hash function does not throw): they insert the same elements as into a smaller
// index, in the same order (the order of the dense storage), and a merge into an empty table first reserves room for
// all the elements of the source
TYPED_TEST(HashMapTest, RangeInsertionsAndMergesIntoALargeIndex) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  constexpr std::size_t kLargeIndexSize = 300000;  // 65 536 groups at the default maximum load factor
  if (MapType().max_size() < kLargeIndexSize) {
    GTEST_SKIP() << "size type too small for a large index";
  }
  std::vector<std::pair<K, V>> elems;
  for (int i = 0; i < 1000; ++i) {
    elems.emplace_back(Make<K>(i % 700), Make<V>(i));  // the first element of a key is inserted
  }
  for (std::size_t length : {std::size_t{5}, std::size_t{16}, std::size_t{17}, std::size_t{32}, elems.size()}) {
    MapType reference;
    MapType large;
    large.reserve(SizeOf<MapType>(kLargeIndexSize));
    ASSERT_GE(large.bucket_count(), SizeOf<MapType>(65536U * 12U));
    for (MapType* m : {&reference, &large}) {
      m->try_emplace(Make<K>(3), Make<V>(5000));  // already present
      m->insert(elems.begin(), elems.begin() + static_cast<std::ptrdiff_t>(length));
    }
    EXPECT_EQ(ToRef(large), ToRef(reference)) << length;
    if constexpr (!kFlatStorage<MapType>) {
      EXPECT_EQ(KeysInOrder(large), KeysInOrder(reference));
    }
    CheckLookups(large);

    // half of the keys of the source are present
    MapType source1;
    MapType source2;
    if (length == elems.size()) {
      source2.reserve(SizeOf<MapType>(kLargeIndexSize));
    }
    for (int i = 350; i < 1050; ++i) {
      source1.try_emplace(Make<K>(i), Make<V>(i + 2000));
      source2.try_emplace(Make<K>(i), Make<V>(i + 2000));
    }
    reference.merge(source1);
    large.merge(source2);
    EXPECT_EQ(ToRef(large), ToRef(reference));
    EXPECT_EQ(ToRef(source2), ToRef(source1));
    if constexpr (!kFlatStorage<MapType>) {
      EXPECT_EQ(KeysInOrder(large), KeysInOrder(reference));
      EXPECT_EQ(KeysInOrder(source2), KeysInOrder(source1));
    }
    CheckLookups(large);
    CheckLookups(source2);

    // into an empty table: the elements move in the order of the source, without growth
    MapType empty;
    const std::vector<int> sourceOrder = KeysInOrder(large);
    const std::size_t nbElements = large.size();
    MapType reserved;
    reserved.reserve(SizeOf<MapType>(nbElements));
    empty.merge(large);
    EXPECT_TRUE(large.empty());
    EXPECT_EQ(empty.size(), nbElements);
    EXPECT_EQ(empty.bucket_count(), reserved.bucket_count());
    if constexpr (!kFlatStorage<MapType>) {
      EXPECT_EQ(KeysInOrder(empty), sourceOrder);
    }
    CheckLookups(empty);
  }
}

TYPED_TEST(HashMapTest, Iterators) {
  using MapType = TypeParam;
  using V = typename MapType::mapped_type;
  MapType m = MakeMap<MapType>({{1, 1}, {2, 2}, {3, 3}});
  typename MapType::iterator it = m.begin();
  typename MapType::const_iterator cit = it;
  EXPECT_TRUE(cit == it);
  EXPECT_TRUE(it == cit);
  EXPECT_FALSE(it != cit);
  EXPECT_TRUE(m.cbegin() == m.begin());
  EXPECT_TRUE(m.cend() == m.end());
  EXPECT_EQ(std::distance(m.begin(), m.end()), 3);
  EXPECT_EQ(std::distance(m.cbegin(), m.cend()), 3);

  // multi pass: a copy iterates over the same elements
  const auto copy = it;
  std::set<int> keys;
  for (; it != m.end(); ++it) {
    keys.insert(ToInt((*it).first));
  }
  EXPECT_EQ(keys, (std::set<int>{1, 2, 3}));
  EXPECT_TRUE(copy == m.begin());
  it = copy;
  const auto post = it++;
  EXPECT_TRUE(post == copy);
  EXPECT_TRUE(it == std::next(copy));

  // the mapped values can be modified
  copy->second = Make<V>(20);
  EXPECT_EQ(ToInt(m.at(copy->first)), 20);
  EXPECT_TRUE(typename MapType::iterator() == typename MapType::iterator());
  EXPECT_TRUE(typename MapType::const_iterator() == typename MapType::const_iterator());

  // also after the erasure of all the elements
  m.erase(m.begin(), m.end());
  EXPECT_TRUE(m.empty());
  EXPECT_TRUE(m.begin() == m.end());
  EXPECT_TRUE(m.cbegin() == m.cend());
}

// The erasure of other elements does not invalidate an iterator: its increment skips them, like the iterators of
// std::unordered_map (the iterators of the flat storage keep the next occupied slots of their group)
TYPED_TEST(HashMapTest, IncrementSkipsTheElementsErasedSince) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  for (int i = 0; i < 150; ++i) {
    m.try_emplace(Make<K>(i), Make<V>(i));
  }
  std::vector<int> order;  // the copies iterate in the same order
  for (const auto& kv : m) {
    order.push_back(ToInt(kv.first));
  }
  for (std::size_t pos = 0; pos + 3 < order.size(); pos += 5) {
    MapType copy(m);
    auto it = std::next(copy.begin(), static_cast<std::ptrdiff_t>(pos));  // reached by increments
    auto found = copy.find(Make<K>(order[pos]));                          // reached by a lookup
    ASSERT_TRUE(it == found);
    ASSERT_EQ(copy.erase(Make<K>(order[pos + 1])), 1U);
    ASSERT_EQ(copy.erase(Make<K>(order[pos + 2])), 1U);
    const auto next = std::next(it);
    ASSERT_EQ(ToInt(next->first), order[pos + 3]);
    ASSERT_TRUE(std::next(found) == next);
    ASSERT_TRUE(copy.erase(it) == next);  // erase returns the next remaining element too
    std::vector<int> rest;
    for (auto r = next; r != copy.end(); ++r) {
      rest.push_back(ToInt(r->first));
    }
    ASSERT_EQ(rest, std::vector<int>(order.begin() + static_cast<std::ptrdiff_t>(pos) + 3, order.end()));
  }
}

// The iterator given by find() is the one of the iteration: its increment and erase(it) reach the next element, also
// for the elements out of their home group (an index near its maximum load) and next to the holes of the dense storage
TYPED_TEST(HashMapTest, FindGivesTheIteratorOfTheIteration) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  // Whether some elements are out of their home group depends on the salt (none for about 1 salt in 10 with the
  // identity hashes): the table is built again, with another salt, until some are.
  const auto build = [] {
    MapType t;
    t.max_load_factor(0.875F);
    t.reserve(300);
    const std::size_t nbBuckets = t.bucket_count();
    const int nb = static_cast<int>(static_cast<float>(nbBuckets) * t.max_load_factor() * 0.95F);
    for (int i = 0; i < nb; ++i) {
      t.try_emplace(Make<K>(i), Make<V>(i));
    }
    for (int i = 0; i < nb; i += 7) {
      EXPECT_EQ(t.erase(Make<K>(i)), 1U);
    }
    EXPECT_EQ(t.bucket_count(), nbBuckets);
    return t;
  };
  MapType m = build();
  for (int attempt = 1; attempt < 8 && hash_details::TestAccess::MeanGroupsProbed(m) <= 1.0; ++attempt) {
    m = build();
  }
  EXPECT_GT(hash_details::TestAccess::MeanGroupsProbed(m), 1.0);  // some elements are out of their home group

  const MapType& cm = m;
  std::vector<int> order;
  for (auto it = m.begin(); it != m.end(); ++it) {
    SCOPED_TRACE(ToInt(it->first));
    order.push_back(ToInt(it->first));
    const auto found = m.find(it->first);
    ASSERT_TRUE(found == it);
    const auto next = std::next(it);
    ASSERT_TRUE(std::next(found) == next);
    ASSERT_TRUE(std::next(cm.find(it->first)) == next);
  }
  for (std::size_t pos = 0; pos < order.size(); ++pos) {  // in the iteration order: the others stay in place
    SCOPED_TRACE(order[pos]);
    const auto next = m.erase(m.find(Make<K>(order[pos])));
    if (pos + 1U < order.size()) {
      ASSERT_TRUE(next != m.end());
      ASSERT_EQ(ToInt(next->first), order[pos + 1U]);
    } else {
      ASSERT_TRUE(next == m.end());
    }
  }
  EXPECT_TRUE(m.empty());
}

TYPED_TEST(HashMapTest, EmplaceAndInsertOverloads) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  EXPECT_TRUE(
      m.emplace(std::piecewise_construct, std::forward_as_tuple(Make<K>(1)), std::forward_as_tuple(Make<V>(1))).second);
  EXPECT_FALSE(m.emplace(std::make_pair(Make<K>(1), Make<V>(2))).second);
  EXPECT_TRUE(m.insert(std::make_pair(Make<K>(2), Make<V>(2))).second);
  const typename MapType::value_type v(Make<K>(3), Make<V>(3));
  EXPECT_TRUE(m.insert(v).second);
  EXPECT_FALSE(m.insert(v).second);
  EXPECT_EQ(ToInt(m.insert(m.end(), typename MapType::value_type(Make<K>(4), Make<V>(4)))->first), 4);
  EXPECT_EQ(ToInt(m.insert(m.begin(), std::make_pair(Make<K>(5), Make<V>(5)))->first), 5);
  EXPECT_EQ(ToInt(m.emplace_hint(m.begin(), Make<K>(6), Make<V>(6))->first), 6);
  const K k7 = Make<K>(7);
  EXPECT_EQ(ToInt(m.try_emplace(m.begin(), k7, Make<V>(7))->second), 7);
  EXPECT_EQ(ToInt(m.try_emplace(m.begin(), Make<K>(8), Make<V>(8))->second), 8);
  EXPECT_EQ(ToInt(m.insert_or_assign(m.begin(), k7, Make<V>(70))->second), 70);
  EXPECT_EQ(ToInt(m.insert_or_assign(m.begin(), Make<K>(9), Make<V>(9))->second), 9);
  EXPECT_FALSE(m.try_emplace(k7, Make<V>(77)).second);
  EXPECT_EQ(ToInt(m[k7]), 70);
  EXPECT_TRUE(m[Make<K>(10)] == V());  // value initialized
  EXPECT_EQ(m.erase(Make<K>(10)), 1U);
  EXPECT_EQ(ToRef(m), (std::map<int, int>{{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}, {6, 6}, {7, 70}, {8, 8}, {9, 9}}));
  CheckLookups(m);

  // elements built aside (other arguments than a key and a mapped value), in all the states of the table: inline,
  // leaving the inline storage, indexed, growing
  MapType built;
  for (int i = 0; i < 60; ++i) {
    ASSERT_TRUE(
        built.emplace(std::piecewise_construct, std::forward_as_tuple(Make<K>(i)), std::forward_as_tuple(Make<V>(i)))
            .second);
    ASSERT_FALSE(
        built
            .emplace(std::piecewise_construct, std::forward_as_tuple(Make<K>(i / 2)), std::forward_as_tuple(Make<V>(0)))
            .second);
  }
  EXPECT_EQ(built.size(), 60U);
  for (int i = 0; i < 60; ++i) {
    ASSERT_EQ(ToInt(built.at(Make<K>(i))), i);
  }
  CheckLookups(built);
}

// The holes left by the erasures in the dense storage survive its growth, copies, moves and swaps, and the elements of
// a SmallHashMap go back inline once they fit
TYPED_TEST(HashMapTest, HolesAndInlineState) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  for (int i = 0; i < 100; ++i) {
    m.try_emplace(Make<K>(i), Make<V>(i));
  }
  for (int i = 0; i < 100; i += 3) {
    m.erase(Make<K>(i));
  }
  m.reserve(500);
  const MapType copy(m);
  MapType moved(std::move(m));
  EXPECT_TRUE(moved == copy);
  CheckLookups(moved);
  CheckLookups(copy);

  for (int i = 0; i < 100 && moved.size() > MapType::kInlineCapacity; ++i) {
    moved.erase(Make<K>(i));
  }
  moved.rehash(0);
  EXPECT_EQ(moved.bucket_count(), 0U);  // no index: inline elements, or no elements
  EXPECT_EQ(moved.size(), MapType::kInlineCapacity);
  CheckLookups(moved);
  if (!moved.empty()) {
    moved.erase(moved.begin());  // a hole in the inline storage
  }
  MapType movedInline(std::move(moved));
  CheckLookups(movedInline);
  const auto ref = ToRef(movedInline);
  MapType big = copy;
  big.swap(movedInline);  // inline and indexed
  EXPECT_EQ(ToRef(big), ref);
  EXPECT_TRUE(movedInline == copy);
  MapType big2 = copy;
  big2.erase(std::next(big2.begin(), 3));
  big2.swap(movedInline);  // both indexed
  EXPECT_TRUE(big2 == copy);
  EXPECT_EQ(movedInline.size() + 1U, copy.size());
  CheckLookups(movedInline);
  CheckLookups(big2);
  big.try_emplace(Make<K>(1000), Make<V>(1000));  // in the hole of the inline storage
  EXPECT_EQ(ToInt(big.at(Make<K>(1000))), 1000);
  CheckLookups(big);
#ifdef AMC_NONSTD_FEATURES
  big2.shrink_to_fit();
  if (kFlatStorage<MapType>) {
    EXPECT_GE(big2.capacity(), big2.size());  // the smallest index holding the elements
  } else {
    EXPECT_EQ(big2.capacity(), big2.size());
  }
  EXPECT_TRUE(big2 == copy);
  CheckLookups(big2);
  big2.clear();
  big2.shrink_to_fit();
  EXPECT_EQ(big2.bucket_count(), 0U);
  EXPECT_EQ(big2.capacity(), MapType::kInlineCapacity);
#endif
  const MapType empty;
  const MapType emptyCopy(empty);
  EXPECT_TRUE(emptyCopy.empty());
  EXPECT_EQ(emptyCopy.bucket_count(), 0U);

  // a copy leaves out the holes of the dense storage when they are more than half of its positions: same order, and
  // the smallest index, as if built with reserve (or inline, if the elements fit). The flat storage keeps its index.
  const auto keysInOrder = [](const MapType& map) {
    std::vector<int> keys;
    for (const auto& kv : map) {
      keys.push_back(ToInt(kv.first));
    }
    return keys;
  };
  MapType drained;
  for (int i = 0; i < 300; ++i) {
    drained.try_emplace(Make<K>(i), Make<V>(i));
  }
  for (int i = 0; i < 300; ++i) {
    if (i % 10 != 0) {
      drained.erase(Make<K>(i));
    }
  }
  for (const std::size_t nbKept : {std::size_t{30}, std::size_t{2}}) {
    SCOPED_TRACE(nbKept);
    while (drained.size() > nbKept) {
      drained.erase(std::next(drained.begin(), 1));  // the second element, so that the first stays where it is
    }
    const MapType compacted(drained);
    MapType assigned;
    assigned.try_emplace(Make<K>(1), Make<V>(1));
    assigned = drained;
    MapType sized;
    sized.reserve(SizeOf<MapType>(nbKept));
    for (const MapType* copied : {&compacted, static_cast<const MapType*>(&assigned)}) {
      EXPECT_TRUE(*copied == drained);
      EXPECT_EQ(keysInOrder(*copied), keysInOrder(drained));
      EXPECT_EQ(copied->bucket_count(), kFlatStorage<MapType> ? drained.bucket_count() : sized.bucket_count());
      CheckLookups(*copied);
#ifdef AMC_NONSTD_FEATURES
      if (!kFlatStorage<MapType>) {
        EXPECT_EQ(copied->capacity(), std::max(SizeOf<MapType>(nbKept), MapType::kInlineCapacity));
      }
#endif
    }
  }
}

// The compactions of the dense storage (copy of a table with more than half holes, shrink_to_fit, rehash(0) back to the
// inline storage) skip the runs of holes 8 positions at a time: runs of 1 to 40 holes, the first one from position 0,
// keep the elements and their order. Without holes, shrink_to_fit keeps the positions.
TYPED_TEST(HashMapTest, CompactionsSkipRunsOfHoles) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  const auto keysInOrder = [](const MapType& map) {
    std::vector<int> keys;
    for (const auto& kv : map) {
      keys.push_back(ToInt(kv.first));
    }
    return keys;
  };
  std::vector<int> kept;
  const auto build = [&kept] {
    MapType m;
    std::vector<int> erased;
    kept.clear();
    int key = 0;
    for (int run = 1; run <= 40; ++run) {
      for (int i = 0; i < run; ++i) {
        erased.push_back(key);
        m.try_emplace(Make<K>(key), Make<V>(key));
        ++key;
      }
      kept.push_back(key);
      m.try_emplace(Make<K>(key), Make<V>(key));
      ++key;
    }
    for (const int k : erased) {
      m.erase(Make<K>(k));
    }
    return m;
  };
  const auto check = [&](const MapType& map, std::vector<int> expected) {
    std::vector<int> keys = keysInOrder(map);
    if (kFlatStorage<MapType>) {  // no specified order
      std::sort(keys.begin(), keys.end());
      std::sort(expected.begin(), expected.end());
    }
    EXPECT_EQ(keys, expected);
    for (const int k : expected) {
      ASSERT_EQ(ToInt(map.at(Make<K>(k))), k);
    }
    EXPECT_EQ(map.count(Make<K>(0)), 0U);
    CheckLookups(map);
  };

  const MapType holes = build();
  const MapType copy(holes);
  check(copy, kept);
  EXPECT_TRUE(copy == holes);
#ifdef AMC_NONSTD_FEATURES
  MapType shrunk = build();
  shrunk.shrink_to_fit();
  check(shrunk, kept);
  if (!kFlatStorage<MapType>) {
    EXPECT_EQ(shrunk.capacity(), shrunk.size());
  }
  shrunk.try_emplace(Make<K>(0), Make<V>(0));
  EXPECT_EQ(ToInt(shrunk.at(Make<K>(0))), 0);
  CheckLookups(shrunk);
#endif
  if constexpr (MapType::kInlineCapacity != 0) {
    MapType small = build();
    while (small.size() > MapType::kInlineCapacity) {
      small.erase(small.begin());
    }
    small.rehash(0);
    EXPECT_EQ(small.bucket_count(), 0U);
    check(small, std::vector<int>(kept.end() - static_cast<std::ptrdiff_t>(MapType::kInlineCapacity), kept.end()));
  }
#ifdef AMC_NONSTD_FEATURES
  MapType full;
  full.reserve(200);
  std::vector<int> all;
  for (int k = 1; k <= 100; ++k) {
    all.push_back(k);
    full.try_emplace(Make<K>(k), Make<V>(k));
  }
  full.shrink_to_fit();
  if (!kFlatStorage<MapType>) {
    EXPECT_EQ(full.capacity(), full.size());
  }
  check(full, all);
#endif
}

// Lookups never see the erased elements, which leave holes in the dense storage, also in the inline storage of a
// SmallHashMap: without holes, its search compares all its elements, with holes, it skips them. A hole holds the
// position of the next one where an integer key was: the probed keys include these positions, and the largest values
// of the size types (no next hole).
TYPED_TEST(HashMapTest, LookupsSkipTheHoles) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  const int nb = std::max(4, static_cast<int>(MapType::kInlineCapacity));  // inline when it fits
  MapType m;
  std::map<int, int> ref;
  const auto insert = [&](int k) {
    m.try_emplace(Make<K>(k), Make<V>(k + 1));
    ref.emplace(k, k + 1);
  };
  for (int i = 0; i < nb; ++i) {
    insert(1000 + i);
  }
  std::vector<int> probes{-1, std::numeric_limits<std::uint16_t>::max(), std::numeric_limits<std::uint8_t>::max()};
  for (int i = 0; i <= nb + 2; ++i) {
    probes.push_back(i);
    probes.push_back(1000 + i);
  }
  const auto check = [&] {
    for (const int k : probes) {
      SCOPED_TRACE(k);
      const auto it = m.find(Make<K>(k));
      ASSERT_EQ(it != m.end(), ref.count(k) == 1U);
      if (it != m.end()) {
        EXPECT_EQ(ToInt(it->second), k + 1);
      }
      EXPECT_EQ(m.count(Make<K>(k)), ref.count(k));
    }
  };
  check();
  for (const int k : {1000, 1002}) {  // positions 0 then 2: holes, as they are not the last position
    EXPECT_EQ(m.erase(Make<K>(k)), 1U);
    ref.erase(k);
    check();
  }
  for (const int k : {nb + 1, nb + 2}) {  // in the holes, then without holes again
    insert(k);
    check();
  }
  EXPECT_EQ(m.bucket_count() == 0U, nb == static_cast<int>(MapType::kInlineCapacity));
}

// The arguments of the insertions may refer to elements of the map, also when the table grows
TYPED_TEST(HashMapTest, ArgumentsReferringToElements) {
  using MapType = TypeParam;
  using K = typename MapType::key_type;
  MapType m;
  m[Make<K>(0)] = Make<typename MapType::mapped_type>(42);
  std::size_t nbInsertions = 3;
  for (int i = 1; i < 40; ++i) {
    // m.at(0) may move when the table grows
    m.insert_or_assign(Make<K>(i), m.at(Make<K>(0)));
    m.try_emplace(Make<K>(1000 + i), m.at(Make<K>(0)));
    m.emplace(Make<K>(2000 + i), m.at(Make<K>(0)));
    m.emplace(m.begin()->first, m.at(Make<K>(0)));  // already present
    m.insert(*m.begin());
    m[m.begin()->first] = m.at(Make<K>(0));
#ifdef AMC_NONSTD_FEATURES
    const K key = Make<K>(3000 + i);
    m.try_emplace_hashed(m.hash_function()(key), key, m.at(Make<K>(0)));
    m.try_emplace_hashed(m.hash_function()(m.begin()->first), m.begin()->first, m.at(Make<K>(0)));  // present
    nbInsertions = 4;
#endif
  }
  EXPECT_EQ(m.size(), nbInsertions * 39U + 1U);
  for (const auto& kv : m) {
    EXPECT_EQ(ToInt(kv.second), 42);
  }
  CheckLookups(m);
}

template <typename T>
class HashSetTest : public ::testing::Test {};

typedef ::testing::Types<
    HashSet<uint32_t>, FlatHashSet<uint32_t>, HashSet<std::string>,
    SmallHashSet<ComplexTriviallyRelocatableType, 4, ConvHash>,
    SmallHashSet<int64_t, 6, std::hash<int64_t>, std::equal_to<int64_t>, std::allocator<int64_t>, uint8_t>,
    HashSet<NonTriviallyRelocatableType, ConvHash>>
    HashSetTypes;
TYPED_TEST_SUITE(HashSetTest, HashSetTypes, );

TYPED_TEST(HashSetTest, MemberTypes) {
  using SetType = TypeParam;
  using T = typename SetType::value_type;
  using Node = typename SetType::node_type;
  static_assert(std::is_same<typename SetType::key_type, T>::value, "");
  static_assert(std::is_same<typename SetType::iterator, typename SetType::const_iterator>::value, "");
  static_assert(std::is_same<decltype(*std::declval<SetType&>().begin()), const T&>::value, "");
  static_assert(std::is_same<typename std::iterator_traits<typename SetType::iterator>::iterator_category,
                             std::forward_iterator_tag>::value,
                "");
  static_assert(std::is_same<Node, set_details::NodeHandle<T, typename SetType::allocator_type>>::value, "");
  // like the standard node handles, the value of a const node can be modified
  static_assert(std::is_same<decltype(std::declval<const Node&>().value()), T&>::value, "");
}

TYPED_TEST(HashSetTest, RandomOperations) {
  using SetType = TypeParam;
  using T = typename SetType::value_type;
  SetType s;
  std::set<int> ref;
  std::mt19937 rng(7);
  const int maxValue = std::min(static_cast<int>(s.max_size()) - 1, 300);
  for (int i = 0; i < 4000; ++i) {
    const int v = static_cast<int>(rng() % static_cast<unsigned>(maxValue));
    switch (rng() % 5) {
      case 0:
        ASSERT_EQ(s.insert(Make<T>(v)).second, ref.insert(v).second);
        break;
      case 1:
        ASSERT_EQ(s.emplace(Make<T>(v)).second, ref.insert(v).second);
        break;
      case 2:
        ASSERT_EQ(s.erase(Make<T>(v)), ref.erase(v));
        break;
      case 3: {
        const auto it = s.find(Make<T>(v));
        ASSERT_EQ(it != s.end(), ref.count(v) == 1);
        if (it != s.end()) {
          const auto expectedNext = std::next(it);
          ASSERT_TRUE(s.erase(it) == expectedNext);
          ref.erase(v);
        }
        break;
      }
      default:
        ASSERT_EQ(s.contains(Make<T>(v)), ref.count(v) == 1);
        ASSERT_EQ(s.count(Make<T>(v)), ref.count(v));
        break;
    }
    ASSERT_EQ(s.size(), ref.size());
  }
  EXPECT_EQ(ToRefSet(s), ref);
  CheckSetLookups(s);
}

TYPED_TEST(HashSetTest, IterationOrderOfTheDenseStorage) {
  if constexpr (kFlatStorage<TypeParam>) {
    GTEST_SKIP() << "the iteration order of the flat storage is unspecified";
  } else {
    CheckDenseIterationOrder<TypeParam>(7);
  }
}

TYPED_TEST(HashSetTest, SpecialMembers) {
  using SetType = TypeParam;
  using T = typename SetType::value_type;
  SetType s{Make<T>(1), Make<T>(2), Make<T>(3), Make<T>(2)};
  EXPECT_EQ(ToRefSet(s), (std::set<int>{1, 2, 3}));
  SetType cpy(s);
  EXPECT_TRUE(cpy == s);
  SetType moved(std::move(cpy));
  EXPECT_TRUE(cpy.empty());  // NOLINT(bugprone-use-after-move)
  EXPECT_TRUE(moved == s);
  cpy = s;
  EXPECT_TRUE(cpy == s);
  cpy = {Make<T>(9)};
  EXPECT_EQ(ToRefSet(cpy), (std::set<int>{9}));
  swap(cpy, s);
  EXPECT_EQ(ToRefSet(s), (std::set<int>{9}));
  EXPECT_EQ(ToRefSet(cpy), (std::set<int>{1, 2, 3}));
  EXPECT_FALSE(cpy == s);
  CheckSetLookups(s);
  CheckSetLookups(cpy);
}

TYPED_TEST(HashSetTest, NodesAndMerge) {
  using SetType = TypeParam;
  using T = typename SetType::value_type;
  SetType s{Make<T>(1), Make<T>(2), Make<T>(3)};
  auto node = s.extract(Make<T>(2));
  ASSERT_FALSE(node.empty());
  EXPECT_EQ(ToInt(node.value()), 2);
  EXPECT_EQ(ToRefSet(s), (std::set<int>{1, 3}));
  auto ret = s.insert(std::move(node));
  EXPECT_TRUE(ret.inserted);
  EXPECT_EQ(ToRefSet(s), (std::set<int>{1, 2, 3}));
  node = s.extract(s.find(Make<T>(3)));
  SetType other{Make<T>(3)};
  ret = other.insert(std::move(node));
  EXPECT_FALSE(ret.inserted);
  EXPECT_FALSE(ret.node.empty());
  EXPECT_TRUE(other.insert(other.end(), std::move(ret.node)) == other.find(Make<T>(3)));
  EXPECT_FALSE(ret.node.empty());  // unchanged

  SetType s2{Make<T>(2), Make<T>(4), Make<T>(5)};
  s.merge(s2);
  EXPECT_EQ(ToRefSet(s), (std::set<int>{1, 2, 4, 5}));
  EXPECT_EQ(ToRefSet(s2), (std::set<int>{2}));
  CheckSetLookups(s);
  CheckSetLookups(s2);
}

// The insertion of a node whose value is already present does not grow the set, even at its growth threshold
TYPED_TEST(HashSetTest, DuplicateNodeDoesNotGrow) {
  using SetType = TypeParam;
  using T = typename SetType::value_type;
  SetType s;
  s.insert(Make<T>(0));
  const auto nbBuckets = s.bucket_count();
  int i = 1;
  while (static_cast<float>(s.size() + 1U) <= static_cast<float>(nbBuckets) * s.max_load_factor()) {
    s.insert(Make<T>(i++));
  }
  ASSERT_EQ(s.bucket_count(), nbBuckets);
  SetType other{Make<T>(0)};
  auto ret = s.insert(other.extract(other.begin()));
  EXPECT_FALSE(ret.inserted);
  EXPECT_FALSE(s.insert(Make<T>(0)).second);
  EXPECT_FALSE(s.emplace(Make<T>(0)).second);
  EXPECT_EQ(s.bucket_count(), nbBuckets);
  s.insert(std::move(ret.node));
  EXPECT_EQ(s.bucket_count(), nbBuckets);
}

TYPED_TEST(HashSetTest, EraseIfAndRange) {
  using SetType = TypeParam;
  using T = typename SetType::value_type;
  SetType s;
  for (int i = 0; i < 60; ++i) {
    s.insert(Make<T>(i));
  }
  // the elements of a set are given const, like by its iterators
  EXPECT_EQ(erase_if(s,
                     [](auto& v) {
                       static_assert(std::is_const<typename std::remove_reference<decltype(v)>::type>::value, "");
                       return ToInt(v) % 2 == 0;
                     }),
            30U);
  EXPECT_EQ(s.size(), 30U);
  CheckSetLookups(s);
  EXPECT_EQ(std::distance(s.begin(), s.erase(std::next(s.begin(), 5), std::next(s.begin(), 25))), 5);
  EXPECT_EQ(s.size(), 10U);
  CheckSetLookups(s);
  for (const auto& v : s) {
    EXPECT_EQ(ToInt(v) % 2, 1);
  }
}

namespace {
/// String literals: arrays, which convert to the pointer keys of the tables below.
constexpr char kWords[][4]{"abc", "def", "ghi", "jkl", "mno"};

/// Inserts the words into 's', a set of pointers, by emplace and by the insertion of a range of arrays.
template <class SetType>
void CheckArrayArgumentsOfPointerKeys(SetType& s) {
  EXPECT_TRUE(s.emplace(kWords[0]).second);
  EXPECT_FALSE(s.emplace(kWords[0]).second);
  s.insert(std::begin(kWords), std::end(kWords));
  EXPECT_EQ(s.size(), 5U);
  for (const auto& word : kWords) {
    const auto it = s.find(word);
    ASSERT_TRUE(it != s.end());
    EXPECT_EQ(*it, static_cast<const char*>(word));
  }
  CheckSetLookups(s);
}
}  // namespace

// An array (a string literal) given to an insertion into a table of pointer keys converts to its key: the element is
// built from it before its key is searched, like for the other arguments which are not keys, rather than searching a
// temporary pointer, which did not live long enough (stack-use-after-scope under AddressSanitizer).
TEST(HashTableTest, ArrayArgumentsOfPointerKeys) {
  HashSet<const char*> set;
  CheckArrayArgumentsOfPointerKeys(set);
  FlatHashSet<const char*> flat;
  CheckArrayArgumentsOfPointerKeys(flat);
  SmallHashSet<const char*, 2> small;  // inline, then indexed
  CheckArrayArgumentsOfPointerKeys(small);
  HashSet<const char*> large;
  large.reserve(100000);  // an index large enough for the keys of a range to be hashed ahead
  CheckArrayArgumentsOfPointerKeys(large);

  HashMap<const char*, int> m;
  EXPECT_TRUE(m.emplace(kWords[0], 0).second);
  EXPECT_FALSE(m.emplace(kWords[0], 10).second);
  EXPECT_TRUE(m.try_emplace(kWords[1], 1).second);
  m[kWords[2]] = 2;
  EXPECT_EQ(m.at(kWords[0]), 0);
  EXPECT_EQ(m.at(kWords[1]), 1);
  EXPECT_EQ(m.at(kWords[2]), 2);
  EXPECT_EQ(m.begin()->first, static_cast<const char*>(kWords[0]));
  SmallHashMap<const char*, int, 2> smallMap;
  for (int i = 0; i < 5; ++i) {
    EXPECT_TRUE(smallMap.emplace(kWords[i], i).second);
    EXPECT_FALSE(smallMap.emplace(kWords[i], i).second);
  }
  for (int i = 0; i < 5; ++i) {
    EXPECT_EQ(smallMap.at(kWords[i]), i);
  }
}

}  // namespace amc
