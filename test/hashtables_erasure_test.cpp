// Tests of the erasures of the hash tables: clear(), erasures of keys, iterators and ranges, extraction, holes.

#include <array>
#include <optional>

#include "hashtablestestcommon.hpp"

namespace amc {

namespace {

enum class ClearEnumKey : std::uint64_t {};

}  // namespace
}  // namespace amc

/// std::hash of an enumeration, specialized by the program: code of the user, which clear() never calls. Counts its
/// calls.
namespace std {
template <>
struct hash<amc::ClearEnumKey> {
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }

  std::size_t operator()(amc::ClearEnumKey k) const noexcept {
    ++NbCalls();
    return static_cast<std::size_t>(k);
  }
};
}  // namespace std

namespace amc {
namespace {

template <class Key>
Key ClearKey(std::uint64_t k) {
  if constexpr (std::is_same<Key, std::string>::value) {
    return Make<std::string>(static_cast<int>(k));
  } else {
    return static_cast<Key>(k);
  }
}

/// Whether the hash function 'Hash' counts its calls (Hash::NbCalls()).
template <class Hash, class = void>
struct CountsCalls : std::false_type {};

template <class Hash>
struct CountsCalls<Hash, std::void_t<decltype(Hash::NbCalls())>> : std::true_type {};

// clear() finds the elements of a sparse dense index by their stored hashes, or by std::hash of their integer keys. It
// never calls a hash function of the user, even without data members (it may read a global pool of interned strings,
// already released), nor std::hash of an enumeration, which the program may specialize.
static_assert(hash_details::TestAccess::ClearsByElement<HashMap<std::uint64_t, int>>(), "");
static_assert(hash_details::TestAccess::ClearsByElement<SmallHashMap<std::uint64_t, int, 4>>(), "");
static_assert(!hash_details::TestAccess::ClearsByElement<HashSet<ClearEnumKey>>(), "");
static_assert(hash_details::TestAccess::ClearsByElement<HashMap<std::string, int, CountingHash<std::string>>>(), "");
static_assert(!hash_details::TestAccess::ClearsByElement<HashMap<std::uint64_t, int, ConstantHash>>(), "");
static_assert(!hash_details::TestAccess::ClearsByElement<HashMap<std::string_view, int>>(), "");
static_assert(!hash_details::TestAccess::ClearsByElement<FlatHashMap<std::uint64_t, int>>(), "");

/// clear() of a dense storage whose index is much larger than its elements removes them from the index one by one
/// (see hash_details::TestAccess::ClearsByElement), otherwise zeroes the index, never calling the hash function.
template <class MapType>
void CheckClearOfFewElements() {
  using Key = typename MapType::key_type;
  using Hash = typename MapType::hasher;
  MapType m;
  for (std::uint64_t k = 0; k < 100000; ++k) {
    m[ClearKey<Key>(k)] = k;
  }
  const auto nbBuckets = m.bucket_count();
  for (std::uint64_t k = 10; k < 100000; ++k) {
    ASSERT_EQ(m.erase(ClearKey<Key>(k)), 1U);
  }
  if constexpr (CountsCalls<Hash>::value) {
    Hash::NbCalls() = 0;
  }
  m.clear();
  if constexpr (CountsCalls<Hash>::value) {
    EXPECT_EQ(Hash::NbCalls(), 0);
  }
  EXPECT_EQ(m.bucket_count(), nbBuckets);
  EXPECT_TRUE(m.begin() == m.end());
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  EXPECT_TRUE(hash_details::TestAccess::EmptyIsReset(m));
  for (std::uint64_t k = 0; k < 20; ++k) {
    EXPECT_FALSE(m.contains(ClearKey<Key>(k)));
  }
  // reused for a few elements at a time
  for (std::uint64_t round = 0; round < 3; ++round) {
    for (std::uint64_t k = 0; k < 100; ++k) {
      m[ClearKey<Key>(k * 7U + round)] = k;
    }
    EXPECT_EQ(m.size(), 100U);
    CheckLookups(m);
    m.clear();
    EXPECT_TRUE(hash_details::TestAccess::EmptyIsReset(m));
    EXPECT_FALSE(m.contains(ClearKey<Key>(7U + round)));
  }
  EXPECT_EQ(m.bucket_count(), nbBuckets);
}

/// FNV-1a of the characters, compiled with the tests: AddressSanitizer reports its reads of released memory, unlike
/// those of std::hash<std::string_view> with libstdc++ (in its shared library, not instrumented). Counts its calls.
struct InstrumentedViewHash {
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }

  std::size_t operator()(std::string_view s) const noexcept {
    ++NbCalls();
    std::uint64_t h = 14695981039346656037ULL;
    for (const char c : s) {
      h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    return static_cast<std::size_t>(h);
  }
};

/// Equality of the characters, compared by a loop compiled with the tests (see InstrumentedViewHash). Counts its calls.
struct InstrumentedViewEqual {
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }

  bool operator()(std::string_view lhs, std::string_view rhs) const noexcept {
    ++NbCalls();
    if (lhs.size() != rhs.size()) {
      return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
      if (lhs[i] != rhs[i]) {
        return false;
      }
    }
    return true;
  }
};

template <class TableType>
void CheckClearDoesNotReadDanglingViews(bool eraseRange) {
  TableType m;
  m.reserve(10000);
  const auto nbBuckets = m.bucket_count();
  for (int round = 0; round < 3; ++round) {
    {
      const std::string key = "key" + std::to_string(round) + std::string(100, 'x');
      if constexpr (IsHashMap<TableType>::value) {
        m[key] = round;
      } else {
        m.insert(key);
      }
    }
    if (eraseRange) {
      EXPECT_EQ(m.erase(m.begin(), m.end()), m.end());
    } else {
      m.clear();
    }
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), nbBuckets);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    m.clear();  // already empty with a large index: no-op
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), nbBuckets);
    if constexpr (IsHashMap<TableType>::value) {
      m["a"] = 1;
      EXPECT_EQ(m.at("a"), 1);
    } else {
      m.insert("a");
      EXPECT_TRUE(m.contains("a"));
    }
    EXPECT_EQ(m.size(), 1U);
    m.clear();
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  }
}

template <class TableType>
void CheckClearDoesNotHashViewKeys() {
  using Hash = typename TableType::hasher;
  TableType m;
  m.reserve(10000);
  const auto nbBuckets = m.bucket_count();
  std::vector<std::string> keys;
  keys.reserve(10);
  for (int i = 0; i < 10; ++i) {
    keys.push_back("key" + std::to_string(i));
  }
  const auto insertAll = [&keys](TableType& t) {
    for (const std::string& key : keys) {
      if constexpr (IsHashMap<TableType>::value) {
        t[key] = 0;
      } else {
        t.insert(key);
      }
    }
  };
  for (bool eraseRange : {false, true}) {
    insertAll(m);
    Hash::NbCalls() = 0;
    if (eraseRange) {
      EXPECT_EQ(m.erase(m.begin(), m.end()), m.end());
    } else {
      m.clear();
    }
    EXPECT_EQ(Hash::NbCalls(), 0);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), nbBuckets);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  }
  {
    TableType destroyed;
    destroyed.reserve(10000);
    insertAll(destroyed);
    Hash::NbCalls() = 0;
  }
  EXPECT_EQ(Hash::NbCalls(), 0);  // nor the destruction
}

/// Stateful hash of integral or enumeration handles into a pool of strings (an arena released between requests),
/// counting its calls. Once the pool is released, it returns the hashes saved when the strings were pooled: a call by
/// clear() then fails the count, rather than reading released memory.
template <class Key>
struct PoolIndexHash {
  const std::vector<std::string>* pool = nullptr;
  const std::vector<std::size_t>* savedHashes = nullptr;
  int* nbCalls = nullptr;

  std::size_t operator()(Key k) const {
    ++(*nbCalls);
    const auto i = static_cast<std::size_t>(k);
    return i < pool->size() ? std::hash<std::string>()((*pool)[i]) : (*savedHashes)[i];
  }
};

/// PoolIndexHash without data members: its pool is global, like the pool of interned strings of the keys.
template <class Key>
struct GlobalPoolIndexHash {
  static PoolIndexHash<Key>& Pool() {
    static PoolIndexHash<Key> pool;
    return pool;
  }

  std::size_t operator()(Key k) const { return Pool()(k); }
};

template <class MapType>
void CheckClearDoesNotCallStatefulHash() {
  using Key = typename MapType::key_type;
  using Hash = typename MapType::hasher;
  int nbCalls = 0;
  std::vector<std::string> pool;
  std::vector<std::size_t> savedHashes;
  const PoolIndexHash<Key> poolHash{&pool, &savedHashes, &nbCalls};
  Hash hash;
  if constexpr (std::is_same<Hash, PoolIndexHash<Key>>::value) {
    hash = poolHash;
  } else {
    Hash::Pool() = poolHash;
  }
  MapType m(0, hash);
  m.reserve(10000);
  const auto nbBuckets = m.bucket_count();
  for (bool eraseRange : {false, true}) {
    pool.clear();
    savedHashes.clear();
    for (std::size_t i = 0; i < 10; ++i) {
      pool.push_back("entry" + std::to_string(i) + std::string(100, 'y'));
      savedHashes.push_back(std::hash<std::string>()(pool.back()));
      m[static_cast<Key>(i)] = static_cast<int>(i);
    }
    std::vector<std::string>().swap(pool);  // released before the table is cleared
    nbCalls = 0;
    if (eraseRange) {
      EXPECT_EQ(m.erase(m.begin(), m.end()), m.end());
    } else {
      m.clear();
    }
    EXPECT_EQ(nbCalls, 0);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.bucket_count(), nbBuckets);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    pool.push_back("after");
    m[static_cast<Key>(0)] = 42;
    EXPECT_EQ(m.at(static_cast<Key>(0)), 42);
    CheckLookups(m);
    m.clear();
  }
}

/// A table of 'n' elements whose std::string_view keys view strings released when it is returned.
template <class TableType>
TableType DanglingViewsTable(int n) {
  std::vector<std::string> owner;
  owner.reserve(static_cast<std::size_t>(n));
  TableType t;
  for (int i = 0; i < n; ++i) {
    owner.push_back("key" + std::to_string(i) + std::string(100, 'z'));
    if constexpr (IsHashMap<TableType>::value) {
      t[owner.back()] = i;
    } else {
      t.insert(owner.back());
    }
  }
  return t;
}

/// The destruction, the moves and swaps (equal allocators), the copies of a table without holes and the assignments
/// over a table neither hash nor compare its keys: tables of 'n' elements whose std::string_view keys view released
/// memory (AddressSanitizer reports a read, the counts fail without it).
template <class TableType>
void CheckNoReadsOfDanglingViews(int n) {
  const auto noCalls = [](const char* operation, auto&& op) {
    InstrumentedViewHash::NbCalls() = 0;
    InstrumentedViewEqual::NbCalls() = 0;
    op();
    EXPECT_EQ(InstrumentedViewHash::NbCalls(), 0) << operation;
    EXPECT_EQ(InstrumentedViewEqual::NbCalls(), 0) << operation;
  };
  {
    std::optional<TableType> t(DanglingViewsTable<TableType>(n));
    noCalls("destruction", [&] { t.reset(); });
  }
  {
    TableType t = DanglingViewsTable<TableType>(n);
    noCalls("move construction", [&] { const TableType moved(std::move(t)); });
  }
  {
    TableType t = DanglingViewsTable<TableType>(n);
    TableType u = DanglingViewsTable<TableType>(n / 2 + 1);
    noCalls("move assignment", [&] { u = std::move(t); });
    noCalls("move assignment of an empty table", [&] { u = TableType(); });
  }
  {
    TableType t = DanglingViewsTable<TableType>(n);
    TableType u = DanglingViewsTable<TableType>(n / 2 + 1);
    noCalls("swaps", [&] {
      swap(t, u);
      t.swap(u);
    });
  }
  {
    TableType t = DanglingViewsTable<TableType>(n);
    TableType u = DanglingViewsTable<TableType>(n / 2 + 1);
    noCalls("copy and copy assignment", [&] {
      const TableType copy(t);
      u = copy;
      t = copy;
    });
    EXPECT_EQ(t.size(), static_cast<std::size_t>(n));
    EXPECT_EQ(u.size(), static_cast<std::size_t>(n));
    noCalls("clear", [&] {
      t.clear();
      u.erase(u.begin(), u.end());
    });
  }
}

/// Hash of the keys of the tests (indexes in Hashes()) used as is by the tables (see hash_details::HashUsedAsIs): the
/// tests choose the home groups (low bits) and the fingerprints (high byte), and change the hash of a stored key.
struct ChangingHash : hash_details::HashUsedAsIs {
  static std::array<std::uint64_t, 64>& Hashes() {
    static std::array<std::uint64_t, 64> hashes{};
    return hashes;
  }

  std::uint64_t operator()(std::uint64_t k) const noexcept { return Hashes()[static_cast<std::size_t>(k)]; }
};

}  // namespace

// Keys viewing released memory, or a hash function reading a released pool, through its data members or a global:
// clear() and erase(begin(), end()) never call the hash function (std::unordered_map::clear() neither, with libc++ and
// libstdc++ up to GCC 16). The counting tests come first: they fail cleanly, while hashing a dangling view may loop
// forever on its wrong hash (an assert in debug builds).
TEST(HashTableTest, ClearDoesNotHashViewKeys) {
  CheckClearDoesNotHashViewKeys<HashMap<std::string_view, int, CountingHash<std::string_view>>>();
  CheckClearDoesNotHashViewKeys<SmallHashMap<std::string_view, int, 4, CountingHash<std::string_view>>>();
  CheckClearDoesNotHashViewKeys<HashSet<std::string_view, CountingHash<std::string_view>>>();
  CheckClearDoesNotHashViewKeys<FlatHashMap<std::string_view, int, CountingHash<std::string_view>>>();
}

TEST(HashTableTest, ClearDoesNotCallStatefulHash) {
  CheckClearDoesNotCallStatefulHash<HashMap<std::uint32_t, int, PoolIndexHash<std::uint32_t>>>();
  CheckClearDoesNotCallStatefulHash<SmallHashMap<std::uint32_t, int, 4, PoolIndexHash<std::uint32_t>>>();
  CheckClearDoesNotCallStatefulHash<HashMap<ClearEnumKey, int, PoolIndexHash<ClearEnumKey>>>();
  CheckClearDoesNotCallStatefulHash<HashMap<std::uint32_t, int, GlobalPoolIndexHash<std::uint32_t>>>();
  CheckClearDoesNotCallStatefulHash<SmallHashMap<std::uint32_t, int, 4, GlobalPoolIndexHash<std::uint32_t>>>();
  CheckClearDoesNotCallStatefulHash<HashMap<ClearEnumKey, int, GlobalPoolIndexHash<ClearEnumKey>>>();
}

TEST(HashTableTest, ClearDoesNotReadDanglingViews) {
  for (bool eraseRange : {false, true}) {
    CheckClearDoesNotReadDanglingViews<HashMap<std::string_view, int, InstrumentedViewHash>>(eraseRange);
    CheckClearDoesNotReadDanglingViews<SmallHashMap<std::string_view, int, 4, InstrumentedViewHash>>(eraseRange);
    CheckClearDoesNotReadDanglingViews<HashSet<std::string_view, InstrumentedViewHash>>(eraseRange);
  }
}

TEST(HashTableTest, NoReadsOfDanglingViews) {
  for (int n : {3, 10, 200}) {
    CheckNoReadsOfDanglingViews<HashMap<std::string_view, int, InstrumentedViewHash, InstrumentedViewEqual>>(n);
    CheckNoReadsOfDanglingViews<SmallHashMap<std::string_view, int, 4, InstrumentedViewHash, InstrumentedViewEqual>>(n);
    CheckNoReadsOfDanglingViews<HashSet<std::string_view, InstrumentedViewHash, InstrumentedViewEqual>>(n);
    CheckNoReadsOfDanglingViews<SmallHashSet<std::string_view, 4, InstrumentedViewHash, InstrumentedViewEqual>>(n);
    CheckNoReadsOfDanglingViews<FlatHashMap<std::string_view, int, InstrumentedViewHash, InstrumentedViewEqual>>(n);
  }
}

#ifndef NDEBUG
// The erasures through iterators find the element in the index by the hash of its key, which must not have changed
// since its insertion (see docs/compatibility.md): debug builds assert, where the dense storage would loop forever and
// the flat storage decrement the overflow counters of other groups, then miss present keys.
TEST(HashTableTest, ErasureOfKeyWhoseHashChangedAsserts) {
  auto& hashes = ChangingHash::Hashes();
  // 12 keys filling their home group 0, key 12 overflowing to group 1, keys 13 and 14 at home in groups 5 and 1: their
  // fingerprints are of the class of the one of key 12
  for (std::size_t k = 0; k < 12; ++k) {
    hashes[k] = (std::uint64_t{0x40} + k) << 56U;
  }
  hashes[12] = std::uint64_t{0x21} << 56U;
  hashes[13] = (std::uint64_t{0x31} << 56U) | 5U;
  hashes[14] = (std::uint64_t{0x39} << 56U) | 1U;
  FlatHashMap<std::uint64_t, int, ChangingHash> flat;
  flat.reserve(100);
  ASSERT_EQ(flat.bucket_count(), 16U * 12U);
  HashMap<std::uint64_t, int, ChangingHash> dense;
  for (std::uint64_t k = 0; k < 15; ++k) {
    flat[k] = static_cast<int>(k);
    dense[k] = static_cast<int>(k);
  }
  // another fingerprint, home group 0: the flat erasure would only decrement the counter of group 0, the dense one
  // would not find the element
  const auto flatIt14 = flat.find(14);
  const auto denseIt14 = dense.find(14);
  hashes[14] = std::uint64_t{0x3A} << 56U;
  EXPECT_DEATH(flat.erase(flatIt14), "did the hash of the key change");
  EXPECT_DEATH(dense.erase(denseIt14), "did the hash of the key change");
  EXPECT_DEATH(static_cast<void>(dense.extract(denseIt14)), "did the hash of the key change");
  // another fingerprint, the same home group: the flat erasures would only empty the slot, as for an element at home
  hashes[14] = (std::uint64_t{0x3A} << 56U) | 1U;
  EXPECT_DEATH(flat.erase(flatIt14), "did the hash of the key change");
  EXPECT_DEATH(erase_if(flat, [](const auto& e) { return e.first == 14U; }), "did the hash of the key change");
  EXPECT_DEATH(flat.erase(flatIt14, std::next(flatIt14)), "did the hash of the key change");
  hashes[14] = (std::uint64_t{0x39} << 56U) | 1U;
  // the same fingerprint, home group 0: the flat erasure walks to group 1, whose counter is zero
  const auto flatIt13 = flat.find(13);
  hashes[13] = std::uint64_t{0x31} << 56U;
  EXPECT_DEATH(flat.erase(flatIt13), "did the hash of the key change");
  EXPECT_DEATH(erase_if(flat, [](const auto& e) { return e.first == 13U; }), "did the hash of the key change");
  hashes[13] = (std::uint64_t{0x31} << 56U) | 5U;
  for (std::uint64_t k = 12; k < 15; ++k) {
    EXPECT_EQ(flat.erase(k), 1U);
    EXPECT_EQ(dense.erase(k), 1U);
  }
  EXPECT_TRUE(hash_details::TestAccess::CountersMatch(flat));
  CheckLookups(flat);
  CheckLookups(dense);
}
#endif

namespace {

/// Hash function throwing HashException on the 'ThrowOnCall()'-th call (0-based; never if negative). Returns a constant
/// when 'kConstant' is true, to also saturate overflow counters.
template <bool kConstant = false>
struct ThrowingOnNthCallHash {
  static int& ThrowOnCall() {
    static int call = -1;
    return call;
  }
  static int& NbCalls() {
    static int nb = 0;
    return nb;
  }

  std::size_t operator()(int k) const {
    if (NbCalls()++ == ThrowOnCall()) {
      throw HashException();
    }
    return kConstant ? std::size_t{0} : std::hash<int>()(k);
  }
};

/// clear() of a sparse index never calls its hash function, which throws at its first call here (out of the noexcept
/// clear(), it would terminate): the elements are destroyed and the index zeroed, the saturated overflow counters of a
/// constant hash too.
template <class MapType, bool kLeaveHoles>
void CheckClearDoesNotCallThrowingHash() {
  using Hash = typename MapType::hasher;
  using Mapped = typename MapType::mapped_type;
  auto m = std::make_unique<MapType>();
  Hash::ThrowOnCall() = -1;
  m->reserve(147456);  // 16384 groups: 40 elements is well below the 1/16 groups threshold
  const auto nbBuckets = m->bucket_count();
#ifdef AMC_NONSTD_FEATURES
  const auto fullCapacity = m->capacity();
#endif
  for (int round = 0; round < 3; ++round) {
    Hash::ThrowOnCall() = -1;
    if constexpr (kLeaveHoles) {
      for (int k = 0; k < 80; ++k) {
        m->emplace(k, Mapped(k));
      }
      // leave holes before and between the 40 remaining elements (first > 0 and non-contiguous alive positions)
      for (int k = 0; k < 80; k += 2) {
        ASSERT_EQ(m->erase(k), 1U);
      }
    } else {
      for (int k = 0; k < 40; ++k) {
        m->emplace(k, Mapped(k));
      }
    }
    ASSERT_EQ(m->size(), 40U);
    Hash::NbCalls() = 0;
    Hash::ThrowOnCall() = 0;
    m->clear();
    Hash::ThrowOnCall() = -1;
    EXPECT_EQ(Hash::NbCalls(), 0);
    EXPECT_TRUE(m->empty());
    EXPECT_EQ(m->size(), 0U);
    EXPECT_TRUE(m->begin() == m->end());
    EXPECT_EQ(m->bucket_count(), nbBuckets);
#ifdef AMC_NONSTD_FEATURES
    EXPECT_EQ(m->capacity(), fullCapacity);
#endif
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*m));
    EXPECT_TRUE(hash_details::TestAccess::EmptyIsReset(*m));
    if constexpr (std::is_same<Mapped, ThrowingMoveType>::value) {
      EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
    }
    for (int k = 0; k < 80; ++k) {
      EXPECT_FALSE(m->contains(k));
    }
    for (int k = 0; k < 40; ++k) {
      m->emplace(k * 3, Mapped(k));
    }
    EXPECT_EQ(m->size(), 40U);
    CheckLookups(*m);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*m));
    m->clear();
  }
}

}  // namespace

TEST(HashTableTest, ClearOfFewElementsInLargeIndex) {
  // removed from the index one by one
  CheckClearOfFewElements<HashMap<std::uint64_t, std::uint64_t>>();
  CheckClearOfFewElements<SmallHashMap<std::uint64_t, std::uint64_t, 4>>();
  CheckClearOfFewElements<HashMap<std::string, std::uint64_t, CountingHash<std::string>>>();
  // hash functions of the user, without data members (they count their calls in a global), std::hash of an enumeration
  // specialized by the program too: the index is zeroed
  CheckClearOfFewElements<HashMap<std::uint64_t, std::uint64_t, NothrowCountingHash<std::uint64_t>>>();
  CheckClearOfFewElements<SmallHashMap<std::uint64_t, std::uint64_t, 4, CountingHash<std::uint64_t>>>();
  CheckClearOfFewElements<HashMap<ClearEnumKey, std::uint64_t, NothrowCountingHash<ClearEnumKey>>>();
  CheckClearOfFewElements<HashMap<ClearEnumKey, std::uint64_t>>();
}

TEST(HashTableTest, ClearOfFewElementsDoesNotCallThrowingHash) {
  CheckClearDoesNotCallThrowingHash<HashMap<int, int, ThrowingOnNthCallHash<false>>, true>();
  CheckClearDoesNotCallThrowingHash<HashMap<int, ThrowingMoveType, ThrowingOnNthCallHash<false>>, true>();
  CheckClearDoesNotCallThrowingHash<SmallHashMap<int, ThrowingMoveType, 4, ThrowingOnNthCallHash<false>>, true>();
  CheckClearDoesNotCallThrowingHash<HashMap<int, ThrowingMoveType, ThrowingOnNthCallHash<true>>, false>();
}

namespace {
template <class SetType>
void CheckSparseHoleSkippingSet(int nbInsert, int keepModulo) {
  SetType s;
  std::set<int> ref;
  std::mt19937 rng(42 + static_cast<unsigned>(keepModulo));
  for (int i = 0; i < nbInsert; ++i) {
    s.insert(static_cast<typename SetType::key_type>(i));
    ref.insert(i);
  }
  for (int i = 0; i < nbInsert; ++i) {
    if (static_cast<int>(rng() % static_cast<unsigned>(keepModulo)) != 0) {
      ASSERT_EQ(s.erase(static_cast<typename SetType::key_type>(i)), 1U);
      ref.erase(i);
    }
  }
  std::set<int> seen;
  for (auto k : s) {
    seen.insert(static_cast<int>(k));
  }
  EXPECT_EQ(seen, ref);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(s));

  // erase(begin()) across all holes
  while (!s.empty()) {
    const int k = static_cast<int>(*s.begin());
    EXPECT_EQ(ref.erase(k), 1U);
    s.erase(s.begin());
  }
  EXPECT_TRUE(ref.empty());
  EXPECT_TRUE(s.begin() == s.end());
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(s));
}

template <class MapType>
void CheckEndByteEveryModulo8() {
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  // _end from 1 to 25 (every residue mod 8, across multiple 8-byte words)
  for (int endPos = 1; endPos <= 25; ++endPos) {
    for (int keptPos : {0, endPos / 2, endPos - 1}) {
      MapType m;
      for (int i = 0; i < endPos; ++i) {
        m.emplace(static_cast<K>(i), static_cast<V>(i));
      }
      for (int i = 0; i < endPos; ++i) {
        if (i != keptPos) {
          ASSERT_EQ(m.erase(static_cast<K>(i)), 1U);
        }
      }
      ASSERT_EQ(m.size(), 1U);
      auto it = m.begin();
      ASSERT_NE(it, m.end());
      EXPECT_EQ(it->first, static_cast<K>(keptPos));
      ++it;
      EXPECT_EQ(it, m.end());
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
      m.erase(m.begin());
      EXPECT_TRUE(m.empty());
      EXPECT_EQ(m.begin(), m.end());
    }
  }
}

template <std::uintmax_t N>
void CheckSmallInlineHoleSkipping() {
  using MapType = SmallHashMap<int, int, N>;
  // erase every subset of positions in small inline storage, including holes up to kEndByte
  for (int count = 1; count <= static_cast<int>(N); ++count) {
    for (int firstKept = 0; firstKept < count; ++firstKept) {
      MapType m;
      for (int i = 0; i < count; ++i) {
        m.emplace(i, i * 10);
      }
      ASSERT_EQ(m.bucket_count(), 0U);
      std::vector<int> expected;
      for (int i = 0; i < count; ++i) {
        if (i < firstKept || (i > firstKept && i < count - 1)) {
          ASSERT_EQ(m.erase(i), 1U);
        } else {
          expected.push_back(i);
        }
      }
      std::vector<int> actual;
      for (const auto& kv : m) {
        actual.push_back(kv.first);
      }
      EXPECT_EQ(actual, expected);
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
      while (!m.empty()) {
        m.erase(m.begin());
      }
      EXPECT_EQ(m.begin(), m.end());
    }
  }
}
}  // namespace

// Dense hole skipping by 8-byte-aligned words (SkipHoles): very sparse tables (90 %, 99 %, 99.9 % erased), alignof < 8
// slots (uint8_t, uint32_t), kEndByte at every position mod 8, and SmallHashMap inline storages for N = 1..9.
TEST(HashTableTest, SparseDenseHoleSkipping) {
  // 90 %, 99 %, 99.9 % erasures (including alignof(SlotT) == 4 and alignof(SlotT) == 8)
  for (int keepMod : {10, 100, 1000}) {
    CheckSparseHoleSkippingSet<HashSet<std::uint32_t>>(20000, keepMod);
    CheckSparseHoleSkippingSet<HashSet<std::uint64_t>>(20000, keepMod);
  }
  // alignof(SlotT) == 1 (1-byte slots: tests AliveOf rounding up and not touching poisoned slots before alive)
  CheckSparseHoleSkippingSet<HashSet<std::uint8_t>>(200, 10);

  // kEndByte at every position mod 8
  CheckEndByteEveryModulo8<HashMap<std::uint32_t, std::uint32_t>>();
  CheckEndByteEveryModulo8<HashMap<std::uint64_t, std::uint64_t>>();
  CheckEndByteEveryModulo8<HashMap<std::uint8_t, std::uint8_t>>();

  // SmallHashMap inline for N = 1..9 (crossing the 8-byte boundary of kAliveSize)
  CheckSmallInlineHoleSkipping<1>();
  CheckSmallInlineHoleSkipping<2>();
  CheckSmallInlineHoleSkipping<3>();
  CheckSmallInlineHoleSkipping<4>();
  CheckSmallInlineHoleSkipping<5>();
  CheckSmallInlineHoleSkipping<6>();
  CheckSmallInlineHoleSkipping<7>();
  CheckSmallInlineHoleSkipping<8>();
  CheckSmallInlineHoleSkipping<9>();
}

#ifdef AMC_NONSTD_FEATURES
// Saturated counters lose decrements while clear() removes the elements one by one (stored hashes), or when erasures
// empty the table: clear() zeroes the index after all and restores the growth threshold.
TEST(HashTableTest, ClearWithSaturatedCounters) {
  const auto check = [](auto& m, auto key) {
    m.reserve(147456);  // 16384 groups, and as many positions in the array as the index holds
    const auto capacity = m.capacity();
    for (std::uint64_t k = 0; k < 40; ++k) {
      m[key(k)] = k;
    }
    m.clear();
    EXPECT_EQ(m.capacity(), capacity);
    EXPECT_TRUE(hash_details::TestAccess::EmptyIsReset(m));
    for (std::uint64_t k = 0; k < 40; ++k) {
      EXPECT_FALSE(m.contains(key(k)));
    }
    for (std::uint64_t k = 0; k < 40; ++k) {
      m[key(k)] = k;
    }
    CheckLookups(m);
    // Erase all elements one by one so the table is already empty with lost decrements: clear() must still restore it.
    for (std::uint64_t k = 0; k < 40; ++k) {
      ASSERT_EQ(m.erase(key(k)), 1U);
    }
    EXPECT_TRUE(m.empty());
    EXPECT_LT(m.capacity(), capacity);
    m.clear();
    EXPECT_EQ(m.capacity(), capacity);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    EXPECT_TRUE(hash_details::TestAccess::EmptyIsReset(m));
    for (std::uint64_t k = 0; k < 40; ++k) {
      m[key(k)] = k;
    }
    CheckLookups(m);
  };
  const auto integer = [](std::uint64_t k) { return k; };
  const auto string = [](std::uint64_t k) { return Make<std::string>(static_cast<int>(k)); };
  static_assert(hash_details::TestAccess::ClearsByElement<HashMap<std::string, std::uint64_t, ConstantStringHash>>(),
                "removed one by one");
  HashMap<std::string, std::uint64_t, ConstantStringHash> stored;
  check(stored, string);
  HashMap<std::uint64_t, std::uint64_t, ConstantHash> dense;
  check(dense, integer);
  FlatHashMap<std::uint64_t, std::uint64_t, ConstantHash> flat;
  check(flat, integer);
}
#endif

// erase and extract of a key 0 are not ambiguous with the overloads taking an iterator
TEST(HashTableTest, EraseAndExtractOfZero) {
  HashSet<uint32_t> s{0, 1};
  EXPECT_EQ(s.erase(0), 1U);
  EXPECT_FALSE(s.extract(1).empty());
  EXPECT_TRUE(s.extract(0).empty());
  HashMap<uint32_t, int> m{{0, 0}};
  EXPECT_FALSE(m.extract(0).empty());
  EXPECT_EQ(m.erase(0), 0U);
  SmallHashSet<uint16_t, 4> small{0};
  EXPECT_EQ(small.erase(0), 1U);
}

namespace {
/// Counts its copies and moves. Its move may throw: a node handle holding it copies it when the node moves.
struct CopiesCounter {
  explicit CopiesCounter(int v) noexcept : value(v) {}
  CopiesCounter(const CopiesCounter& o) noexcept : value(o.value) { ++NbCopies(); }
  CopiesCounter(CopiesCounter&& o) noexcept(false) : value(o.value) { ++NbCopies(); }
  CopiesCounter& operator=(const CopiesCounter&) = delete;
  CopiesCounter& operator=(CopiesCounter&&) = delete;
  ~CopiesCounter() = default;

  bool operator==(const CopiesCounter& o) const noexcept { return value == o.value; }

  static int& NbCopies() noexcept {
    static int nbCopies = 0;
    return nbCopies;
  }

  int value;
};

struct CopiesCounterHash {
  std::size_t operator()(const CopiesCounter& c) const noexcept { return std::hash<int>()(c.value); }
};

template <class MapType>
void CheckExtractCopiesOnce() {
  MapType m;
  for (int i = 0; i < 3; ++i) {
    m.try_emplace(Make<std::string>(i), i);
  }
  CopiesCounter::NbCopies() = 0;
  auto byKey = m.extract(Make<std::string>(0));
  EXPECT_EQ(CopiesCounter::NbCopies(), 1);
  const std::string key1 = Make<std::string>(1);
  auto byView = m.extract(std::string_view(key1));
  EXPECT_EQ(CopiesCounter::NbCopies(), 2);
  auto byIterator = m.extract(m.begin());
  EXPECT_EQ(CopiesCounter::NbCopies(), 3);
  EXPECT_TRUE(m.extract(std::string_view("absent")).empty());
  EXPECT_EQ(CopiesCounter::NbCopies(), 3);
  EXPECT_EQ(byKey.mapped().value + byView.mapped().value + byIterator.mapped().value, 3);
}
}  // namespace

// extract builds the node handle in the object it returns. Moving a node handle copies an element whose move may
// throw, after the element left the table: the element would be lost if that copy threw (e.g. if a compiler moves the
// node out of a conditional operator).
TEST(HashTableTest, ExtractCopiesTheElementOnce) {
  CheckExtractCopiesOnce<HashMap<std::string, CopiesCounter, TransparentStringHash, std::equal_to<>>>();
  CheckExtractCopiesOnce<SmallHashMap<std::string, CopiesCounter, 4, TransparentStringHash, std::equal_to<>>>();
  HashSet<CopiesCounter, CopiesCounterHash> s{CopiesCounter(1), CopiesCounter(2)};
  CopiesCounter::NbCopies() = 0;
  auto node = s.extract(CopiesCounter(1));
  EXPECT_EQ(CopiesCounter::NbCopies(), 1);
  node = s.extract(s.begin());
  EXPECT_EQ(CopiesCounter::NbCopies(), 3);  // into the node, then by the move assignment of the node
}

// Range erasures in a large dense index (the hashes taken ahead, with holes, prefix, middle and suffix, stored and
// computed hashes, SmallHashMap): the holes are stacked in the order of the positions, as by a loop of erase(it), which
// the next insertions show (DenseOrderModel). Flat storage: the boundaries of the ranges (leading empty groups, a
// single group, a suffix ending at end() with or without earlier elements in its first group or in earlier groups).
TEST(HashTableTest, EraseRangeLargeIndexAndFlatBoundaries) {
  auto checkDenseLarge = [](auto& m, auto makeKey) {
    m.rehash(65536U * 12U);
    ASSERT_GE(m.bucket_count(), 65536U * 12U);
    DenseOrderModel model;
    for (int i = 0; i < 200; ++i) {
      m.emplace(makeKey(i), i);
      model.Insert(i);
    }
    // holes inside the erased ranges
    for (int i = 5; i < 180; i += 7) {
      ASSERT_EQ(m.erase(makeKey(i)), 1U);
      model.Erase(i);
    }
    const auto eraseRange = [&m, &model](auto first, auto last) {
      for (auto it = first; it != last; ++it) {
        model.Erase(it->second);
      }
      return m.erase(first, last);
    };
    const auto check = [&m, &model] {
      EXPECT_EQ(KeysInOrder(m), model.Order());
      CheckLookups(m);
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    };
    // prefix range (updates the first position, longer than the look-ahead)
    const auto afterPrefix = eraseRange(m.cbegin(), std::next(m.cbegin(), 60));
    EXPECT_TRUE(afterPrefix == m.begin());
    check();

    // middle range (also longer than the look-ahead)
    const auto midFirst = std::next(m.cbegin(), 10);
    const auto midLast = std::next(midFirst, 50);
    const auto afterMid = eraseRange(midFirst, midLast);
    EXPECT_TRUE(afterMid == midLast);
    EXPECT_EQ(std::distance(m.begin(), afterMid), 10);
    check();

    // suffix range ending with a hole (198 is a hole, 199 moves _end back to 199): the look-ahead loop skips the
    // trailing hole up to the end
    ASSERT_EQ(m.erase(makeKey(198)), 1U);
    model.Erase(198);
    ASSERT_EQ(m.erase(makeKey(199)), 1U);
    model.Erase(199);
    EXPECT_TRUE(eraseRange(std::next(m.cbegin(), 10), m.cend()) == m.end());
    check();

    // the next insertions take the last holes left first, then go after the end
    for (int i = 1000; i < 1100; ++i) {
      m.emplace(makeKey(i), i);
      model.Insert(i);
    }
    check();

    // suffix range ending with an alive last position (longer than the look-ahead): moves _end back instead of leaving
    // it as the first hole
    ASSERT_EQ(m.erase(makeKey(1000)), 1U);
    model.Erase(1000);
    EXPECT_TRUE(eraseRange(std::next(m.cbegin(), static_cast<std::ptrdiff_t>(m.size()) - 40), m.cend()) == m.end());
    check();
    m.emplace(makeKey(2000), 2000);
    model.Insert(2000);
    check();

    // the full range is cleared: the table forgets its holes
    EXPECT_TRUE(m.erase(m.cbegin(), m.cend()) == m.end());
    model.Clear();
    EXPECT_TRUE(m.empty());
    for (int i = 0; i < 20; ++i) {
      m.emplace(makeKey(i), i);
      model.Insert(i);
    }
    check();
  };

  HashMap<std::uint64_t, int> denseInts;
  checkDenseLarge(denseInts, [](int i) { return static_cast<std::uint64_t>(i); });
  HashMap<std::string, int> denseStrings;
  checkDenseLarge(denseStrings, [](int i) { return Make<std::string>(i); });
  SmallHashMap<std::uint64_t, int, 4> smallInts;
  checkDenseLarge(smallInts, [](int i) { return static_cast<std::uint64_t>(i); });

  // Flat storage, with the home groups and the lanes of the keys chosen by IdentityHash (their block is the first one):
  // group 0 empty, group 1 full (12 of the 15 keys of home group 1, the 3 other ones in group 2), 2 elements in group 3
  FlatHashMap<std::uint64_t, int, IdentityHash> flat;
  flat.rehash(4U * 12U);
  for (int i = 0; i < 15; ++i) {
    flat.emplace((static_cast<std::uint64_t>(i + 1) << 56U) | 1U, i);
  }
  flat.emplace((std::uint64_t{1} << 56U) | 3U, 100);
  flat.emplace((std::uint64_t{2} << 56U) | 3U, 101);
  // range inside group 1
  const auto it1 = std::next(flat.cbegin(), 2);
  const auto it2 = std::next(flat.cbegin(), 5);
  EXPECT_TRUE(flat.erase(it1, it2) == it2);
  EXPECT_EQ(flat.size(), 14U);
  CheckLookups(flat);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(flat));
  // suffix starting in group 1, after other elements of the group: the 3 elements of group 2 leave the overflow
  // counters of their home group
  EXPECT_TRUE(flat.erase(std::next(flat.cbegin(), 8), flat.cend()) == flat.end());
  EXPECT_EQ(flat.size(), 8U);
  CheckLookups(flat);
  EXPECT_TRUE(hash_details::TestAccess::CountersMatch(flat));
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(flat));
  // suffix starting at lane 0 of group 3, after the elements of group 1
  flat.emplace((std::uint64_t{3} << 56U) | 3U, 102);
  flat.emplace((std::uint64_t{4} << 56U) | 3U, 103);
  EXPECT_TRUE(flat.erase(std::next(flat.cbegin(), 8), flat.cend()) == flat.end());
  EXPECT_EQ(flat.size(), 8U);
  CheckLookups(flat);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(flat));
  // full range, after the empty group 0: cleared
  EXPECT_TRUE(flat.erase(flat.cbegin(), flat.cend()) == flat.end());
  EXPECT_TRUE(flat.empty());
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(flat));
}

// Current behavior with an iterator which an insertion invalidated, not a guarantee (any insertion invalidates the
// iterators of the flat storage, see the deviations from the standard in docs/compatibility.md): the range of
// erase(first, last) holds the elements between the slots of 'first' and 'last' in the index, also the ones inserted
// since 'first' was obtained by an iteration, which its increment may skip (it knows the lanes of its group which were
// occupied, see IteratorLanes), and the table stays consistent. Flat storage, with the home groups and the lanes of the
// keys chosen by IdentityHash (their block is the first one): lanes 0, 1, 2 and 11 of group 1, then lane 0 of group 3,
// and an element inserted in lane 3 of group 1 once 'first' points to lane 2.
TEST(HashTableTest, FlatRangeErasureIncludesTheElementsInsertedSince) {
  using MapType = FlatHashMap<std::uint64_t, int, IdentityHash>;
  const auto keyOf = [](int i, std::uint64_t homeGroup) { return (static_cast<std::uint64_t>(i) << 56U) | homeGroup; };
  const auto build = [keyOf](MapType& m) {
    m.rehash(4U * 12U);
    m.reserve(20);  // no storage move by the invalidation checks of AddressSanitizer
    for (int i = 0; i < 12; ++i) {
      m.emplace(keyOf(i + 1, 1), i);  // lane i of group 1
    }
    for (int i = 3; i <= 10; ++i) {
      EXPECT_EQ(m.erase(keyOf(i + 1, 1)), 1U);
    }
    m.emplace(keyOf(1, 3), 100);  // lane 0 of group 3
    const auto first = std::next(m.cbegin(), 2);
    EXPECT_EQ(first->second, 2);
    m.emplace(keyOf(20, 1), 200);  // lane 3 of group 1, between the element of 'first' and the next one
    return first;
  };
  const auto valuesInOrder = [](const MapType& m) {
    std::vector<int> values;
    for (const auto& kv : m) {
      values.push_back(kv.second);
    }
    return values;
  };
  {
    MapType m;
    const auto first = build(m);
    ASSERT_EQ(valuesInOrder(m), (std::vector<int>{0, 1, 2, 200, 11, 100}));
    EXPECT_TRUE(m.erase(first, m.cend()) == m.end());
    EXPECT_EQ(valuesInOrder(m), (std::vector<int>{0, 1}));
    CheckLookups(m);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  }
  {
    MapType m;
    const auto first = build(m);
    const auto last = m.find(keyOf(1, 3));
    EXPECT_TRUE(m.erase(first, last) == last);
    EXPECT_EQ(valuesInOrder(m), (std::vector<int>{0, 1, 100}));
    CheckLookups(m);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  }
}

// Erasing the last used position of the dense storage moves _end back instead of making it a hole, so erasing in
// reverse insertion order leaves no trailing holes for erase(it) to scan. When earlier holes exist, the next insertion
// reuses an earlier hole rather than the position just freed. Checked for erase(key), erase(it), extract(it) and
// erase(first, end()), inline and indexed, and when erase(first, end()) throws with a trailing hole at _end - 1.
TEST(HashTableTest, EraseLastPositionMovesEndBack) {
  auto check = [](auto makeEmpty, int n) {
    for (int way = 0; way < 4; ++way) {
      auto m = makeEmpty();
      DenseOrderModel model;
      for (int i = 0; i < n; ++i) {
        m.emplace(i, i);
        model.Insert(i);
      }
      ASSERT_EQ(m.erase(1), 1U);
      model.Erase(1);
      switch (way) {
        case 0:
          ASSERT_EQ(m.erase(n - 1), 1U);
          model.Erase(n - 1);
          break;
        case 1:
          EXPECT_TRUE(m.erase(m.find(n - 1)) == m.end());
          model.Erase(n - 1);
          break;
        case 2: {
          auto nh = m.extract(m.find(n - 1));
          ASSERT_FALSE(nh.empty());
          model.Erase(n - 1);
          break;
        }
        default:
          EXPECT_TRUE(m.erase(m.find(n - 2), m.cend()) == m.end());
          model.Erase(n - 2);
          model.Erase(n - 1);
          break;
      }
      // the next insertion fills an earlier hole (1, or n - 2 for the range) rather than position n - 1
      m.emplace(100, 100);
      model.Insert(100);
      m.emplace(101, 101);
      model.Insert(101);
      EXPECT_EQ(KeysInOrder(m), model.Order());
      CheckLookups(m);
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    }

    // trailing hole at _end - 1 (n - 2 is a hole, n - 1 moves _end back), then suffix range erasure
    {
      auto m = makeEmpty();
      DenseOrderModel model;
      for (int i = 0; i < n; ++i) {
        m.emplace(i, i);
        model.Insert(i);
      }
      ASSERT_EQ(m.erase(n - 2), 1U);
      model.Erase(n - 2);
      ASSERT_EQ(m.erase(n - 1), 1U);
      model.Erase(n - 1);
      EXPECT_TRUE(m.erase(m.find(n - 3), m.cend()) == m.end());
      model.Erase(n - 3);
      for (int k : {200, 201, 202}) {
        m.emplace(k, k);
        model.Insert(k);
      }
      EXPECT_EQ(KeysInOrder(m), model.Order());
      CheckLookups(m);
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    }
  };

  check([] { return HashMap<int, int>(); }, 6);
  check([] { return SmallHashMap<int, int, 8>(); }, 6);   // inline
  check([] { return SmallHashMap<int, int, 4>(); }, 20);  // indexed

  // Erasing in reverse insertion order leaves _end == _size (no holes): a copy does not compact the index
  {
    HashMap<int, int> m;
    for (int i = 0; i < 100; ++i) {
      m.emplace(i, i);
    }
    const auto nbBuckets = m.bucket_count();
    for (int i = 99; i >= 1; --i) {
      EXPECT_TRUE(m.erase(m.find(i)) == m.end());
    }
    ASSERT_EQ(m.size(), 1U);
    const HashMap<int, int> copy(m);
    EXPECT_EQ(copy.bucket_count(), nbBuckets);
    EXPECT_EQ(KeysInOrder(copy), (std::vector<int>{0}));
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(copy));
  }

  // Throwing on the first element of erase(first, end()) when _freeHead == _end - 1 (trailing hole) leaves _end and
  // the free list unchanged
  {
    auto m = std::make_unique<HashMap<int, int, ThrowingHash>>();
    DenseOrderModel model;
    ThrowingHash::ThrowingKey() = -1;
    for (int i = 0; i < 6; ++i) {
      m->emplace(i, i);
      model.Insert(i);
    }
    ASSERT_EQ(m->erase(4), 1U);
    model.Erase(4);
    ASSERT_EQ(m->erase(5), 1U);  // _end = 5, _freeHead = 4 == _end - 1
    model.Erase(5);
    ThrowingHash::ThrowingKey() = 3;
    EXPECT_THROW(m->erase(m->find(3), m->cend()), HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(KeysInOrder(*m), model.Order());
    for (int k : {100, 101}) {
      m->emplace(k, k);
      model.Insert(k);
    }
    EXPECT_EQ(KeysInOrder(*m), model.Order());
    CheckLookups(*m);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*m));
  }
}

namespace {
/// Mapped value whose destructor calls a function with its identifier, unless it was moved from.
class CallsWhenDestroyed {
 public:
  using trivially_relocatable = std::true_type;

  static std::function<void(int)>& Callback() {
    static std::function<void(int)> callback;
    return callback;
  }

  explicit CallsWhenDestroyed(int id) noexcept : _id(id) {}
  CallsWhenDestroyed(CallsWhenDestroyed&& o) noexcept : _id(std::exchange(o._id, -1)) {}
  CallsWhenDestroyed& operator=(CallsWhenDestroyed&&) = delete;
  ~CallsWhenDestroyed() {
    if (_id >= 0 && Callback()) {
      Callback()(_id);
    }
  }

 private:
  int _id;
};

/// Erases one key of three by erase_if, erase(k) and erase(it). The destructor of these elements erases the next key.
template <class MapType>
void CheckDestructorsUsingTheTable(int nbElements, bool findsItself = false, std::uint32_t reserved = 0) {
  using K = typename MapType::key_type;
  for (int way = 0; way < 3; ++way) {
    MapType m;
    m.reserve(reserved);
    for (int i = 0; i < nbElements; ++i) {
      m.try_emplace(Make<K>(i), i);
    }
    int nbDestroyed = 0;
    CallsWhenDestroyed::Callback() = [&](int i) {
      ++nbDestroyed;
      ASSERT_EQ(m.contains(Make<K>(i)), findsItself) << i << ' ' << way;
      if (!findsItself) {
        EXPECT_EQ(m.erase(Make<K>(i)), 0U);
      }
      if (i % 3 == 0) {
        EXPECT_EQ(m.erase(Make<K>(i + 1)), 1U);
      }
    };
    if (way == 0) {
      const auto nbErased = erase_if(m, [](const auto& kv) { return ToInt(kv.first) % 3 == 0; });
      EXPECT_EQ(static_cast<int>(nbErased), nbElements / 3 * 2);
    } else {
      for (int i = 0; i < nbElements; i += 3) {
        if (way == 1) {
          EXPECT_EQ(m.erase(Make<K>(i)), 1U);
        } else {
          m.erase(m.find(Make<K>(i)));
        }
      }
    }
    CallsWhenDestroyed::Callback() = nullptr;
    EXPECT_EQ(nbDestroyed, nbElements / 3 * 2);
    EXPECT_EQ(static_cast<int>(m.size()), nbElements / 3);
    for (int i = 0; i < 2 * nbElements; ++i) {
      ASSERT_EQ(m.try_emplace(Make<K>(i), i).second, i >= nbElements || i % 3 != 2) << i << ' ' << way;
    }
    EXPECT_EQ(static_cast<int>(m.size()), 2 * nbElements);
    CheckLookups(m);
    EXPECT_TRUE(hash_details::TestAccess::CountersMatch(m));
  }
}
}  // namespace

// As with std::unordered_map, the destructor of an element erased by erase_if, erase(k) or erase(it) may erase its own
// key, already absent (but from an inline storage, where it is still found), and other elements.
TEST(HashTableTest, DestructorsUsingTheTable) {
  for (const int nbElements : {9, 99}) {
    CheckDestructorsUsingTheTable<HashMap<int, CallsWhenDestroyed>>(nbElements);
    CheckDestructorsUsingTheTable<HashMap<std::string, CallsWhenDestroyed>>(nbElements);
    CheckDestructorsUsingTheTable<FlatHashMap<int, CallsWhenDestroyed>>(nbElements);
    CheckDestructorsUsingTheTable<SmallHashMap<int, CallsWhenDestroyed, 4>>(nbElements);
    CheckDestructorsUsingTheTable<SmallHashMap<int, CallsWhenDestroyed, 100>>(nbElements, true);
  }
  CheckDestructorsUsingTheTable<HashMap<int, CallsWhenDestroyed>>(99, false, 300000);  // erase_if looks ahead
}

}  // namespace amc
