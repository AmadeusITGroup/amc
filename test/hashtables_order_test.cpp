// Tests of the iteration order of the hash tables, and of their salts.

#include <thread>

#include "hashtablestestcommon.hpp"

// After the amc headers, which define AMC_CXX20: MSVC leaves __cplusplus at 199711L without /Zc:__cplusplus
#ifdef AMC_CXX20
#include <ranges>
#endif

namespace amc {

namespace {
/// Keys of a map of strings in the order of its iteration.
template <class MapType>
std::vector<std::string> StringKeysInOrder(const MapType& m) {
  std::vector<std::string> keys;
  for (const auto& kv : m) {
    keys.push_back(kv.first);
  }
  return keys;
}

/// Whether the keys of 'before' which are still in 'after' come in the same order in both.
bool KeepsTheOrder(const std::vector<std::string>& before, const std::vector<std::string>& after) {
  const auto alsoIn = [](const std::vector<std::string>& keys, const std::vector<std::string>& other) {
    std::vector<std::string> kept;
    std::copy_if(keys.begin(), keys.end(), std::back_inserter(kept),
                 [&](const std::string& k) { return std::find(other.begin(), other.end(), k) != other.end(); });
    return kept;
  };
  return alsoIn(before, after) == alsoIn(after, before);
}

/// The example of docs/containers.md, and the rules of the iteration order it guarantees: the order of insertion until
/// an erasure, and no operation reorders the remaining elements. Returns the orders seen after each operation, which do
/// not depend on the hash function. The unspecified part (the reuse of the holes) is checked by
/// CheckDenseIterationOrder.
template <class MapType>
std::vector<std::vector<std::string>> CheckDocumentedIterationOrder() {
  using Keys = std::vector<std::string>;
  using Element = std::pair<const std::string, int>;
  std::vector<Keys> orders;
  const auto order = [&orders](const MapType& t) {
    orders.push_back(StringKeysInOrder(t));
    return orders.back();
  };
  MapType m;
  // 'op' keeps the order of the elements of 'm' which stay
  const auto keepsTheOrder = [&](const char* name, auto op) {
    const Keys before = StringKeysInOrder(m);
    op();
    EXPECT_TRUE(KeepsTheOrder(before, order(m))) << name;
    CheckLookups(m);
  };

  m["one"] = 1;
  m["two"] = 2;
  m["three"] = 3;
  EXPECT_EQ(order(m), (Keys{"one", "two", "three"}));  // the order of insertion
  m.erase("two");
  EXPECT_EQ(order(m), (Keys{"one", "three"}));  // the order of the other elements is kept
  m["four"] = 4;
  const Keys withFour = order(m);
  EXPECT_TRUE(KeepsTheOrder({"one", "three"}, withFour));  // and four at an unspecified place
  EXPECT_EQ(withFour.size(), 3U);
  m.clear();
  m["five"] = 5;
  m["six"] = 6;
  EXPECT_EQ(order(m), (Keys{"five", "six"}));  // the order of insertion since the table was empty

  // without erasure since the table was empty: the order of insertion, also with keys already present (nothing moves),
  // after the growth of the table, reserve, rehash, max_load_factor, the copies, the moves and the swaps
  m["five"] = 50;
  m.insert_or_assign("six", 60);
  EXPECT_FALSE(m.emplace("five", 0).second);
  Keys expected{"five", "six"};
  for (int i = 0; i < 100; ++i) {
    m["x" + std::to_string(i)] = i;
    expected.push_back("x" + std::to_string(i));
  }
  m.reserve(1000);
  m.rehash(3000);
  m.max_load_factor(0.5F);
  EXPECT_EQ(order(m), expected);
  MapType copy(m);
  MapType other;
  other["a"] = 0;
  other.swap(copy);
  m = std::move(other);
  m["y"] = 0;
  expected.emplace_back("y");
  EXPECT_EQ(order(m), expected);
  EXPECT_EQ(order(copy), (Keys{"a"}));

  // after erasures, no operation changes the order of the elements which stay
  keepsTheOrder("erase of a key", [&] { m.erase("x3"); });
  keepsTheOrder("erase of an iterator", [&] { m.erase(std::next(m.begin(), 10)); });
  keepsTheOrder("erase of a range", [&] { m.erase(std::next(m.begin(), 20), std::next(m.begin(), 30)); });
  keepsTheOrder("erase_if", [&] { erase_if(m, [](const Element& kv) { return kv.second % 3 == 0; }); });
  keepsTheOrder("node handle", [&] {
    auto node = m.extract("x4");
    node.key() = "z";
    EXPECT_TRUE(m.insert(std::move(node)).inserted);
  });
  keepsTheOrder("insertions", [&] {
    m["x3"] = 3;  // inserted again, at an unspecified place
    for (int i = 0; i < 200; ++i) {
      m["w" + std::to_string(i)] = i;  // and the growth of the table
    }
  });
  keepsTheOrder("reserve, rehash and max_load_factor", [&] {
    m.reserve(5000);
    m.rehash(0);
    m.max_load_factor(0.75F);
  });
  keepsTheOrder("copy", [&] { m = MapType(m); });
  keepsTheOrder("copy which leaves out the holes", [&] {
    for (int i = 0; i < 180; ++i) {
      m.erase("w" + std::to_string(i));
    }
    m = MapType(m);
  });
#ifdef AMC_NONSTD_FEATURES
  keepsTheOrder("shrink_to_fit", [&] {
    m.erase("w190");
    m.shrink_to_fit();
  });
#endif
  keepsTheOrder("merge", [&] {
    MapType src{{"v", 0}, {"five", 0}};
    m.merge(src);
    EXPECT_EQ(src.size(), 1U);  // "five" is in both
  });
  // a SmallHashMap whose elements go back inline, and leave it again
  keepsTheOrder("rehash(0) and growth of a small table", [&] {
    while (m.size() > MapType::kInlineCapacity) {
      m.erase(std::next(m.begin(), static_cast<std::ptrdiff_t>(m.size() / 2)));
    }
    m.rehash(0);
    for (int i = 0; i < 10; ++i) {
      m["u" + std::to_string(i)] = i;
    }
  });

  // merge inserts the elements of the source in the order of their iteration
  MapType dest{{"a", 0}, {"b", 0}};
  MapType src{{"c", 0}, {"a", 1}, {"d", 0}};
  dest.merge(src);
  EXPECT_EQ(order(dest), (Keys{"a", "b", "c", "d"}));
  EXPECT_EQ(order(src), (Keys{"a"}));

  // a table which becomes empty, by erasures or clear(), starts again with the order of insertion
  const auto refill = [&](const char* name) {
    EXPECT_TRUE(m.empty()) << name;
    for (const char* key : {"p", "q", "r", "s"}) {
      m[key] = 0;
    }
    EXPECT_EQ(order(m), (Keys{"p", "q", "r", "s"})) << name;
  };
  EXPECT_GE(erase_if(m, [](const Element&) { return true; }), 10U);
  refill("erase_if");
  m.erase(m.begin(), m.end());
  refill("erase of a range");
  while (!m.empty()) {
    m.erase(m.begin());
  }
  refill("erase of begin()");
  for (const char* key : {"r", "p", "s", "q"}) {
    EXPECT_FALSE(m.extract(key).empty());
  }
  refill("extract");
  m.clear();
  refill("clear");

  // the first occurrence of each key, for a range
  const std::vector<Element> range{{"r1", 1}, {"r2", 2}, {"r1", 3}, {"r3", 4}};
  m.clear();
  m.insert(range.begin(), range.end());
  EXPECT_EQ(order(m), (Keys{"r1", "r2", "r3"}));
  EXPECT_EQ(order(MapType(range.begin(), range.end())), (Keys{"r1", "r2", "r3"}));
  EXPECT_EQ(order(MapType{{"l1", 1}, {"l2", 2}, {"l1", 3}}), (Keys{"l1", "l2"}));

  // the current behavior described in docs/containers.md, where the order is not specified: "four" took the hole of
  // "two", and an element erased then inserted again is back at its place
  EXPECT_EQ(withFour, (Keys{"one", "four", "three"}));
  m.erase("r2");
  m["r2"] = 0;
  EXPECT_EQ(order(m), (Keys{"r1", "r2", "r3"}));
  return orders;
}
}  // namespace

// The rules of the iteration order of the dense storage which docs/containers.md guarantees, and its determinism: the
// same operations give the same orders whatever the hash function (with a constant one, the overflow counters saturate)
TEST(HashTableTest, DocumentedIterationOrder) {
  const auto orders = CheckDocumentedIterationOrder<HashMap<std::string, int>>();
  EXPECT_EQ((CheckDocumentedIterationOrder<HashMap<std::string, int, ConstantStringHash>>()), orders);
  const auto smallOrders = CheckDocumentedIterationOrder<SmallHashMap<std::string, int, 4>>();
  EXPECT_EQ((CheckDocumentedIterationOrder<SmallHashMap<std::string, int, 4, ConstantStringHash>>()), smallOrders);
}

// The order does not depend on the hash function: with a constant one, the overflow counters saturate, and the index
// is rebuilt at the same size, without moving the elements
TEST(HashTableTest, IterationOrderWithConstantHash) {
  CheckDenseIterationOrder<HashMap<std::uint64_t, int, ConstantHash>>(1);
  CheckDenseIterationOrder<SmallHashSet<std::uint64_t, 5, ConstantHash>>(2);
}

// The iterations of the flat storage end at its sentinel group, after the last one: the elements are all iterated
// whatever the high byte of their hash (their fingerprint, 8 for 0 and 9 for 1, the byte of the sentinel group), and
// with any number of groups
TEST(HashTableTest, FlatIterationOverAllFingerprints) {
  for (std::uint64_t nbPerByte : {1U, 3U, 40U}) {
    FlatHashMap<std::uint64_t, int, IdentityHash> m;
    FlatHashSet<std::uint64_t, IdentityHash> s;
    std::set<std::uint64_t> expected;
    for (std::uint64_t high = 0; high < 256U; ++high) {
      for (std::uint64_t i = 0; i < nbPerByte; ++i) {
        const std::uint64_t key = (high << 56U) | (i * 977U + high);
        m.emplace(key, static_cast<int>(high));
        s.insert(key);
        expected.insert(key);
      }
    }
    std::set<std::uint64_t> iterated;
    for (const auto& kv : m) {
      EXPECT_TRUE(iterated.insert(kv.first).second);
    }
    EXPECT_EQ(iterated, expected) << nbPerByte;
    EXPECT_EQ(std::set<std::uint64_t>(s.begin(), s.end()), expected);
    CheckLookups(m);
    for (std::uint64_t key : expected) {
      ASSERT_TRUE(m.find(key) != m.end());
      ASSERT_TRUE(s.find(key) != s.end());
    }
    // the lanes after the last element: the increment from the last element reaches end()
    auto last = m.begin();
    for (auto it = m.begin(); it != m.end(); ++it) {
      last = it;
    }
    EXPECT_TRUE(++last == m.end());
    EXPECT_TRUE(m.find(std::uint64_t{1} << 56U | 123456U) == m.end());
  }
}

// The moves between unequal allocators which do not propagate move the elements one by one, like a copy: at the same
// positions, holes included, unless the holes are more than half of the positions
TEST(HashTableTest, IterationOrderOfMovesBetweenUnequalAllocators) {
  using Arena = ArenaAllocatorOf<std::pair<const int, int>>;
  using MapType = HashMap<int, int, std::hash<int>, std::equal_to<int>, Arena>;
  const int64_t nbLive = ArenaAllocator::NbLiveAllocations();
  for (const bool moveAssigned : {false, true}) {
    SCOPED_TRACE(moveAssigned);
    for (const int nbErased : {2, 8}) {
      MapType m(Arena(ArenaAllocator(1)));
      for (int i = 0; i < 10; ++i) {
        m[i] = i;
      }
      for (int i = 0; i < nbErased; ++i) {
        m.erase(i);
      }
      MapType moved(Arena(ArenaAllocator(2)));
      if (moveAssigned) {
        moved[1000] = 0;
        moved = std::move(m);
      } else {
        MapType constructed(std::move(m), Arena(ArenaAllocator(2)));
        moved.swap(constructed);
      }
      EXPECT_TRUE(m.empty());  // NOLINT(bugprone-use-after-move)
      moved[100] = 100;
      // 2 holes out of 10 positions are kept: 100 takes the one of 1, the last one left. 8 holes are left out.
      const std::vector<int> expected =
          nbErased == 2 ? std::vector<int>{100, 2, 3, 4, 5, 6, 7, 8, 9} : std::vector<int>{8, 9, 100};
      EXPECT_EQ(KeysInOrder(moved), expected);
    }
  }
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLive);
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), 0);
}

namespace {
/// Real avalanching hash (64-bit SplitMix finalizer), for testing Flat -> Flat and Flat -> Dense with is_avalanching.
struct SplitMixAvalanchingHash {
  using is_avalanching = void;
  std::uint64_t operator()(std::uint64_t k) const noexcept {
    k = (k ^ (k >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    k = (k ^ (k >> 27U)) * 0x94D049BB133111EBULL;
    return k ^ (k >> 31U);
  }
};

struct SplitMixAvalanchingHash32 {
  using is_avalanching = void;
  std::uint32_t operator()(std::uint64_t k) const noexcept {
    return static_cast<std::uint32_t>(SplitMixAvalanchingHash()(k) >> 32U);
  }
};

/// The checks of Salts for the tables of type MapType.
template <class MapType>
void CheckSalts() {
  using hash_details::TestAccess;
  using K = typename MapType::key_type;
  constexpr int kInline = static_cast<int>(MapType::kInlineCapacity);
  const auto fill = [](MapType& m, int first, int last) {
    for (int i = first; i < last; ++i) {
      m.emplace(Make<K>(i), Make<typename MapType::mapped_type>(i));
    }
  };
  // each table draws its salt (16 bits, which two tables share with a probability of 1 / 65 536: two such collisions
  // among 11 tables, about 1 in 3 million), at its construction (a copy without index too), or for a SmallHashMap or
  // SmallHashSet when it first leaves its inline storage (0 until then)
  std::vector<std::uint16_t> salts;
  if constexpr (kInline == 0) {
    const MapType empty;
    salts.push_back(TestAccess::SaltOf(empty));
    for (int i = 0; i < 5; ++i) {
      salts.push_back(TestAccess::SaltOf(MapType()));
      salts.push_back(TestAccess::SaltOf(MapType(empty)));
    }
  } else {
    for (int i = 0; i < 11; ++i) {
      MapType m;
      fill(m, 0, kInline);
      EXPECT_EQ(TestAccess::SaltOf(m), 0U);
      EXPECT_EQ(TestAccess::SaltOf(MapType(m)), 0U);
      fill(m, kInline, kInline + 1);
      EXPECT_GT(m.bucket_count(), 0U);
      salts.push_back(TestAccess::SaltOf(m));
      EXPECT_NE(salts.back(), 0U);
#ifdef AMC_NONSTD_FEATURES
      // back inline, then out again: the same salt
      m.erase(Make<K>(0));
      m.shrink_to_fit();
      EXPECT_EQ(m.bucket_count(), 0U);
      fill(m, 0, 1);
      fill(m, kInline + 1, kInline + 2);
      EXPECT_EQ(TestAccess::SaltOf(m), salts.back());
      CheckLookups(m);
#endif
    }
  }
  std::sort(salts.begin(), salts.end());
  EXPECT_GE(std::unique(salts.begin(), salts.end()) - salts.begin(), 10);

  MapType a;
  MapType b;
  MapType c;

  // the salt of a table never changes once drawn
  fill(a, 0, 1000);
  const std::uint16_t salt = TestAccess::SaltOf(a);
  a.rehash(3000);
  a.reserve(5000);
  a.max_load_factor(0.5F);
  a.erase(Make<K>(3));
#ifdef AMC_NONSTD_FEATURES
  a.shrink_to_fit();
#endif
  EXPECT_EQ(TestAccess::SaltOf(a), salt);
  CheckLookups(a);

  // the copies of an index take its salt
  const MapType copy(a);
  EXPECT_EQ(TestAccess::SaltOf(copy), salt);
  CheckLookups(copy);
  b = a;
  EXPECT_EQ(TestAccess::SaltOf(b), salt);
  CheckLookups(b);

  // the moves and the swaps exchange it with the storage, and a table whose storage is taken gets another one
  MapType moved(std::move(b));
  EXPECT_EQ(TestAccess::SaltOf(moved), salt);
  EXPECT_NE(TestAccess::SaltOf(b), salt);
  fill(b, 0, 100);
  CheckLookups(b);
  fill(c, 5000, 5100);
  const std::uint16_t saltC = TestAccess::SaltOf(c);
  swap(moved, c);
  EXPECT_EQ(TestAccess::SaltOf(c), salt);
  EXPECT_EQ(TestAccess::SaltOf(moved), saltC);
  CheckLookups(c);
  CheckLookups(moved);
  MapType assigned;
  assigned = std::move(c);
  EXPECT_EQ(TestAccess::SaltOf(assigned), salt);
  EXPECT_NE(TestAccess::SaltOf(c), salt);
  CheckLookups(assigned);

  // after clear(), the index is kept, with its salt
  a.clear();
  EXPECT_EQ(TestAccess::SaltOf(a), salt);
  fill(a, 0, 10);
  CheckLookups(a);
}
}  // namespace

// Each table has a salt of the hashes of its index, so that two tables have unrelated home groups for the same key
// (see HashTable::_salt): it is drawn at the construction (when it first leaves its inline storage for a SmallHashMap),
// kept while the table has elements, taken by the copies of an index and by a merge into an empty table (whose source
// gets another one), and exchanged with the storage by the moves and swaps.
TEST(HashTableTest, Salts) {
  CheckSalts<FlatHashMap<std::uint64_t, int>>();
  CheckSalts<FlatHashMap<std::uint64_t, int, SplitMixAvalanchingHash>>();  // flat still salts is_avalanching
  CheckSalts<HashMap<std::uint64_t, int>>();
  CheckSalts<HashMap<std::uint64_t, int, FalseAvalanchingHash>>();
  CheckSalts<HashMap<std::string, std::string>>();  // with cached hashes
  CheckSalts<SmallHashMap<std::uint64_t, int, 4>>();
  CheckSalts<FlatHashMap<std::uint64_t, int, std::hash<std::uint64_t>, std::equal_to<std::uint64_t>,
                         std::allocator<std::pair<const std::uint64_t, int>>, std::uint16_t>>();

  // dense tables with an is_avalanching hash draw no salt (always 0), including when leaving inline storage or moving
  auto checkUnsaltedDense = [](auto m) {
    using MapType = decltype(m);
    using hash_details::TestAccess;
    EXPECT_EQ(TestAccess::SaltOf(m), 0U);
    for (std::uint64_t i = 0; i < 100; ++i) {
      m.emplace(i, static_cast<int>(i));
    }
    EXPECT_EQ(TestAccess::SaltOf(m), 0U);
    CheckLookups(m);
    MapType copy(m);
    EXPECT_EQ(TestAccess::SaltOf(copy), 0U);
    CheckLookups(copy);
    MapType moved(std::move(copy));
    EXPECT_EQ(TestAccess::SaltOf(moved), 0U);
    EXPECT_EQ(TestAccess::SaltOf(copy), 0U);
    CheckLookups(moved);
  };
  checkUnsaltedDense(HashMap<std::uint64_t, int, SplitMixAvalanchingHash>());
  checkUnsaltedDense(SmallHashMap<std::uint64_t, int, 4, SplitMixAvalanchingHash>());

  // a copy which leaves out the holes builds its index with the cached hashes of its source: with its salt
  using StringMap = HashMap<std::string, int>;
  StringMap holed;
  for (int i = 0; i < 100; ++i) {
    holed.emplace(Make<std::string>(i), i);
  }
  for (int i = 0; i < 90; ++i) {
    holed.erase(Make<std::string>(i));
  }
  const StringMap compacted(holed);
  EXPECT_LT(compacted.bucket_count(), holed.bucket_count());
  EXPECT_EQ(hash_details::TestAccess::SaltOf(compacted), hash_details::TestAccess::SaltOf(holed));
  CheckLookups(compacted);

  // the first tables of different threads have different salts (each thread has its own sequence), but for collisions
  std::vector<std::uint16_t> threadSalts(5);
  for (std::uint16_t& threadSalt : threadSalts) {
    std::thread([&threadSalt] { threadSalt = hash_details::TestAccess::SaltOf(FlatHashMap<int, int>()); }).join();
  }
  std::sort(threadSalts.begin(), threadSalts.end());
  EXPECT_GE(std::unique(threadSalts.begin(), threadSalts.end()) - threadSalts.begin(), 4);

  // merge into an empty table takes the salt of a non-empty indexed source when the destination has at least as many
  // groups (same stateless hash and predicate), the emptied source getting another one, and keeps its own salt when the
  // source is empty or has more groups
  {
    FlatHashMap<std::uint64_t, int> src;
    for (std::uint64_t i = 0; i < 200; ++i) {
      src.emplace(i, static_cast<int>(i));
    }
    const std::uint16_t srcSalt = hash_details::TestAccess::SaltOf(src);
    FlatHashMap<std::uint64_t, int> dst;
    dst.merge(src);
    EXPECT_TRUE(src.empty());
    EXPECT_EQ(hash_details::TestAccess::SaltOf(dst), srcSalt);
    EXPECT_NE(hash_details::TestAccess::SaltOf(src), srcSalt);
    CheckLookups(dst);

    // merging an empty indexed source does not change the salt of the destination
    FlatHashMap<std::uint64_t, int> emptyDst;
    emptyDst.reserve(200);
    const std::uint16_t emptyDstSalt = hash_details::TestAccess::SaltOf(emptyDst);
    emptyDst.merge(src);
    EXPECT_EQ(hash_details::TestAccess::SaltOf(emptyDst), emptyDstSalt);

    // source with more groups than the reserved destination: destination keeps its own salt to avoid clustering
    FlatHashMap<std::uint64_t, int> sparseSrc;
    sparseSrc.reserve(5000);
    for (std::uint64_t i = 0; i < 10; ++i) {
      sparseSrc.emplace(i, static_cast<int>(i));
    }
    FlatHashMap<std::uint64_t, int> compactDst;
    const std::uint16_t compactDstSalt = hash_details::TestAccess::SaltOf(compactDst);
    compactDst.merge(sparseSrc);
    EXPECT_TRUE(sparseSrc.empty());
    EXPECT_LT(compactDst.bucket_count(), sparseSrc.bucket_count());
    EXPECT_EQ(hash_details::TestAccess::SaltOf(compactDst), compactDstSalt);
    CheckLookups(compactDst);
  }

  // dense merge with cached hashes and matching salt (taken when empty, or unsalted is_avalanching) reuses the cached
  // hashes of the source without calling the hash function again (both normal and large-index paths)
  {
    using CountStrMap = HashMap<std::string, int, CountingHash<std::string>>;
    CountStrMap src;
    for (int i = 0; i < 100; ++i) {
      src.emplace(Make<std::string>(i), i);
    }
    const std::uint16_t srcSalt = hash_details::TestAccess::SaltOf(src);
    CountStrMap dst;
    CountingHash<std::string>::NbCalls() = 0;
    dst.merge(src);
    EXPECT_EQ(CountingHash<std::string>::NbCalls(), 0);
    EXPECT_EQ(hash_details::TestAccess::SaltOf(dst), srcSalt);
    EXPECT_EQ(dst.size(), 100U);
    CheckLookups(dst);

    // large index (kAhead path) with a nothrow counting hash
    using NothrowCountStrMap = HashMap<std::string, int, NothrowCountingHash<std::string>>;
    NothrowCountStrMap bigSrc;
    for (int i = 0; i < 50; ++i) {
      bigSrc.emplace(Make<std::string>(i), i);
    }
    NothrowCountStrMap bigDst;
    bigDst.reserve(300000);  // >= 65 536 groups, >= bigSrc.groupCount()
    const std::uint16_t bigSrcSalt = hash_details::TestAccess::SaltOf(bigSrc);
    NothrowCountingHash<std::string>::NbCalls() = 0;
    bigDst.merge(bigSrc);
    EXPECT_EQ(NothrowCountingHash<std::string>::NbCalls(), 0);
    EXPECT_EQ(hash_details::TestAccess::SaltOf(bigDst), bigSrcSalt);
    EXPECT_NE(hash_details::TestAccess::SaltOf(bigSrc), bigSrcSalt);
    EXPECT_EQ(bigDst.size(), 50U);
    CheckLookups(bigDst);

    // large flat-to-flat merge into an empty table (same salt, sequential path)
    FlatHashMap<std::uint64_t, int> bigFlatSrc;
    bigFlatSrc.reserve(300000);
    for (std::uint64_t i = 0; i < 50; ++i) {
      bigFlatSrc.emplace(i, static_cast<int>(i));
    }
    FlatHashMap<std::uint64_t, int> bigFlatDst;
    bigFlatDst.reserve(300000);
    const std::uint16_t bigFlatSrcSalt = hash_details::TestAccess::SaltOf(bigFlatSrc);
    bigFlatDst.merge(bigFlatSrc);
    EXPECT_TRUE(bigFlatSrc.empty());
    EXPECT_EQ(hash_details::TestAccess::SaltOf(bigFlatDst), bigFlatSrcSalt);
    EXPECT_NE(hash_details::TestAccess::SaltOf(bigFlatSrc), bigFlatSrcSalt);
    EXPECT_EQ(bigFlatDst.size(), 50U);
    CheckLookups(bigFlatDst);
  }

  // the cached hashes of the source are only reused for a destination indexed from the start: a SmallHashMap still
  // inline has the salt 0 (not drawn yet), and draws one when it leaves its inline storage during the merge. A source
  // of salt 0: a table moved from while its salt was the one SaltAfterMove takes to 0.
  {
    HashMap<std::string, int> src;
    hash_details::TestAccess::SetSaltOfEmpty(src, static_cast<std::uint16_t>(0U - hash_details::SaltAfterMove(0)));
    HashMap<std::string, int> taker(std::move(src));
    // NOLINTNEXTLINE(bugprone-use-after-move): a moved from table is empty, with the salt given by SaltAfterMove
    ASSERT_EQ(hash_details::TestAccess::SaltOf(src), 0U);
    for (int i = 0; i < 200; ++i) {
      src.emplace(Make<std::string>(i), i);
    }
    SmallHashMap<std::string, int, 4> dst;
    dst.emplace(Make<std::string>(1000), 1000);
    dst.emplace(Make<std::string>(1001), 1001);
    ASSERT_EQ(hash_details::TestAccess::SaltOf(dst), 0U);
    dst.merge(src);
    EXPECT_TRUE(src.empty());
    EXPECT_NE(hash_details::TestAccess::SaltOf(dst), 0U);
    EXPECT_EQ(dst.size(), 202U);
    int nbMissing = 0;
    for (int i = 0; i < 200; ++i) {
      nbMissing += dst.contains(Make<std::string>(i)) ? 0 : 1;
    }
    EXPECT_EQ(nbMissing, 0);
    CheckLookups(dst);
  }
}

namespace {
/// The checks of InsertionInTheIterationOrderOfALargerTable for the table 'dst', which received the first 'nbInserted'
/// elements of the iteration of 'src'.
template <class MapType, class SourceType>
void CheckIterationOrderInsertion(const MapType& dst, const SourceType& src, std::size_t nbInserted) {
  // the case of the clustering: the elements of the second half of the groups of 'src' went to the groups of the
  // first half
  EXPECT_EQ(2U * std::size_t{dst.bucket_count()}, std::size_t{src.bucket_count()});
  EXPECT_LT(hash_details::TestAccess::MeanGroupsProbed(dst), 1.5);
  std::size_t nbFound = 0;
  auto it = src.begin();
  for (std::size_t i = 0; i < nbInserted; ++i, ++it) {
    nbFound += dst.contains(it->first) ? 1U : 0U;
  }
  EXPECT_EQ(nbFound, nbInserted);
}
}  // namespace

// The elements of a FlatHashMap come in the order of its home groups. Inserted in this order into a table of half its
// groups (built from its iterators, by a loop of insertions, or by a merge into a table which is not empty, which does
// not reserve), the first half fills all the groups to the load of the source, and the second half goes to the same
// groups, overflowing to the next ones (primary clustering of linear probing).
TEST(HashTableTest, InsertionInTheIterationOrderOfALargerTable) {
  using Flat = FlatHashMap<std::uint64_t, std::uint64_t>;
  Flat src;
  for (std::uint64_t i = 0; i < 100000; ++i) {
    src.emplace(i, i);
  }
  // fewer than the growth threshold of an index of half the groups of 'src' (73 728 elements)
  constexpr std::size_t kNbInserted = 70000;
  const auto last = std::next(src.begin(), static_cast<std::ptrdiff_t>(kNbInserted));

  CheckIterationOrderInsertion(Flat(src.begin(), last), src, kNbInserted);
  CheckIterationOrderInsertion(HashMap<std::uint64_t, std::uint64_t>(src.begin(), last), src, kNbInserted);

  Flat inserted;
  for (auto it = src.begin(); it != last; ++it) {
    inserted.insert(*it);
  }
  CheckIterationOrderInsertion(inserted, src, kNbInserted);

  // a copy of 'src' has its order (the same index), also once its other elements are erased
  Flat firstPart(src);
  for (auto it = std::next(firstPart.begin(), static_cast<std::ptrdiff_t>(kNbInserted)); it != firstPart.end();) {
    it = firstPart.erase(it);
  }
  Flat merged;
  merged.emplace(std::uint64_t{1} << 40U, 0);  // not empty: merge does not reserve
  merged.merge(firstPart);
  EXPECT_TRUE(firstPart.empty());
  merged.erase(std::uint64_t{1} << 40U);
  CheckIterationOrderInsertion(merged, src, kNbInserted);

  // same with an is_avalanching hash: FlatHashMap is still salted, so inserting its elements into another FlatHashMap
  // or into an unsalted dense HashMap / SmallHashMap still avoids clustering
  using AvalFlat = FlatHashMap<std::uint64_t, std::uint64_t, SplitMixAvalanchingHash>;
  AvalFlat avalSrc;
  for (std::uint64_t i = 0; i < 100000; ++i) {
    avalSrc.emplace(i, i);
  }
  const auto avalLast = std::next(avalSrc.begin(), static_cast<std::ptrdiff_t>(kNbInserted));
  CheckIterationOrderInsertion(AvalFlat(avalSrc.begin(), avalLast), avalSrc, kNbInserted);
  CheckIterationOrderInsertion(
      HashMap<std::uint64_t, std::uint64_t, SplitMixAvalanchingHash>(avalSrc.begin(), avalLast), avalSrc, kNbInserted);
  CheckIterationOrderInsertion(
      SmallHashMap<std::uint64_t, std::uint64_t, 4, SplitMixAvalanchingHash>(avalSrc.begin(), avalLast), avalSrc,
      kNbInserted);

  // an unsalted dense HashMap with an is_avalanching hash rotates by 24 bits: neither low-bit sharding (h % 16 == 0,
  // or merging partitions grouped by low bits) nor high-bit ordering causes clustering
  using AvalDense = HashMap<std::uint64_t, std::uint64_t, SplitMixAvalanchingHash>;
  SplitMixAvalanchingHash avalHash;
  {
    AvalDense shard;
    for (std::uint64_t i = 0; shard.size() < 20000; ++i) {
      if ((avalHash(i) & 15U) == 0) {
        shard.emplace(i, i);
      }
    }
    EXPECT_LT(hash_details::TestAccess::MeanGroupsProbed(shard), 1.5);
  }
  {
    std::vector<std::uint64_t> keys(50000);
    for (std::size_t i = 0; i < keys.size(); ++i) {
      keys[i] = i;
    }
    std::sort(keys.begin(), keys.end(),
              [&](std::uint64_t a, std::uint64_t b) { return (avalHash(a) & 0xFFFFU) < (avalHash(b) & 0xFFFFU); });
    AvalDense lowGrouped;
    for (std::uint64_t k : keys) {
      lowGrouped.emplace(k, k);
    }
    EXPECT_LT(hash_details::TestAccess::MeanGroupsProbed(lowGrouped), 1.5);
    std::sort(keys.begin(), keys.end(),
              [&](std::uint64_t a, std::uint64_t b) { return (avalHash(a) >> 48U) < (avalHash(b) >> 48U); });
    AvalDense highGrouped;
    for (std::uint64_t k : keys) {
      highGrouped.emplace(k, k);
    }
    EXPECT_LT(hash_details::TestAccess::MeanGroupsProbed(highGrouped), 1.5);
  }
  // same with results of 32 bits, sharded by their low or by their high bits
  SplitMixAvalanchingHash32 avalHash32;
  for (const std::uint32_t mask : {0x3U, 0xFU, 0x3FU, 0xF0000000U}) {
    HashMap<std::uint64_t, std::uint64_t, SplitMixAvalanchingHash32> shard;
    for (std::uint64_t i = 0; shard.size() < 20000; ++i) {
      if ((avalHash32(i) & mask) == 0) {
        shard.emplace(i, i);
      }
    }
    EXPECT_LT(hash_details::TestAccess::MeanGroupsProbed(shard), 1.5) << std::hex << mask;
  }
}

// Two tables share a salt when one is a copy of the other, or took its salt in a merge while empty (see
// HashTable::_salt). Poured into the smaller one, which grows, the elements of the larger FlatHashMap come in the order
// of their home groups and pile up, like without salt (see InsertionInTheIterationOrderOfALargerTable): the source of
// a merge into an empty table gets another salt, a merge first gives its destination as many groups as its source, and
// insert(first, last) reserves room for the elements of a range of iterators of a FlatHashMap. The lookups are counted
// by the calls of the key equality predicate (see CountingEqual): about one per element already present, plus one per
// 256 slots read. The pours of 100 000 elements below call it 1 400 to 1 700 times, and called it 167 000 to 174 000
// times without these.
TEST(HashTableTest, PoursBetweenTablesSharingASalt) {
  using Equal = CountingEqual<std::uint64_t>;
  using Flat = FlatHashMap<std::uint64_t, std::uint64_t, std::hash<std::uint64_t>, Equal>;
  using Dense = HashMap<std::uint64_t, std::uint64_t, std::hash<std::uint64_t>, Equal>;
  using hash_details::TestAccess;
  constexpr std::uint64_t kNbSmall = 1000;
  constexpr std::uint64_t kNbLarge = 100000;
  constexpr int kMaxCompares = static_cast<int>(kNbSmall + kNbLarge / 10);
  const auto fill = [](Flat& m, std::uint64_t first, std::uint64_t last) {
    for (std::uint64_t i = first; i < last; ++i) {
      m.emplace(i, i);
    }
  };
  const auto nbCompares = [](auto&& pour) {
    Equal::NbCalls() = 0;
    pour();
    return Equal::NbCalls();
  };

  // a merge into an empty table (flat or dense) takes the salt of its source, which then gets another one: refilled
  // with more elements, it is merged again
  const auto checkMergedTwice = [&](auto total) {
    Flat batch;
    fill(batch, 0, kNbSmall);
    const std::uint16_t salt = TestAccess::SaltOf(batch);
    total.merge(batch);
    EXPECT_EQ(TestAccess::SaltOf(total), salt);
    EXPECT_NE(TestAccess::SaltOf(batch), salt);
    fill(batch, kNbSmall, kNbSmall + kNbLarge);
    EXPECT_LT(nbCompares([&] { total.merge(batch); }), kMaxCompares);
    EXPECT_TRUE(batch.empty());
    EXPECT_EQ(total.size(), kNbSmall + kNbLarge);
    CheckLookups(total);
  };
  checkMergedTwice(Flat());
  checkMergedTwice(Dense());

  // a copy of a table, which then grows: merged or inserted into the copy
  enum class Pour { kMerge, kInsert, kInsertRange };
  for (const Pour pour : {Pour::kMerge, Pour::kInsert, Pour::kInsertRange}) {
#ifndef AMC_CXX23
    if (pour == Pour::kInsertRange) {
      continue;
    }
#endif
    Flat src;
    fill(src, 0, kNbSmall);
    Flat copy(src);
    fill(src, kNbSmall, kNbSmall + kNbLarge);
    ASSERT_EQ(TestAccess::SaltOf(copy), TestAccess::SaltOf(src));
    ASSERT_LT(copy.bucket_count(), src.bucket_count());
    const int nbPourCompares = nbCompares([&] {
      if (pour == Pour::kMerge) {
        copy.merge(src);  // the elements of the copy stay in 'src'
      } else if (pour == Pour::kInsert) {
        copy.insert(src.begin(), src.end());
      } else {
#ifdef AMC_CXX23
        copy.insert_range(src);
#endif
      }
    });
    EXPECT_LT(nbPourCompares, kMaxCompares);
    EXPECT_EQ(copy.size(), kNbSmall + kNbLarge);
    EXPECT_EQ(src.size(), pour == Pour::kMerge ? kNbSmall : kNbSmall + kNbLarge);
    EXPECT_EQ(TestAccess::Reserved(copy), 0U);  // the reservations of the table are not the ones of the user
    CheckLookups(copy);
  }

  // a source of the same salt without index (emptied, then rehash(0)): nothing to merge
  {
    Flat src;
    fill(src, 0, kNbSmall);
    Flat copy(src);
    src.clear();
    src.rehash(0);
    ASSERT_EQ(src.bucket_count(), 0U);
    const std::size_t nbBuckets = copy.bucket_count();
    copy.merge(src);
    EXPECT_EQ(copy.bucket_count(), nbBuckets);
    EXPECT_EQ(copy.size(), kNbSmall);
  }

  // a destination at the largest index of its size type (8 groups with std::uint8_t), sharing the salt of a source with
  // more groups: the merge does not rebuild its index at the same size (which would move its elements)
  {
    using Narrow = FlatHashMap<std::uint64_t, std::uint64_t, std::hash<std::uint64_t>, Equal,
                               amc::allocator<std::pair<const std::uint64_t, std::uint64_t>>, std::uint8_t>;
    Flat src;
    fill(src, 0, 10);
    Flat copy(src);
    Narrow dst;
    dst.reserve(dst.max_size());
    ASSERT_EQ(dst.bucket_count(), dst.max_bucket_count());
    dst.merge(src);  // takes the salt of 'src', which 'copy' shares
    ASSERT_EQ(TestAccess::SaltOf(dst), TestAccess::SaltOf(copy));
    copy.reserve(1000);
    ASSERT_GT(copy.bucket_count(), dst.bucket_count());
    const std::uint64_t* pMapped = &dst.find(0)->second;
    dst.merge(copy);  // its elements are all in 'dst' already
    EXPECT_EQ(&dst.find(0)->second, pMapped);
    EXPECT_EQ(copy.size(), 10U);
    EXPECT_EQ(dst.size(), 10U);
  }

  // the elements of a range of iterators of a FlatHashMap (whole, or starting or ending in the middle of a group, from
  // an iteration or a lookup) are counted from the headers of their groups
  Flat src;
  fill(src, 0, 5000);
  const std::ptrdiff_t positions[]{0, 1, 7, 11, 12, 13, 100, 2500, 4999, 5000};
  for (const std::ptrdiff_t from : positions) {
    for (const std::ptrdiff_t to : positions) {
      if (from > to) {
        continue;
      }
      const Flat::const_iterator first = std::next(src.cbegin(), from);
      const Flat::const_iterator last = std::next(src.cbegin(), to);
      EXPECT_EQ(hash_details::FlatRangeSize(first, last), static_cast<std::size_t>(to - from));
      if (first != src.cend()) {
        const Flat::iterator found = src.find(first->first);  // its occupied lanes are not known
        EXPECT_EQ(hash_details::FlatRangeSize(found, src.end()), static_cast<std::size_t>(5000 - from));
      }
    }
  }
  const Flat empty;
  EXPECT_EQ(hash_details::FlatRangeSize(empty.begin(), empty.end()), 0U);

  // value-initialized flat iterators form a valid empty range (null forward iterators)
  const Flat::iterator nullIt{};
  const Flat::const_iterator nullConstIt{};
  EXPECT_EQ(hash_details::FlatRangeSize(nullIt, nullIt), 0U);
  EXPECT_EQ(hash_details::FlatRangeSize(nullConstIt, nullConstIt), 0U);
  {
    const Flat builtFlat(nullIt, nullIt);
    EXPECT_TRUE(builtFlat.empty());
    EXPECT_EQ(builtFlat.bucket_count(), 0U);
    const Dense builtDense(nullConstIt, nullConstIt);
    EXPECT_TRUE(builtDense.empty());
    EXPECT_EQ(builtDense.bucket_count(), 0U);
    Flat target;
    target.insert(nullIt, nullIt);
    EXPECT_TRUE(target.empty());
    EXPECT_EQ(target.bucket_count(), 0U);
    Dense denseTarget;
    denseTarget.insert(nullConstIt, nullConstIt);
    EXPECT_TRUE(denseTarget.empty());
    EXPECT_EQ(denseTarget.bucket_count(), 0U);
#ifdef AMC_CXX23
    target.insert_range(std::ranges::subrange(nullIt, nullIt));
    EXPECT_TRUE(target.empty());
    EXPECT_EQ(target.bucket_count(), 0U);
    denseTarget.insert_range(std::ranges::subrange(nullConstIt, nullConstIt));
    EXPECT_TRUE(denseTarget.empty());
    EXPECT_EQ(denseTarget.bucket_count(), 0U);
#ifdef __cpp_lib_ranges_to_container
    const Flat builtFromRange(std::from_range, std::ranges::subrange(nullIt, nullIt));
    EXPECT_TRUE(builtFromRange.empty());
    EXPECT_EQ(builtFromRange.bucket_count(), 0U);
#endif
#endif
  }

  // a range of fewer elements than the table: no reservation
  Flat large(src);
  const std::size_t nbBuckets = large.bucket_count();
  Flat other;
  fill(other, 5000, 5100);
  large.insert(other.begin(), other.end());
  large.insert(nullIt, nullIt);
#ifdef AMC_CXX23
  large.insert_range(std::ranges::subrange(nullConstIt, nullConstIt));
#endif
  EXPECT_EQ(large.size(), 5100U);
  EXPECT_EQ(large.bucket_count(), nbBuckets);
  CheckLookups(large);
}

}  // namespace amc
