// Tests of the operations of the hash tables on their keys and elements: equality, heterogeneous lookups and
// insertions, hash functions, element types, inline lookups, concurrent reads.

#include <stdexcept>
#include <thread>

#include "hashtablestestcommon.hpp"

// After the amc headers, which define AMC_CXX20: MSVC leaves __cplusplus at 199711L without /Zc:__cplusplus
#ifdef AMC_CXX20
#include <ranges>
#endif

namespace amc {

#ifdef __GNUC__
// The class of the tables of the dense storage may be instantiated explicitly: sets, which have no mapped values, and
// maps, of elements trivially relocatable or not, with an inline storage or without
template class HashTable<std::string, void, std::hash<std::string>, std::equal_to<std::string>,
                         HashSet<std::string>::allocator_type, HashSet<std::string>::size_type, 0, false>;
template class HashTable<std::string, void, std::hash<std::string>, std::equal_to<std::string>,
                         SmallHashSet<std::string, 4>::allocator_type, SmallHashSet<std::string, 4>::size_type, 4,
                         false>;
template class HashTable<short, void, std::hash<short>, std::equal_to<short>, HashSet<short>::allocator_type,
                         HashSet<short>::size_type, 0, false>;
template class HashTable<short, int, std::hash<short>, std::equal_to<short>, HashMap<short, int>::allocator_type,
                         HashMap<short, int>::size_type, 0, false>;
template class HashTable<short, int, std::hash<short>, std::equal_to<short>,
                         SmallHashMap<short, int, 4>::allocator_type, SmallHashMap<short, int, 4>::size_type, 4, false>;
#endif

namespace {
struct AvalanchingCountingStringHash {
  using is_avalanching = void;
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }
  std::uint64_t operator()(const std::string& s) const noexcept {
    ++NbCalls();
    return hash_details::MulFold(std::hash<std::string>()(s), hash_details::kMixMultiplier);
  }
};

struct StatefulStringHash {
  std::size_t seed = 0;
  std::size_t operator()(const std::string& s) const noexcept { return std::hash<std::string>()(s) ^ seed; }
};
}  // namespace

// operator== of a dense table reuses cached hashes when the hash function is stateless and both tables are indexed with
// the same salt, with or without holes in the elements, and into a large index (16 384 groups at least, where it looks
// ahead) too; otherwise it hashes, ahead into a large index.
TEST(HashTableTest, DenseEqualityCachedHashReuse) {
  constexpr std::uint32_t kLargeIndexSize = 300000;
  for (const std::uint32_t reserved : {0U, kLargeIndexSize}) {
    // stateless, potentially throwing hash: copy (same salt) still reuses cached hashes without calling Hash
    {
      using MapType = HashMap<std::string, int, CountingHash<std::string>>;
      MapType a;
      a.reserve(reserved);
      MapType b;
      b.reserve(reserved);
      for (int i = 0; i < 40; ++i) {
        a.emplace(Make<std::string>(i), i);
        b.emplace(Make<std::string>(39 - i), 39 - i);
      }
      const MapType copy(a);
      CountingHash<std::string>::NbCalls() = 0;
      EXPECT_TRUE(a == copy) << reserved;
      EXPECT_EQ(CountingHash<std::string>::NbCalls(), 0) << reserved;
      // different salts: cannot reuse cached hashes
      EXPECT_TRUE(a == b) << reserved;
      EXPECT_EQ(CountingHash<std::string>::NbCalls(), 40) << reserved;
      b.at(Make<std::string>(20)) = -1;
      EXPECT_FALSE(a == b) << reserved;
      // same salt: another value, then another key
      MapType other(a);
      other.at(Make<std::string>(39)) = -1;
      EXPECT_FALSE(a == other) << reserved;
      other.erase(Make<std::string>(39));
      other.emplace(Make<std::string>(40), 39);
      EXPECT_FALSE(a == other) << reserved;
    }
    // stateless, noexcept, salted hash: copy reuses cached hashes, separate table hashes (ahead into a large index)
    {
      using MapType = HashMap<std::string, int, NothrowCountingHash<std::string>>;
      MapType a;
      a.reserve(reserved);
      MapType b;
      b.reserve(reserved);
      for (int i = 0; i < 40; ++i) {
        a.emplace(Make<std::string>(i), i);
        b.emplace(Make<std::string>(39 - i), 39 - i);
      }
      const MapType copy(a);
      NothrowCountingHash<std::string>::NbCalls() = 0;
      EXPECT_TRUE(a == copy) << reserved;
      EXPECT_EQ(NothrowCountingHash<std::string>::NbCalls(), 0) << reserved;
      // without holes, but not compared by position: the first two elements exchanged their positions
      MapType exchanged(a);
      exchanged.erase(Make<std::string>(0));
      exchanged.erase(Make<std::string>(1));
      exchanged.emplace(Make<std::string>(0), 0);
      exchanged.emplace(Make<std::string>(1), 1);
      ASSERT_EQ(exchanged.begin()->first, Make<std::string>(1));
      NothrowCountingHash<std::string>::NbCalls() = 0;
      EXPECT_TRUE(a == exchanged) << reserved;
      EXPECT_TRUE(exchanged == a) << reserved;
      EXPECT_EQ(NothrowCountingHash<std::string>::NbCalls(), 0) << reserved;
      EXPECT_TRUE(a == b) << reserved;
      EXPECT_EQ(NothrowCountingHash<std::string>::NbCalls(), 40) << reserved;
      b.at(Make<std::string>(0)) = -1;
      EXPECT_FALSE(a == b) << reserved;
    }
    // stateless is_avalanching hash on dense storage: both tables have salt 0, so even separately built tables reuse
    // cached hashes, also with holes
    {
      using MapType = HashMap<std::string, int, AvalanchingCountingStringHash>;
      MapType a;
      a.reserve(reserved);
      MapType b;
      b.reserve(reserved);
      for (int i = 0; i < 40; ++i) {
        a.emplace(Make<std::string>(i), i);
        b.emplace(Make<std::string>(39 - i), 39 - i);
      }
      AvalanchingCountingStringHash::NbCalls() = 0;
      EXPECT_TRUE(a == b) << reserved;
      EXPECT_EQ(AvalanchingCountingStringHash::NbCalls(), 0) << reserved;
      for (int i = 2; i < 40; i += 5) {
        a.erase(Make<std::string>(i));
        b.erase(Make<std::string>(i));
      }
      AvalanchingCountingStringHash::NbCalls() = 0;
      EXPECT_TRUE(a == b) << reserved;
      EXPECT_TRUE(b == a) << reserved;
      EXPECT_EQ(AvalanchingCountingStringHash::NbCalls(), 0) << reserved;
      b.at(Make<std::string>(39)) = -1;
      EXPECT_FALSE(a == b) << reserved;
      EXPECT_FALSE(b == a) << reserved;
    }
    // stateful hash (not empty): never reuses cached hashes, even when the two tables have the same salt
    {
      using MapType = HashMap<std::string, int, StatefulStringHash>;
      MapType a(0, StatefulStringHash{1});
      a.reserve(reserved);
      MapType b(0, StatefulStringHash{2});
      b.reserve(reserved);
      for (int i = 0; i < 40; ++i) {
        a.emplace(Make<std::string>(i), i);
        b.emplace(Make<std::string>(i), i);
      }
      EXPECT_TRUE(a == b) << reserved;
      for (int i = 2; i < 40; i += 5) {
        a.erase(Make<std::string>(i));
        b.erase(Make<std::string>(i));
      }
      EXPECT_TRUE(a == b) << reserved;
      b.at(Make<std::string>(15)) = -1;
      EXPECT_FALSE(a == b) << reserved;
    }
  }
  // SmallHashMap still inline compared to an indexed large table, whose elements are at other positions: inline slots
  // have no cached hash, so it hashes
  {
    using MapType = SmallHashMap<std::string, int, 4, NothrowCountingHash<std::string>>;
    MapType inlineMap;
    MapType large;
    large.reserve(kLargeIndexSize);
    for (int i = 0; i < 3; ++i) {
      inlineMap.emplace(Make<std::string>(i), i);
      large.emplace(Make<std::string>(2 - i), 2 - i);
    }
    ASSERT_EQ(inlineMap.bucket_count(), 0U);
    NothrowCountingHash<std::string>::NbCalls() = 0;
    EXPECT_TRUE(inlineMap == large);
    EXPECT_EQ(NothrowCountingHash<std::string>::NbCalls(), 3);
    large.at(Make<std::string>(1)) = -1;
    EXPECT_FALSE(inlineMap == large);
  }
}

namespace {
/// A key counting the calls of its operator==, trivially copyable (for the flat tables too). With kWords = 3 (24
/// bytes), the dense tables store its hash.
template <int kWords>
struct CountedEqualityKey {
  explicit CountedEqualityKey(int i = 0) : words{} { words[0] = static_cast<std::uint64_t>(i); }

  static int& NbCompares() {
    static int nbCompares = 0;
    return nbCompares;
  }

  friend bool operator==(const CountedEqualityKey& lhs, const CountedEqualityKey& rhs) {
    ++NbCompares();
    return lhs.words[0] == rhs.words[0];
  }

  std::uint64_t words[kWords];
};

struct CountedEqualityKeyHash {
  template <int kWords>
  std::size_t operator()(const CountedEqualityKey<kWords>& k) const noexcept {
    return std::hash<std::uint64_t>()(k.words[0]);
  }
};

/// A key equality which is not std::equal_to, calling the operator== of the keys.
struct CallsEqualityOperator {
  template <class K>
  bool operator()(const K& lhs, const K& rhs) const {
    return lhs == rhs;
  }
};

/// 'i' (the mapped value) is used by the maps only: older GCC warns that it is unused for sets despite the discarded
/// branch.
template <class Table>
void InsertKey(Table& t, typename Table::key_type k, [[maybe_unused]] int i) {
  if constexpr (std::is_same<typename Table::key_type, typename Table::value_type>::value) {
    t.insert(std::move(k));
  } else {
    t.emplace(std::move(k), i);
  }
}

template <class K>
const K& KeyOfElement(const K& k) {
  return k;
}

template <class K, class V>
const K& KeyOfElement(const std::pair<const K, V>& kv) {
  return kv.first;
}

/// operator== calls the operator== of the keys as many times as the lookups of the keys of its left side in its right
/// side, plus once per element (the comparison of the elements) unless the key equality is std::equal_to. The dense
/// storage first compares the keys by position: once per element of a copy, without lookups, and once more than the
/// lookups when the first keys differ.
template <class Table>
void CheckKeyComparesOfEquality(bool keysComparedOnce) {
  using K = typename Table::key_type;
  const auto comparesOf = [](const auto& f) {
    const int before = K::NbCompares();
    f();
    return K::NbCompares() - before;
  };
  // 300 000 elements reserved: an index of 65 536 groups, whose comparisons look up ahead (denseEqualsAhead,
  // flatEqualsAhead); 3 elements stay inline in a SmallHashMap or SmallHashSet without reserve
  for (const std::size_t reserved : {std::size_t{0}, std::size_t{300000}}) {
    for (const int nbElements : {3, 100}) {
      Table large;
      large.reserve(SizeOf<Table>(reserved));
      Table other;
      for (int i = 0; i < nbElements; ++i) {
        InsertKey(large, K(i), i);
        InsertKey(other, K(nbElements - 1 - i), nbElements - 1 - i);
      }
      const Table copy(large);  // same salt
      const std::pair<const Table*, const Table*> pairs[]{{&large, &other}, {&other, &large}, {&large, &copy}};
      for (const auto& lhsAndRhs : pairs) {
        const Table& lhs = *lhsAndRhs.first;
        const Table& rhs = *lhsAndRhs.second;
        const int lookupCompares = comparesOf([&lhs, &rhs] {
          for (const auto& v : lhs) {
            ASSERT_NE(rhs.find(KeyOfElement(v)), rhs.end());
          }
        });
        bool equal = false;
        const int equalityCompares = comparesOf([&equal, &lhs, &rhs] { equal = lhs == rhs; });
        EXPECT_TRUE(equal);
        int keyCompares = lookupCompares;
        if constexpr (!kFlatStorage<Table>) {
          keyCompares = &rhs == &copy ? nbElements : lookupCompares + 1;
        }
        EXPECT_EQ(equalityCompares, keyCompares + (keysComparedOnce ? 0 : nbElements))
            << reserved << ' ' << nbElements << ' ' << (&lhs == &large) << (&rhs == &large);
      }
    }
  }
}

template <class K, class KeyEqual>
void CheckKeyComparesOfEqualityOfAllTables(bool keysComparedOnce) {
  using H = CountedEqualityKeyHash;
  CheckKeyComparesOfEquality<HashMap<K, int, H, KeyEqual>>(keysComparedOnce);
  CheckKeyComparesOfEquality<HashSet<K, H, KeyEqual>>(keysComparedOnce);
  CheckKeyComparesOfEquality<FlatHashMap<K, int, H, KeyEqual>>(keysComparedOnce);
  CheckKeyComparesOfEquality<FlatHashSet<K, H, KeyEqual>>(keysComparedOnce);
  CheckKeyComparesOfEquality<SmallHashMap<K, int, 4, H, KeyEqual>>(keysComparedOnce);
  CheckKeyComparesOfEquality<SmallHashSet<K, 4, H, KeyEqual>>(keysComparedOnce);
}

template <class K>
void CheckKeyComparesOfEqualityOfAllKeyEquals() {
  CheckKeyComparesOfEqualityOfAllTables<K, std::equal_to<K>>(true);
  CheckKeyComparesOfEqualityOfAllTables<K, std::equal_to<>>(true);
#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
  CheckKeyComparesOfEqualityOfAllTables<K, std::ranges::equal_to>(true);
#endif
  CheckKeyComparesOfEqualityOfAllTables<K, CallsEqualityOperator>(false);
}

char AsciiLower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

struct CaseInsensitiveHash {
  std::size_t operator()(std::string_view s) const noexcept {
    std::string lower(s);
    std::transform(lower.begin(), lower.end(), lower.begin(), AsciiLower);
    return std::hash<std::string>()(lower);
  }
};

struct CaseInsensitiveEqual {
  bool operator()(std::string_view lhs, std::string_view rhs) const noexcept {
    return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                      [](char a, char b) { return AsciiLower(a) == AsciiLower(b); });
  }
};

template <class Table>
void CheckEqualityOfEquivalentKeys() {
  using K = typename Table::key_type;
  // the same keys and values, but one key spelled differently: equivalent for the key equality, not for operator==
  // (the strings outlive the tables, whose keys may be std::string_view)
  constexpr int kNbKeys = 50;
  std::vector<std::string> lhsKeys;
  std::vector<std::string> rhsKeys;
  for (int i = 0; i < kNbKeys; ++i) {
    lhsKeys.push_back(i == 7 ? std::string("Key") : Make<std::string>(i));
    rhsKeys.push_back(i == 7 ? std::string("KEY") : Make<std::string>(i));
  }
  Table lhs;
  Table rhs;
  for (std::size_t i = 0; i < lhsKeys.size(); ++i) {
    InsertKey(lhs, K(lhsKeys[i]), static_cast<int>(i));
    InsertKey(rhs, K(rhsKeys[i]), static_cast<int>(i));
  }
  ASSERT_EQ(lhs.size(), rhs.size());
  ASSERT_EQ(lhs.size(), static_cast<std::size_t>(kNbKeys));
  EXPECT_TRUE(rhs.find(K(lhsKeys[7])) != rhs.end());
  EXPECT_FALSE(lhs == rhs);
  EXPECT_FALSE(rhs == lhs);
  EXPECT_TRUE(lhs == Table(lhs));
}
}  // namespace

// With std::equal_to (of the key or transparent, or std::ranges::equal_to), the lookup of each element has compared its
// key with operator== already: operator== then compares only the mapped values (nothing for a set). With another key
// equality, the elements are compared, keys included.
TEST(HashTableTest, EqualityComparesTheKeysOnceWithEqualTo) {
  static_assert(sizeof(CountedEqualityKey<1>) <= 16U && sizeof(CountedEqualityKey<3>) > 16U, "");
  CheckKeyComparesOfEqualityOfAllKeyEquals<CountedEqualityKey<1>>();
  CheckKeyComparesOfEqualityOfAllKeyEquals<CountedEqualityKey<3>>();
}

// A key equality coarser than operator== (case-insensitive): tables whose keys are equivalent but spelled differently
// are not equal, as for std::unordered_map (operator== of the keys refines the equivalence of the key equality).
TEST(HashTableTest, EqualityComparesTheElementsWithACoarserKeyEqual) {
  using H = CaseInsensitiveHash;
  using E = CaseInsensitiveEqual;
  CheckEqualityOfEquivalentKeys<HashMap<std::string, int, H, E>>();
  CheckEqualityOfEquivalentKeys<HashSet<std::string, H, E>>();
  CheckEqualityOfEquivalentKeys<FlatHashMap<std::string_view, int, H, E>>();
  CheckEqualityOfEquivalentKeys<FlatHashSet<std::string_view, H, E>>();
  CheckEqualityOfEquivalentKeys<SmallHashMap<std::string, int, 64, H, E>>();
  CheckEqualityOfEquivalentKeys<SmallHashSet<std::string, 4, H, E>>();
}

TEST(HashTableTest, HeterogeneousLookup) {
  using MapType = HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
  MapType m{{"one", 1}, {"two", 2}};
  const std::string_view two("two");
  EXPECT_EQ(m.find(two)->second, 2);
  EXPECT_TRUE(m.find(std::string_view("three")) == m.end());
  EXPECT_TRUE(m.contains(two));
  EXPECT_EQ(m.count(std::string_view("one")), 1U);
  const MapType& cm = m;
  EXPECT_EQ(cm.find(two)->second, 2);
  EXPECT_EQ(std::distance(cm.equal_range(two).first, cm.equal_range(two).second), 1);
  EXPECT_EQ(std::distance(m.equal_range(std::string_view("no")).first, m.equal_range(std::string_view("no")).second),
            0);
  // heterogeneous erase and extract (C++23): no temporary key is built
  EXPECT_EQ(m.erase(std::string_view("no")), 0U);
  EXPECT_EQ(m.erase(two), 1U);
  EXPECT_EQ(m.size(), 1U);
  EXPECT_TRUE(m.extract(std::string_view("no")).empty());
  auto node = m.extract(std::string_view("one"));
  ASSERT_FALSE(node.empty());
  EXPECT_EQ(node.key(), "one");
  EXPECT_TRUE(m.empty());
  EXPECT_TRUE(m.insert(std::move(node)).inserted);
  CheckLookups(m);
  // erase(it) and extract(it) take the overloads of the iterators, also with a non const iterator (which only converts
  // to const_iterator): the heterogeneous overloads exclude the keys convertible to an iterator
  m.insert({{"x", 10}, {"y", 20}});
  auto nodeX = m.extract(m.find(std::string_view("x")));
  ASSERT_FALSE(nodeX.empty());
  EXPECT_EQ(nodeX.mapped(), 10);
  m.erase(m.find(std::string_view("y")));
  EXPECT_EQ(m.size(), 1U);
  EXPECT_EQ(m.begin()->first, "one");
  // a transparent set, and the erasure of a key of the key type
  HashSet<std::string, TransparentStringHash, std::equal_to<>> set{"a", "bb", "ccc"};
  EXPECT_EQ(set.erase(std::string_view("bb")), 1U);
  EXPECT_EQ(set.erase(std::string("a")), 1U);
  EXPECT_FALSE(set.extract(std::string_view("ccc")).empty());
  EXPECT_TRUE(set.empty());
  set.insert({"d", "e"});
  EXPECT_FALSE(set.extract(set.begin()).empty());
  set.erase(set.begin());
  EXPECT_TRUE(set.empty());
  // the keys of the key type are not ambiguous with the iterator overloads
  HashMap<uint32_t, int, std::hash<uint32_t>, std::equal_to<>> ints{{0, 0}, {1, 1}};
  EXPECT_EQ(ints.erase(0), 1U);
  EXPECT_FALSE(ints.extract(1).empty());
  EXPECT_TRUE(ints.empty());
  // not transparent: no heterogeneous overload, the key is converted
  HashSet<std::string> s{"a"};
  EXPECT_TRUE(s.contains("a"));
  EXPECT_EQ(s.erase("a"), 1U);
}

namespace {

/// Name of the key 'i' of the heterogeneous insertions: a view of a string beyond the small string optimization, which
/// outlives the tables.
std::string_view NameOf(int i) {
  static const std::vector<std::string> kNames = [] {
    std::vector<std::string> names;
    for (int n = 0; n < 200; ++n) {
      names.push_back(Make<std::string>(n));
    }
    return names;
  }();
  return kNames[static_cast<std::size_t>(i)];
}

/// The heterogeneous key of 'i' for a table of keys of type Key (NamedKey or IdKey).
template <class Key>
auto HeterogeneousKeyOf(int i) {
  if constexpr (std::is_same<Key, NamedKey>::value) {
    return NameOf(i);
  } else {
    return IdView{static_cast<std::uint32_t>(i)};
  }
}

bool KeyIs(const NamedKey& k, int i) { return k.name == NameOf(i); }
bool KeyIs(const IdKey& k, int i) { return k.id == static_cast<std::uint32_t>(i); }

/// Heterogeneous insertions (C++26) into a map of keys of type NamedKey or IdKey, through all the states of the table
/// (inline, leaving the inline storage, indexed, growing): each insertion builds its key once if it is absent, never if
/// it is present, and its element is indexed by the hash of its heterogeneous key (stored with it for NamedKey).
template <class MapType>
void CheckHeterogeneousMapInsertions() {
  using Key = typename MapType::key_type;
  using iterator = typename MapType::iterator;
  const auto k = [](int i) { return HeterogeneousKeyOf<Key>(i); };
  int& nbBuilt = Key::NbBuilt();
  MapType m;
  // the iterators, also non const ones, take the overloads with a hint
  static_assert(std::is_same<decltype(m.try_emplace(k(0), 0)), std::pair<iterator, bool>>::value, "");
  static_assert(std::is_same<decltype(m.try_emplace(m.begin(), k(0), 0)), iterator>::value, "");
  static_assert(std::is_same<decltype(m.try_emplace(m.cbegin(), k(0))), iterator>::value, "");
  static_assert(std::is_same<decltype(m.insert_or_assign(m.begin(), k(0), 0)), iterator>::value, "");
  static_assert(std::is_same<decltype(std::as_const(m).at(k(0))), const int&>::value, "");
  constexpr int kNbKeys = 100;
  for (int i = 0; i < kNbKeys; ++i) {
    if constexpr (std::is_same<Key, NamedKey>::value) {
      // building the key throws: nothing changes
      const auto size = m.size();
      ASSERT_THROW(m.try_emplace(NamedKey::kThrowingName, i), ConversionException);
      ASSERT_THROW(m[NamedKey::kThrowingName], ConversionException);
      ASSERT_EQ(m.size(), size);
    }
    nbBuilt = 0;
    switch (i % 6) {
      case 0:
        ASSERT_TRUE(m.try_emplace(k(i), i).second);
        break;
      case 1:
        ASSERT_EQ(m.try_emplace(m.cbegin(), k(i), i)->second, i);
        break;
      case 2:
        ASSERT_EQ(m.try_emplace(m.begin(), k(i), i)->second, i);
        break;
      case 3:
        ASSERT_TRUE(m.insert_or_assign(k(i), i).second);
        break;
      case 4:
        ASSERT_EQ(m.insert_or_assign(m.cend(), k(i), i)->second, i);
        break;
      default:
        ASSERT_EQ(m[k(i)], 0);  // value initialized
        m[k(i)] = i;
        break;
    }
    ASSERT_EQ(nbBuilt, 1);
    // the key is present: none is built
    ASSERT_FALSE(m.try_emplace(k(i), -1).second);
    ASSERT_EQ(m.try_emplace(m.cbegin(), k(i), -1)->second, i);
    ASSERT_EQ(m[k(i)], i);
    ASSERT_FALSE(m.insert_or_assign(k(i), -1).second);
    ASSERT_EQ(m.at(k(i)), -1);
    ASSERT_EQ(m.insert_or_assign(m.begin(), k(i), i)->second, i);
    ASSERT_EQ(std::as_const(m).at(k(i)), i);
    ASSERT_EQ(nbBuilt, 1);
  }
  EXPECT_EQ(m.size(), static_cast<std::size_t>(kNbKeys));
  EXPECT_THROW((void)m.at(k(kNbKeys)), std::out_of_range);
  EXPECT_THROW((void)std::as_const(m).at(k(kNbKeys)), std::out_of_range);
  // the keys of the key type find their elements: they were indexed by the hash of their key
  CheckLookups(m);
  if constexpr (!kFlatStorage<MapType>) {
    int i = 0;
    for (const auto& kv : m) {  // in the order of insertion
      ASSERT_TRUE(KeyIs(kv.first, i));
      ASSERT_EQ(kv.second, i);
      ++i;
    }
  }
  // the keys of the key type, also non const lvalues, take the standard overloads (which copy them), without ambiguity
  nbBuilt = 0;
  Key key(k(kNbKeys));
  const Key constKey(k(kNbKeys + 1));
  EXPECT_TRUE(m.try_emplace(key, 1).second);
  EXPECT_FALSE(m.insert_or_assign(key, 2).second);
  EXPECT_EQ(m.at(key), 2);
  EXPECT_EQ(m[constKey], 0);
  EXPECT_EQ(m.try_emplace(m.begin(), constKey, 3)->second, 0);
  EXPECT_EQ(m.insert_or_assign(m.cbegin(), key, 4)->second, 4);
  EXPECT_TRUE(m.try_emplace(Key(k(kNbKeys + 2))).second);
  EXPECT_EQ(nbBuilt, 3);
  CheckLookups(m);
}

/// Heterogeneous insertions (C++26) into a set of keys of type NamedKey or IdKey, like CheckHeterogeneousMapInsertions.
template <class SetType>
void CheckHeterogeneousSetInsertions() {
  using Key = typename SetType::key_type;
  using iterator = typename SetType::iterator;
  const auto k = [](int i) { return HeterogeneousKeyOf<Key>(i); };
  int& nbBuilt = Key::NbBuilt();
  SetType s;
  static_assert(std::is_same<decltype(s.insert(k(0))), std::pair<iterator, bool>>::value, "");
  static_assert(std::is_same<decltype(s.insert(s.begin(), k(0))), iterator>::value, "");
  constexpr int kNbKeys = 100;
  for (int i = 0; i < kNbKeys; ++i) {
    if constexpr (std::is_same<Key, NamedKey>::value) {
      const auto size = s.size();
      ASSERT_THROW(s.insert(NamedKey::kThrowingName), ConversionException);
      ASSERT_EQ(s.size(), size);
    }
    nbBuilt = 0;
    if (i % 2 == 0) {
      ASSERT_TRUE(s.insert(k(i)).second);
    } else {
      ASSERT_TRUE(KeyIs(*s.insert(s.begin(), k(i)), i));
    }
    ASSERT_EQ(nbBuilt, 1);
    ASSERT_FALSE(s.insert(k(i)).second);
    ASSERT_TRUE(KeyIs(*s.insert(s.cend(), k(i)), i));
    ASSERT_EQ(nbBuilt, 1);
  }
  EXPECT_EQ(s.size(), static_cast<std::size_t>(kNbKeys));
  CheckSetLookups(s);
  if constexpr (!kFlatStorage<SetType>) {
    int i = 0;
    for (const Key& key : s) {  // in the order of insertion
      ASSERT_TRUE(KeyIs(key, i));
      ++i;
    }
  }
  // the iterators of a set of the same type are a range to insert, not a hint and a key
  SetType copy;
  static_assert(std::is_same<decltype(copy.insert(s.begin(), s.end())), void>::value, "");
  copy.insert(s.begin(), s.end());
  EXPECT_TRUE(copy == s);
  // the keys of the key type, also non const lvalues, take the standard overloads, without ambiguity
  nbBuilt = 0;
  Key key(k(kNbKeys));
  EXPECT_TRUE(s.insert(key).second);
  EXPECT_TRUE(KeyIs(*s.insert(s.begin(), key), kNbKeys));
  EXPECT_TRUE(KeyIs(*s.insert(s.cbegin(), Key(k(kNbKeys + 1))), kNbKeys + 1));
  EXPECT_EQ(nbBuilt, 2);
  CheckSetLookups(s);
}

}  // namespace

// Heterogeneous insertions (C++26), when both the hash function and the key equality predicate are transparent: the
// key is built from the argument only if it is inserted
TEST(HashTableTest, HeterogeneousInsertion) {
  CheckHeterogeneousMapInsertions<HashMap<NamedKey, int, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousMapInsertions<HashMap<IdKey, int, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousMapInsertions<FlatHashMap<IdKey, int, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousMapInsertions<SmallHashMap<NamedKey, int, 4, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousMapInsertions<SmallHashMap<IdKey, int, 4, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousSetInsertions<HashSet<NamedKey, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousSetInsertions<FlatHashSet<IdKey, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousSetInsertions<SmallHashSet<NamedKey, 4, TransparentKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousSetInsertions<SmallHashSet<IdKey, 6, TransparentKeyHash, TransparentKeyEqual>>();
  // without the check of the hash of the built keys (the code of the release builds)
  CheckHeterogeneousMapInsertions<SmallHashMap<NamedKey, int, 4, MayThrowKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousMapInsertions<FlatHashMap<IdKey, int, MayThrowKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousSetInsertions<SmallHashSet<NamedKey, 4, MayThrowKeyHash, TransparentKeyEqual>>();
  CheckHeterogeneousSetInsertions<FlatHashSet<IdKey, MayThrowKeyHash, TransparentKeyEqual>>();

  // string keys, from views and C strings
  HashMap<std::string, int, TransparentStringHash, std::equal_to<>> m;
  m["one"] = 1;
  const char* two = "two";
  m[two] = 2;
  EXPECT_TRUE(m.try_emplace(std::string_view("three"), 3).second);
  EXPECT_FALSE(m.try_emplace("three", 30).second);
  EXPECT_FALSE(m.insert_or_assign(std::string_view("one"), 10).second);
  EXPECT_EQ(m.at("one"), 10);
  EXPECT_EQ(m.at(std::string_view("two")), 2);
  EXPECT_THROW((void)m.at("four"), std::out_of_range);
  EXPECT_EQ(m.size(), 3U);
  CheckLookups(m);
  HashSet<std::string, TransparentStringHash, std::equal_to<>> s;
  EXPECT_TRUE(s.insert("a").second);
  EXPECT_FALSE(s.insert(std::string_view("a")).second);
  EXPECT_EQ(*s.insert(s.begin(), std::string_view("b")), "b");
  EXPECT_EQ(s.size(), 2U);
  CheckSetLookups(s);

#ifndef NDEBUG
  // debug builds assert that the key built from a heterogeneous key has its hash, also inline
  HashMap<NamedKey, int, InconsistentNameHash, TransparentKeyEqual> inconsistent;
  EXPECT_DEATH(inconsistent.try_emplace(NameOf(0), 0), "heterogeneous insertion");
  SmallHashSet<NamedKey, 4, InconsistentNameHash, TransparentKeyEqual> inconsistentSet;
  EXPECT_DEATH(inconsistentSet.insert(NameOf(0)), "heterogeneous insertion");
#endif
}

TEST(HashTableTest, FunctionPointerAndFinalHashes) {
  HashMap<int, int, std::size_t (*)(const int&)> m(0, HashIntFunction);
  HashMap<int, int, FinalIntHash> f;
  for (int i = 0; i < 100; ++i) {
    m[i] = i;
    f[i] = i;
  }
  EXPECT_EQ(m.at(50), 50);
  EXPECT_EQ(f.at(50), 50);
  EXPECT_EQ(m.hash_function(), &HashIntFunction);
  HashMap<int, int, std::size_t (*)(const int&)> copy(m);
  EXPECT_TRUE(copy == m);
}

TEST(HashTableTest, EmplaceMovesTheElementOnce) {
  struct ThrowingMove {
    static int& NbMoves() {
      static int nbMoves = 0;
      return nbMoves;
    }

    explicit ThrowingMove(int) {}
    ThrowingMove(ThrowingMove&&) noexcept(false) { ++NbMoves(); }
  };
  const ChecksMoves noMoves(Moves::kNever);  // the checks move the elements at other insertions
  HashMap<int, ThrowingMove> emplaced;
  HashMap<int, ThrowingMove> tried;
  for (int i = 0; i < 200; ++i) {
    ThrowingMove::NbMoves() = 0;
    tried.try_emplace(i, i);
    const int nbMovesOfGrowth = ThrowingMove::NbMoves();  // with the new element, 0 if the table does not grow
    ThrowingMove::NbMoves() = 0;
    emplaced.emplace(std::piecewise_construct, std::forward_as_tuple(i), std::forward_as_tuple(i));
    ASSERT_EQ(ThrowingMove::NbMoves(), std::max(nbMovesOfGrowth, 1)) << i;
  }
}

TEST(HashTableTest, NodesSharedWithTheAmcSets) {
  HashSet<int> hs{1, 2, 3};
  FlatSet<int, std::less<int>, amc::allocator<int>> fs;
  fs.insert(hs.extract(2));
  EXPECT_TRUE(fs.contains(2));
  EXPECT_FALSE(hs.contains(2));
  hs.insert(fs.extract(2));
  EXPECT_TRUE(hs.contains(2));
#ifdef AMC_SMALLSET
  SmallSet<int, 4> ss;
  ss.insert(hs.extract(hs.begin()));
  EXPECT_EQ(ss.size(), 1U);
  EXPECT_EQ(hs.size(), 2U);
#endif
}

namespace {
// The merge into a table without storage moves all the elements at once: the same result as one by one, and the source
// keeps its storage, hence the references to its next elements within the size given to reserve.
template <class Table>
void CheckMergeIntoTableWithoutStorage(int nbElements) {
  Table src;
  src.reserve(SizeOf<Table>(static_cast<std::size_t>(nbElements)));
  for (int i = 0; i < nbElements; ++i) {
    InsertKey(src, Make<typename Table::key_type>(i), i);
  }
  const Table expected(src);
  const auto nbBuckets = src.bucket_count();
  Table dst;
  dst.merge(src);
  EXPECT_TRUE(dst == expected);
  EXPECT_TRUE(std::equal(dst.begin(), dst.end(), expected.begin(), expected.end()) || kFlatStorage<Table>);
  EXPECT_TRUE(src.empty());
  EXPECT_TRUE(src.begin() == src.end());
  EXPECT_EQ(src.bucket_count(), nbBuckets);
  // the source again, up to the size reserved
  InsertKey(src, Make<typename Table::key_type>(0), 0);
  const auto* const pFirst = std::addressof(*src.begin());
  for (int i = 1; i < nbElements; ++i) {
    InsertKey(src, Make<typename Table::key_type>(i), i);
  }
  EXPECT_EQ(std::addressof(*src.find(Make<typename Table::key_type>(0))), pFirst);
  EXPECT_TRUE(src == expected);
  // into a table with elements, all of them present: they stay in the source
  dst.merge(src);
  EXPECT_TRUE(dst == expected);
  EXPECT_TRUE(src == expected);
}
}  // namespace

TEST(HashTableTest, MergeIntoTableWithoutStorage) {
  for (const int nbElements : {1, 2, 3, 9, 10, 100, 1000}) {
    CheckMergeIntoTableWithoutStorage<HashMap<int, int>>(nbElements);
    CheckMergeIntoTableWithoutStorage<HashMap<std::string, int>>(nbElements);
    CheckMergeIntoTableWithoutStorage<HashSet<std::string>>(nbElements);
    CheckMergeIntoTableWithoutStorage<FlatHashMap<int, int>>(nbElements);
    CheckMergeIntoTableWithoutStorage<FlatHashSet<int>>(nbElements);
    CheckMergeIntoTableWithoutStorage<SmallHashMap<int, int, 4>>(nbElements);
  }
  // an element after the ones merged from a table with holes: until an element is erased, the order of insertion
  HashSet<int> src{0, 1, 2, 3, 4, 5, 6, 7};
  src.erase(2);
  src.erase(4);
  HashSet<int> dst;
  dst.merge(src);
  dst.insert(100);
  EXPECT_EQ(std::vector<int>(dst.begin(), dst.end()), (std::vector<int>{0, 1, 3, 5, 6, 7, 100}));
}

// A table sharing the salt of a flat source with a larger index only grows for the elements of both tables, not to the
// index of the source, which may hold few of them.
TEST(HashTableTest, MergeFromSparseSourceOfTheSameSalt) {
  FlatHashMap<int, int> dst;
  for (int i = 0; i < 10; ++i) {
    dst.try_emplace(i, i);
  }
  FlatHashMap<int, int> src(dst);  // the same salt
  const auto nbBuckets = dst.bucket_count();
  src.clear();
  src.reserve(100000);
  src.try_emplace(100, 100);
  dst.merge(src);
  EXPECT_EQ(dst.size(), 11U);
  EXPECT_EQ(dst.at(100), 100);
  EXPECT_TRUE(src.empty());
  EXPECT_EQ(dst.bucket_count(), nbBuckets);
}

// A braced list of zeros or null pointers is an element or a key, not an iterator made of two pointers
TEST(HashTableTest, BracedListsOfZerosAreNotIterators) {
  const auto check = [](auto m) {
    using MapType = decltype(m);
    using K = typename MapType::key_type;
    m.insert(m.end(), {0, 0});
    m.insert({0, 0});
    EXPECT_EQ(m.size(), 1U);
    EXPECT_EQ(m.erase(K(0)), 1U);
  };
  check(HashMap<int, int>());
  check(FlatHashMap<int, int>());
  check(SmallHashMap<int, int, 4>());
  HashMap<int*, int*> pointers;
  pointers.insert(pointers.end(), {nullptr, nullptr});
  EXPECT_TRUE(pointers.contains(nullptr));

  struct PairHash {
    std::size_t operator()(const std::pair<int, int>& p) const noexcept { return std::hash<int>()(p.first + p.second); }
  };
  HashSet<std::pair<int, int>, PairHash> pairs;
  pairs.insert(pairs.end(), {0, 0});
  EXPECT_EQ(pairs.count({0, 0}), 1U);
  EXPECT_FALSE(pairs.extract({0, 0}).empty());
  EXPECT_TRUE(pairs.empty());
}

// Two tables of the same salt with as many buckets: the destination grows once, before the elements which come in the
// order of their home groups pile up in its first ones, but not for the elements it already has.
TEST(HashTableTest, FlatTablesOfTheSameSaltGrowBeforeTheyMerge) {
  using MapType = FlatHashMap<int, int, NothrowCountingHash<int>>;
  constexpr int kNbElements = 4000;
  for (const bool range : {false, true}) {
    for (const bool sameKeys : {false, true}) {
      MapType dst;
      dst.reserve(kNbElements);
      dst.try_emplace(-1, -1);
      MapType src(dst);
      while (dst.size() < 2U * kNbElements / 3U) {
        dst.try_emplace(static_cast<int>(dst.size()), 1);
      }
      while (src.size() < kNbElements) {
        src.try_emplace(static_cast<int>(src.size()) + (sameKeys ? 0 : 100000), 1);
      }
      if (sameKeys) {
        dst = src;
      }
      const auto nbBuckets = dst.bucket_count();
      ASSERT_EQ(src.bucket_count(), nbBuckets);
      const auto oldSize = dst.size();
      const auto newSize = sameKeys ? oldSize : oldSize + src.size() - 1U;
      NothrowCountingHash<int>::NbCalls() = 0;
      if (range) {
        dst.insert(src.begin(), src.end());
        // the keys of the range, the ones moved to the larger index, and the ones looked up to estimate the new size (a
        // growth during the insertion would move as many elements as the smaller index holds)
        EXPECT_LE(NothrowCountingHash<int>::NbCalls(), static_cast<int>(src.size() + oldSize) + 256);
      } else {
        dst.merge(src);
        EXPECT_EQ(src.size(), sameKeys ? oldSize : 1U);
      }
      EXPECT_EQ(dst.size(), newSize);
      EXPECT_EQ(dst.bucket_count(), sameKeys ? nbBuckets : 2U * nbBuckets);
      CheckLookups(dst);
    }
  }
}

// A size type which is not std::uintmax_t, but as large
TEST(HashTableTest, FlatTablesOfLargeSizeType) {
  using SizeType =
      std::conditional_t<std::is_same<std::uintmax_t, unsigned long>::value, unsigned long long, unsigned long>;
  using MapType =
      FlatHashMap<int, int, std::hash<int>, std::equal_to<int>, amc::allocator<std::pair<const int, int>>, SizeType>;
  MapType src;
  for (int i = 0; i < 2000; ++i) {
    src.try_emplace(i, i);
  }
  MapType dst(src);
  dst.erase(0);
  dst.insert(src.begin(), src.end());
  EXPECT_TRUE(dst == src);
  dst.erase(1);
  dst.merge(src);
  EXPECT_EQ(dst.size(), 2000U);
  EXPECT_EQ(src.size(), 1999U);
}

TEST(HashTableTest, MergeOfOtherTypes) {
  HashMap<int, int> m{{1, 1}, {2, 2}};
  SmallHashMap<int, int, 4, ConvHash, std::equal_to<int>, amc::allocator<std::pair<const int, int>>, uint16_t> small{
      {2, 20}, {3, 30}};
  m.merge(small);
  EXPECT_EQ(m.size(), 3U);
  EXPECT_EQ(small.size(), 1U);
  EXPECT_EQ(m.at(3), 30);
  small.merge(m);
  EXPECT_EQ(small.size(), 3U);
  EXPECT_EQ(m.size(), 1U);
}

// The elements are never moved one by one if they are trivially relocatable (memcpy, or realloc for the dense storage
// with amc::allocator), nor by erasures; the keys of the maps are moved (not copied) when an element moves.
TEST(HashTableTest, MovesOfTheElements) {
  FlatHashMap<int, ComplexTriviallyRelocatableType> flat;  // trivially relocatable elements of 24 bytes
  HashMap<ComplexTriviallyRelocatableType, int, ConvHash> dense;
  TypeStats::_stats = TypeStats();
  TypeStats::_stats.start();
  for (int i = 0; i < 1000; ++i) {
    flat.try_emplace(i, static_cast<uint32_t>(i));
    dense.emplace(std::piecewise_construct, std::forward_as_tuple(static_cast<uint32_t>(i)), std::forward_as_tuple(i));
  }
  for (int i = 0; i < 1000; i += 2) {
    flat.erase(i);
    dense.erase(dense.find(ComplexTriviallyRelocatableType(static_cast<uint32_t>(i))));
  }
  flat.rehash(SizeOf<decltype(flat)>(4U * flat.bucket_count()));
  dense.rehash(SizeOf<decltype(dense)>(4U * dense.bucket_count()));
#ifdef AMC_NONSTD_FEATURES
  dense.shrink_to_fit();  // fills the holes
  EXPECT_EQ(dense.capacity(), 500U);
#endif
  TypeStats::_stats.end();
  EXPECT_EQ(TypeStats::_stats._nbMoveConstructs, 0U);
  EXPECT_EQ(TypeStats::_stats._nbMoveAssignments, 0U);
  EXPECT_EQ(TypeStats::_stats._nbCopyConstructs, 0U);
  EXPECT_EQ(TypeStats::_stats._nbDestructs, 1000U + 500U);  // the erased elements, the temporary keys of find
  for (int i = 1; i < 1000; i += 2) {
    ASSERT_EQ(static_cast<uint32_t>(flat.at(i)), static_cast<uint32_t>(i));
    ASSERT_EQ(dense.at(ComplexTriviallyRelocatableType(static_cast<uint32_t>(i))), i);
  }

  // the keys of non trivially relocatable elements are moved, also through the nodes and the merges
  HashMap<ComplexNonTriviallyRelocatableType, int, ConvHash> m;
  HashMap<ComplexNonTriviallyRelocatableType, int, ConvHash> other;
  for (int i = 0; i < 100; ++i) {
    m.emplace(std::piecewise_construct, std::forward_as_tuple(static_cast<uint32_t>(i)), std::forward_as_tuple(i));
  }
  TypeStats::_stats = TypeStats();
  TypeStats::_stats.start();
  auto node = m.extract(m.begin());
  other.insert(std::move(node));
  other.merge(m);
#ifdef AMC_NONSTD_FEATURES
  other.shrink_to_fit();
#endif
  TypeStats::_stats.end();
  EXPECT_EQ(TypeStats::_stats._nbCopyConstructs, 0U);
  EXPECT_GT(TypeStats::_stats._nbMoveConstructs, 0U);
  EXPECT_EQ(other.size(), 100U);
  EXPECT_TRUE(m.empty());
}

namespace {
/// Element without assignment operators: the hash tables never assign their elements, but for insert_or_assign and
/// the assignments of the mapped values by the users.
struct NonAssignableType {
  explicit NonAssignableType(int i) : _s(Make<std::string>(i)) {}
  NonAssignableType(const NonAssignableType&) = default;
  NonAssignableType(NonAssignableType&&) = default;
  NonAssignableType& operator=(const NonAssignableType&) = delete;
  NonAssignableType& operator=(NonAssignableType&&) = delete;
  ~NonAssignableType() = default;

  std::string _s;
};
}  // namespace

namespace {
/// Recursive structure: the mapped type of a HashMap may be incomplete where the map is declared (not for FlatHashMap
/// and SmallHashMap, which hold their elements in their index or inline storage).
struct TreeNode {
  HashMap<int, TreeNode> children;
  HashMap<std::string, TreeNode> namedChildren;  // with cached hashes
  int value = 0;
};
}  // namespace

TEST(HashTableTest, IncompleteMappedType) {
  static_assert(std::is_nothrow_move_constructible<TreeNode>::value, "");
  static_assert(is_trivially_relocatable<HashMap<int, TreeNode>>::value, "");
  TreeNode root;
  for (int i = 0; i < 50; ++i) {
    TreeNode& child = root.children[i];
    child.value = i;
    child.namedChildren[Make<std::string>(i)].value = i + 1;
    child.children[i].children[i].value = 2 * i;
  }
  const TreeNode copy = root;
  TreeNode moved = std::move(root);
  for (int i = 0; i < 50; i += 2) {
    ASSERT_EQ(moved.children.erase(i), 1U);
  }
  moved.children.rehash(1000);
  EXPECT_EQ(moved.children.size(), 25U);
  EXPECT_EQ(copy.children.size(), 50U);
  EXPECT_EQ(copy.children.at(8).namedChildren.at(Make<std::string>(8)).value, 9);
  EXPECT_EQ(moved.children.at(7).children.at(7).children.at(7).value, 14);
  root = copy;
  root.namedChildren.swap(root.children.at(3).namedChildren);
  EXPECT_EQ(root.namedChildren.at(Make<std::string>(3)).value, 4);
  EXPECT_TRUE(root.children.at(3).namedChildren.empty());
  CheckLookups(moved.children);
  CheckLookups(root.children);
}

TEST(HashTableTest, NonAssignableElements) {
  HashMap<int, NonAssignableType> m;
  SmallHashMap<int, NonAssignableType, 4> small;
  for (int i = 0; i < 100; ++i) {
    m.try_emplace(i, i);
    small.try_emplace(i, i);
  }
  for (int i = 0; i < 100; i += 3) {
    m.erase(i);
    small.erase(small.find(i));
  }
  EXPECT_EQ(erase_if(m, [](const std::pair<const int, NonAssignableType>& kv) { return kv.first % 2 == 0; }), 33U);
  m.insert(m.extract(1));
  m.merge(small);
  EXPECT_EQ(small.size(), 33U);
  m.rehash(1000);
  HashMap<int, NonAssignableType> copy;
  copy = m;
  copy.swap(m);
  small.clear();
  EXPECT_EQ(m.size(), 66U);
  EXPECT_EQ(m.at(4)._s, Make<std::string>(4));
  CheckLookups(m);
}

namespace {

/// Equal when their low 16 bits are: values of different representations compare equal.
enum class LowBitsKey : std::uint32_t { kA = 1U, kAAlias = 0x10001U, kB = 2U, kC = 3U };

bool operator==(LowBitsKey lhs, LowBitsKey rhs) noexcept {
  return (static_cast<std::uint32_t>(lhs) & 0xFFFFU) == (static_cast<std::uint32_t>(rhs) & 0xFFFFU);
}

struct LowBitsKeyHash {
  std::size_t operator()(LowBitsKey k) const noexcept { return static_cast<std::uint32_t>(k) & 0xFFFFU; }
};

/// Hashes the std::uint32_t and std::uint64_t values alike, for lookups of std::uint64_t keys in a set of
/// std::uint32_t.
struct WideningHash {
  using is_transparent = void;
  std::size_t operator()(std::uint64_t v) const noexcept { return std::hash<std::uint64_t>()(v); }
};

/// Lookups of the elements of a table, from empty to one element past its inline capacity, and with a hole.
template <class Table, class KeyFor>
void CheckInlineLookups(std::size_t inlineCapacity, KeyFor keyFor) {
  Table t;
  const Table& ct = t;
  for (std::size_t size = 0; size <= inlineCapacity + 1U; ++size) {
    if (size > 0U) {
      if constexpr (IsHashMap<Table>::value) {
        ASSERT_TRUE(t.emplace(keyFor(size - 1U), static_cast<int>(size - 1U)).second);
      } else {
        ASSERT_TRUE(t.insert(keyFor(size - 1U)).second);
      }
    }
    ASSERT_EQ(t.bucket_count() == 0U, size <= inlineCapacity);
    for (std::size_t i = 0; i < size; ++i) {
      const auto it = t.find(keyFor(i));
      ASSERT_NE(it, t.end());
      if constexpr (IsHashMap<Table>::value) {
        EXPECT_EQ(it->second, static_cast<int>(i));
        EXPECT_EQ(ct.at(keyFor(i)), static_cast<int>(i));
      } else {
        EXPECT_EQ(*it, keyFor(i));
      }
      auto next = it;
      ++next;  // reads the occupancy byte of the iterator returned by find
      if (size <= inlineCapacity) {
        EXPECT_EQ(std::distance(t.begin(), it), static_cast<std::ptrdiff_t>(i));
        EXPECT_EQ(next == t.end(), i + 1U == size);
      }
      EXPECT_EQ(ct.find(keyFor(i)), it);
      EXPECT_TRUE(ct.contains(keyFor(i)));
      EXPECT_EQ(ct.count(keyFor(i)), 1U);
      const auto range = ct.equal_range(keyFor(i));
      EXPECT_EQ(range.first, it);
      EXPECT_EQ(range.second, next);
    }
    for (std::size_t i = size; i < size + 3U; ++i) {
      EXPECT_EQ(t.find(keyFor(i)), t.end());
      EXPECT_FALSE(ct.contains(keyFor(i)));
      EXPECT_EQ(ct.count(keyFor(i)), 0U);
    }
    if (size >= 2U && size <= inlineCapacity) {
      Table holed(t);
      ASSERT_EQ(holed.erase(keyFor(0)), 1U);  // a hole: the lookups test the occupancy bytes
      EXPECT_EQ(holed.find(keyFor(0)), holed.end());
      EXPECT_FALSE(holed.contains(keyFor(0)));
      for (std::size_t i = 1; i < size; ++i) {
        EXPECT_NE(holed.find(keyFor(i)), holed.end());
        EXPECT_TRUE(holed.contains(keyFor(i)));
      }
    }
  }
}

}  // namespace

// The lookups of the inline elements compare all of them, without an early exit, for the scalar keys compared with
// operator==: integers, pointers, floating point numbers, enumerations with their own operator==, heterogeneous keys.
TEST(HashTableTest, InlineLookupsOfScalarKeys) {
  const auto u32Key = [](std::size_t i) { return static_cast<std::uint32_t>(0x9E3779B9U * (i + 1U)); };
  CheckInlineLookups<SmallHashSet<std::uint32_t, 1>>(1, u32Key);
  CheckInlineLookups<SmallHashSet<std::uint32_t, 16>>(16, u32Key);
  CheckInlineLookups<SmallHashSet<std::uint32_t, 8, std::hash<std::uint32_t>, std::equal_to<std::uint32_t>,
                                  amc::allocator<std::uint32_t>, std::size_t>>(8, u32Key);
  CheckInlineLookups<SmallHashMap<std::uint32_t, int, 8>>(8, u32Key);
  CheckInlineLookups<SmallHashSet<std::int64_t, 4>>(
      4, [](std::size_t i) { return -static_cast<std::int64_t>(i) * 0x100000001LL; });
  CheckInlineLookups<SmallHashMap<double, int, 4>>(4, [](std::size_t i) { return static_cast<double>(i) - 0.5; });
  int storage[12]{};
  CheckInlineLookups<SmallHashSet<const int*, 8>>(8, [&storage](std::size_t i) -> const int* { return &storage[i]; });

  SmallHashSet<double, 4> zeros;
  zeros.insert({1.0, -0.0});
  EXPECT_EQ(zeros.find(+0.0), std::next(zeros.begin()));
  EXPECT_FALSE(zeros.insert(+0.0).second);

  SmallHashSet<LowBitsKey, 4, LowBitsKeyHash> enums;
  enums.insert({LowBitsKey::kB, LowBitsKey::kA, LowBitsKey::kC});
  EXPECT_EQ(enums.find(LowBitsKey::kAAlias), std::next(enums.begin()));
  EXPECT_TRUE(enums.contains(LowBitsKey::kAAlias));

  SmallHashSet<std::uint32_t, 4, WideningHash, std::equal_to<>> wide;
  wide.insert({10U, 20U, 30U});
  EXPECT_EQ(wide.find(std::uint64_t{20}), std::next(wide.begin()));
  EXPECT_TRUE(wide.contains(std::uint64_t{30}));
  EXPECT_FALSE(wide.contains((std::uint64_t{1} << 32U) + 30U));
}

// Lookups and iterations of tables shared by threads, and tables built in parallel (their salts come from per-thread
// sequences): ThreadSanitizer reports a data race between them, if any.
TEST(HashTableTest, ConcurrentReadsAndConstructions) {
  static constexpr std::uint64_t kNbKeys = 3000;
  static constexpr unsigned kNbThreads = 4;
  HashMap<std::uint64_t, std::uint64_t> dense;
  FlatHashMap<std::uint64_t, std::uint64_t> flat;
  HashMap<std::string, std::uint64_t> strings;
  SmallHashMap<std::uint64_t, std::uint64_t, 8> small;
  for (std::uint64_t k = 0; k < kNbKeys; ++k) {
    dense[k] = k;
    flat[k] = k;
    strings[Make<std::string>(static_cast<int>(k))] = k;
  }
  for (std::uint64_t k = 0; k < 8; ++k) {
    small[k] = k;
  }
  std::vector<std::uint64_t> sums(kNbThreads);
  std::vector<int> builtRight(kNbThreads);
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < kNbThreads; ++t) {
    threads.emplace_back([&, t] {
      const auto& cdense = dense;
      const auto& cflat = flat;
      const auto& cstrings = strings;
      const auto& csmall = small;
      std::uint64_t sum = 0;
      for (std::uint64_t k = 0; k < kNbKeys + 100; ++k) {
        const auto it = cdense.find(k);
        sum += it == cdense.end() ? 0U : it->second;
        sum += cflat.count(k) != 0 ? cflat.at(k) : 0U;
        sum += cstrings.contains(Make<std::string>(static_cast<int>(k))) ? 1U : 0U;
        sum += csmall.contains(k) ? 1U : 0U;
      }
      for (const auto& e : cdense) {
        sum += e.second;
      }
      for (const auto& e : cflat) {
        sum += e.second;
      }
      sums[t] = sum;
      int right = 1;
      for (int round = 0; round < 20; ++round) {
        HashMap<std::uint64_t, std::uint64_t> built;
        FlatHashMap<std::uint64_t, std::uint64_t> builtFlat;
        for (std::uint64_t k = 0; k < 500; ++k) {
          built[k * (t + 1U)] = k;
          builtFlat[k] = k;
        }
        const HashMap<std::uint64_t, std::uint64_t> copy(built);
        right &= copy.size() == 500U && copy.at(499U * (t + 1U)) == 499U && builtFlat.erase(7) == 1U ? 1 : 0;
      }
      builtRight[t] = right;
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
  const std::uint64_t valuesSum = kNbKeys * (kNbKeys - 1U) / 2U;
  for (unsigned t = 0; t < kNbThreads; ++t) {
    EXPECT_EQ(sums[t], 4U * valuesSum + kNbKeys + 8U) << t;
    EXPECT_EQ(builtRight[t], 1) << t;
  }
}

/// Mapped type keeping the address of the integer it is built from (like std::reference_wrapper<const int>, but built
/// from an rvalue too).
struct AddressOfInt {
  AddressOfInt(const int& i) : _p(&i) {}  // NOLINT(google-explicit-constructor): assigned an int by insert_or_assign

  const int& get() const { return *_p; }

  const int* _p;
};

/// Inserts 300 references to elements of a vector by try_emplace, emplace and insert_or_assign, through the growths of
/// the table and past the home groups of their keys, and checks that they refer to them.
template <class MapType>
void CheckElementsBuiltFromTheArguments() {
  std::vector<int> values(300);
  for (int i = 0; i < 300; ++i) {
    values[static_cast<std::size_t>(i)] = i;
  }
  MapType m;
  for (int i = 0; i < 100; ++i) {
    m.try_emplace(i, values[static_cast<std::size_t>(i)]);
    m.emplace(100 + i, values[static_cast<std::size_t>(100 + i)]);
    m.insert_or_assign(200 + i, values[static_cast<std::size_t>(200 + i)]);
  }
  ASSERT_EQ(m.size(), 300U);
  for (int i = 0; i < 300; ++i) {
    ASSERT_EQ(&m.at(i).get(), &values[static_cast<std::size_t>(i)]);
  }
}

// The elements are built from the arguments of the insertions, not from copies of them (out-of-line part, see
// hash_details::ArgsInRegisters): a mapped std::reference_wrapper<const int> built from an int refers to it.
TEST(HashTableTest, ElementsBuiltFromTheArguments) {
  CheckElementsBuiltFromTheArguments<HashMap<int, std::reference_wrapper<const int>>>();
  CheckElementsBuiltFromTheArguments<FlatHashMap<int, std::reference_wrapper<const int>>>();
  CheckElementsBuiltFromTheArguments<SmallHashMap<int, std::reference_wrapper<const int>, 4>>();
  CheckElementsBuiltFromTheArguments<HashMap<int, AddressOfInt>>();
  CheckElementsBuiltFromTheArguments<FlatHashMap<int, AddressOfInt>>();
  CheckElementsBuiltFromTheArguments<SmallHashMap<int, AddressOfInt, 4>>();
}

}  // namespace amc
