// Tests of the range insertions and range constructors of the hash tables, and their exception safety.

#include <array>
#include <cstdlib>
#include <list>
#include <new>
#include <sstream>

#include "hashtablestestcommon.hpp"

// After the amc headers, which define AMC_CXX20: MSVC leaves __cplusplus at 199711L without /Zc:__cplusplus
#ifdef AMC_CXX20
#include <ranges>
#endif

namespace amc {

// An exception thrown while a range is inserted into a large index (the copy of an element), whose keys are hashed
// ahead, leaves the elements before it in the table, like with a smaller index
TEST(HashTableTest, RangeInsertionIntoALargeIndexThrowing) {
  using Complex = ComplexTriviallyRelocatableType;
  std::vector<std::pair<int, Complex>> elems;
  for (int i = 0; i < 1000; ++i) {
    elems.emplace_back(i, Complex(i));
  }
  const auto check = [&](auto large) {
    using MapType = decltype(large);
    large.reserve(300000);
    for (int nbCopies : {0, 1, 15, 16, 17, 500, 999}) {
      MapType m(large);
      TypeStats::_stats._nbCopiesBeforeThrow = nbCopies;
      EXPECT_THROW(m.insert(elems.begin(), elems.end()), CopyException);
      TypeStats::_stats._nbCopiesBeforeThrow = -1;
      EXPECT_EQ(m.size(), SizeOf<MapType>(static_cast<std::size_t>(nbCopies)));
      for (int i = 0; i < nbCopies; ++i) {
        ASSERT_EQ(ToInt(m.at(i)), i);
      }
      CheckLookups(m);
    }
  };
  check(HashMap<int, Complex>());
  check(FlatHashMap<int, Complex>());
}

namespace {
/// Forward (non-random-access) noexcept iterator over a contiguous array, so insert(first, last) goes through
/// insertEach rather than insertEstimating and exercises switching to insertEachAhead mid-loop once the table grows.
template <class T>
class NothrowForwardIter {
 public:
  using iterator_category = std::forward_iterator_tag;
  using value_type = T;
  using difference_type = std::ptrdiff_t;
  using pointer = const T*;
  using reference = const T&;

  explicit NothrowForwardIter(const T* p = nullptr) noexcept : _p(p) {}
  reference operator*() const noexcept { return *_p; }
  NothrowForwardIter& operator++() noexcept {
    ++_p;
    return *this;
  }
  NothrowForwardIter operator++(int) noexcept {
    NothrowForwardIter copy = *this;
    ++_p;
    return copy;
  }
  friend bool operator==(NothrowForwardIter a, NothrowForwardIter b) noexcept { return a._p == b._p; }
  friend bool operator!=(NothrowForwardIter a, NothrowForwardIter b) noexcept { return a._p != b._p; }

 private:
  const T* _p;
};
}  // namespace

// A forward range growing an initially empty table past kInsertLookAheadMinGroups (8 192 groups) switches to
// insertEachAhead mid-loop, inserting the same elements in the same order.
TEST(HashTableTest, ForwardRangeGrowingIntoLargeIndex) {
  constexpr std::size_t kCount = 30000;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> elems;
  elems.reserve(kCount);
  for (std::uint64_t i = 0; i < kCount; ++i) {
    elems.emplace_back(i, i * 3U);
  }
  const NothrowForwardIter<std::pair<std::uint64_t, std::uint64_t>> first(elems.data());
  const NothrowForwardIter<std::pair<std::uint64_t, std::uint64_t>> last(elems.data() + elems.size());
  const auto check = [&](auto m) {
    // at 1/16 load factor, 8 192 groups hold 6 144 elements: the table reaches them mid-range, and 65 536 groups
    m.max_load_factor(0.0625F);
    m.insert(first, last);
    EXPECT_GE(m.bucket_count(), 65536U * 12U);
    EXPECT_EQ(m.size(), kCount);
    for (std::uint64_t i = 0; i < kCount; i += 97U) {
      ASSERT_EQ(m.at(i), i * 3U);
    }
    CheckLookups(m);
  };
  check(HashMap<std::uint64_t, std::uint64_t>());
  check(FlatHashMap<std::uint64_t, std::uint64_t>());
  check(SmallHashMap<std::uint64_t, std::uint64_t, 4>());
}

// The constructors from random access ranges reserve room for their distinct keys, and shrink the table if most of
// the elements were duplicates, also with a bucket count, which is kept
TEST(HashTableTest, RangeConstructorWithDuplicates) {
  const std::vector<int> sevens(100000, 7);
  const HashSet<int> s(sevens.begin(), sevens.end());
  EXPECT_EQ(s.size(), 1U);
  EXPECT_EQ(s.bucket_count(), 12U);
  const std::vector<std::pair<const std::string, int>> pairs(1000, {Make<std::string>(1), 1});
  const HashMap<std::string, int> m(pairs.begin(), pairs.end());
  EXPECT_EQ(m.size(), 1U);
  EXPECT_EQ(m.bucket_count(), 12U);
#ifdef AMC_NONSTD_FEATURES
  EXPECT_EQ(m.capacity(), 1U);
#endif
  const HashSet<int> withBuckets(sevens.begin(), sevens.end(), 1000);
  EXPECT_EQ(withBuckets.size(), 1U);
  EXPECT_EQ(withBuckets.bucket_count(), HashSet<int>(1000).bucket_count());
  const HashSet<int> withFewBuckets(sevens.begin(), sevens.end(), 4);
  EXPECT_EQ(withFewBuckets.bucket_count(), 12U);
#ifdef AMC_NONSTD_FEATURES
  const HashMap<std::string, int> mWithBuckets(pairs.begin(), pairs.end(), 4);
  EXPECT_EQ(mWithBuckets.bucket_count(), 12U);
  EXPECT_EQ(mWithBuckets.capacity(), 1U);
#endif
}

namespace {

#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
/// Random access iterator over the elements of a vector without default constructor: it does not model the C++20
/// std::sized_sentinel_for (which needs std::semiregular), the length of its range comes from std::distance.
template <class T>
class LegacyRandomAccessIterator {
 public:
  using iterator_category = std::random_access_iterator_tag;
  using value_type = T;
  using difference_type = std::ptrdiff_t;
  using pointer = const T*;
  using reference = const T&;

  explicit LegacyRandomAccessIterator(const T* p) noexcept : _p(p) {}

  reference operator*() const noexcept { return *_p; }
  pointer operator->() const noexcept { return _p; }
  reference operator[](difference_type n) const noexcept { return _p[n]; }

  LegacyRandomAccessIterator& operator++() noexcept {
    ++_p;
    return *this;
  }
  LegacyRandomAccessIterator operator++(int) noexcept {
    LegacyRandomAccessIterator copy = *this;
    ++_p;
    return copy;
  }
  LegacyRandomAccessIterator& operator--() noexcept {
    --_p;
    return *this;
  }
  LegacyRandomAccessIterator operator--(int) noexcept {
    LegacyRandomAccessIterator copy = *this;
    --_p;
    return copy;
  }
  LegacyRandomAccessIterator& operator+=(difference_type n) noexcept {
    _p += n;
    return *this;
  }
  LegacyRandomAccessIterator& operator-=(difference_type n) noexcept {
    _p -= n;
    return *this;
  }

  friend LegacyRandomAccessIterator operator+(LegacyRandomAccessIterator it, difference_type n) noexcept {
    return it += n;
  }
  friend LegacyRandomAccessIterator operator+(difference_type n, LegacyRandomAccessIterator it) noexcept {
    return it += n;
  }
  friend LegacyRandomAccessIterator operator-(LegacyRandomAccessIterator it, difference_type n) noexcept {
    return it -= n;
  }
  friend difference_type operator-(const LegacyRandomAccessIterator& lhs,
                                   const LegacyRandomAccessIterator& rhs) noexcept {
    return lhs._p - rhs._p;
  }
  friend bool operator==(const LegacyRandomAccessIterator& lhs, const LegacyRandomAccessIterator& rhs) noexcept {
    return lhs._p == rhs._p;
  }
  friend bool operator!=(const LegacyRandomAccessIterator& lhs, const LegacyRandomAccessIterator& rhs) noexcept {
    return lhs._p != rhs._p;
  }
  friend bool operator<(const LegacyRandomAccessIterator& lhs, const LegacyRandomAccessIterator& rhs) noexcept {
    return lhs._p < rhs._p;
  }

 private:
  const T* _p;
};
#endif

/// insert(first, last) and insert_range in a table without index reserve room for the distinct keys of a random access
/// (or sized) range, estimated from its first sixteenth: the index is not rebuilt once they are estimated (each key is
/// hashed once, plus at most the first sixteenth again), and is not sized for the duplicates.
template <class MapType>
void CheckInsertRangeEstimates() {
  using Hash = typename MapType::hasher;
  std::vector<std::pair<std::uint64_t, int>> values;
  std::vector<std::pair<std::uint64_t, int>> duplicates;
  for (int i = 0; i < 10000; ++i) {
    values.emplace_back(static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ULL, i);
    duplicates.push_back(values[static_cast<std::size_t>(i % 10)]);
  }
  // 8 elements per key on average, drawn at random among 8000 keys
  std::vector<std::pair<std::uint64_t, int>> drawn;
  std::mt19937_64 rng(42);
  for (int i = 0; i < 64000; ++i) {
    drawn.emplace_back((rng() % 8000U) * 0x9E3779B97F4A7C15ULL, i);
  }
  MapType reserved;
  reserved.reserve(SizeOf<MapType>(values.size()));
  MapType tenReserved;
  tenReserved.reserve(10);

  MapType m;
  Hash::NbCalls() = 0;
  m.insert(values.begin(), values.end());
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(m.size(), 10000U);
  EXPECT_EQ(m.bucket_count(), reserved.bucket_count());
  CheckLookups(m);

  MapType deduplicated;
  deduplicated.insert(duplicates.begin(), duplicates.end());
  EXPECT_EQ(deduplicated.size(), 10U);
  EXPECT_EQ(deduplicated.bucket_count(), tenReserved.bucket_count());
  CheckLookups(deduplicated);

  MapType fromDrawn;
  Hash::NbCalls() = 0;
  fromDrawn.insert(drawn.begin(), drawn.end());
  EXPECT_LE(Hash::NbCalls(), 64000 + 64000 / 16);
  MapType twiceKeysReserved;
  twiceKeysReserved.reserve(SizeOf<MapType>(2U * fromDrawn.size()));
  EXPECT_LE(fromDrawn.bucket_count(), twiceKeysReserved.bucket_count());
  CheckLookups(fromDrawn);

  // the constructors estimate with a bucket count too, and keep at least that many buckets
  const MapType bucketsOnly(1000);
  const MapType deduplicatedWithBuckets(duplicates.begin(), duplicates.end(), 1000);
  EXPECT_EQ(deduplicatedWithBuckets.size(), 10U);
  EXPECT_EQ(deduplicatedWithBuckets.bucket_count(), bucketsOnly.bucket_count());
  CheckLookups(deduplicatedWithBuckets);
  const MapType deduplicatedWithABucket(duplicates.begin(), duplicates.end(), 1);
  EXPECT_EQ(deduplicatedWithABucket.bucket_count(), tenReserved.bucket_count());
  CheckLookups(deduplicatedWithABucket);
  Hash::NbCalls() = 0;
  const MapType withABucket(values.begin(), values.end(), 1);
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(withABucket.size(), 10000U);
  EXPECT_EQ(withABucket.bucket_count(), reserved.bucket_count());
  CheckLookups(withABucket);

#ifdef AMC_CXX23
  MapType sized;
  Hash::NbCalls() = 0;
  sized.insert_range(values);
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(sized.bucket_count(), reserved.bucket_count());
  MapType sizedDuplicates;
  sizedDuplicates.insert_range(duplicates);
  EXPECT_EQ(sizedDuplicates.bucket_count(), tenReserved.bucket_count());
#endif

#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
  // from C++20, the iterators modeling std::sized_sentinel_for give the length of their range in constant time too,
  // with a lower iterator_category: input for a view computing its elements, bidirectional for a
  // std::counted_iterator over the iterators of a std::list
  const auto computed = std::views::iota(0, static_cast<int>(values.size())) |
                        std::views::transform([&values](int i) { return values[static_cast<std::size_t>(i)]; });
  using ComputedIt = decltype(computed.begin());
  static_assert(std::is_same_v<typename std::iterator_traits<ComputedIt>::iterator_category, std::input_iterator_tag>,
                "");
  MapType fromComputed;
  Hash::NbCalls() = 0;
  fromComputed.insert(computed.begin(), computed.end());
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(fromComputed.size(), 10000U);
  EXPECT_EQ(fromComputed.bucket_count(), reserved.bucket_count());
  CheckLookups(fromComputed);
  // with a bucket count too, the constructor estimates the distinct keys
  Hash::NbCalls() = 0;
  const MapType constructed(computed.begin(), computed.end(), 1);
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(constructed.size(), 10000U);
  EXPECT_EQ(constructed.bucket_count(), reserved.bucket_count());

  const std::list<std::pair<std::uint64_t, int>> listed(values.begin(), values.end());
  const auto nbListed = static_cast<std::ptrdiff_t>(listed.size());
  const std::counted_iterator<std::list<std::pair<std::uint64_t, int>>::const_iterator> first(listed.begin(), nbListed);
  static_assert(std::is_same_v<std::iterator_traits<std::remove_const_t<decltype(first)>>::iterator_category,
                               std::bidirectional_iterator_tag>,
                "");
  MapType fromCounted;
  Hash::NbCalls() = 0;
  fromCounted.insert(first, std::ranges::next(first, nbListed));
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(fromCounted.size(), 10000U);
  EXPECT_EQ(fromCounted.bucket_count(), reserved.bucket_count());

  // the random access iterators which do not model it give it through std::distance
  using LegacyIt = LegacyRandomAccessIterator<std::pair<std::uint64_t, int>>;
  static_assert(!std::sized_sentinel_for<LegacyIt, LegacyIt> && hash_details::kSizedIterator<LegacyIt>, "");
  const LegacyIt legacyFirst(values.data());
  const LegacyIt legacyLast(values.data() + values.size());
  MapType fromLegacy;
  Hash::NbCalls() = 0;
  fromLegacy.insert(legacyFirst, legacyLast);
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(fromLegacy.size(), 10000U);
  EXPECT_EQ(fromLegacy.bucket_count(), reserved.bucket_count());
  CheckLookups(fromLegacy);
  Hash::NbCalls() = 0;
  const MapType constructedFromLegacy(legacyFirst, legacyLast, 1);
  EXPECT_LE(Hash::NbCalls(), 10000 + 10000 / 16);
  EXPECT_EQ(constructedFromLegacy.size(), 10000U);
  EXPECT_EQ(constructedFromLegacy.bucket_count(), reserved.bucket_count());
#endif
}

/// Forward iterator over the elements of a vector, counting the increments of all its copies.
template <class T>
class CountingForwardIterator {
 public:
  using iterator_category = std::forward_iterator_tag;
  using value_type = T;
  using difference_type = std::ptrdiff_t;
  using pointer = const T*;
  using reference = const T&;

  static std::size_t& NbIncrements() {
    static std::size_t nbIncrements = 0;
    return nbIncrements;
  }

  CountingForwardIterator() noexcept = default;

  explicit CountingForwardIterator(const T* p) noexcept : _p(p) {}

  reference operator*() const { return *_p; }
  pointer operator->() const { return _p; }

  CountingForwardIterator& operator++() {
    ++NbIncrements();
    ++_p;
    return *this;
  }
  CountingForwardIterator operator++(int) {
    CountingForwardIterator it = *this;
    ++*this;
    return it;
  }

  friend bool operator==(const CountingForwardIterator& lhs, const CountingForwardIterator& rhs) {
    return lhs._p == rhs._p;
  }
  friend bool operator!=(const CountingForwardIterator& lhs, const CountingForwardIterator& rhs) {
    return lhs._p != rhs._p;
  }

 private:
  const T* _p = nullptr;
};

/// Basic allocator (see BasicAllocatorWrapper) counting the bytes it holds, their peak, and its calls (allocate and
/// reallocate).
class PeakAllocator {
 public:
  static std::size_t& NbBytes() {
    static std::size_t nbBytes = 0;
    return nbBytes;
  }
  static std::size_t& Peak() {
    static std::size_t peak = 0;
    return peak;
  }
  static std::size_t& NbCalls() {
    static std::size_t nbCalls = 0;
    return nbCalls;
  }

  void* allocate(std::size_t n) {
    void* p = std::malloc(n);
    if (p == nullptr) {
      throw std::bad_alloc();
    }
    Add(n);
    return p;
  }

  void* reallocate(void* p, std::size_t oldSz, std::size_t newSz) {
    void* newPtr = std::realloc(p, newSz);
    if (newPtr == nullptr) {
      throw std::bad_alloc();
    }
    NbBytes() -= oldSz;
    Add(newSz);
    return newPtr;
  }

  void deallocate(void* p, std::size_t n) {
    std::free(p);
    NbBytes() -= n;
  }

 private:
  static void Add(std::size_t n) {
    ++NbCalls();
    NbBytes() += n;
    Peak() = std::max(Peak(), NbBytes());
  }
};

/// Bytes allocated by 'f', at their peak.
template <class Func>
std::size_t PeakBytesOf(Func f) {
  const std::size_t before = PeakAllocator::NbBytes();
  PeakAllocator::Peak() = before;
  f();
  return PeakAllocator::Peak() - before;
}

}  // namespace

TEST(HashTableTest, InsertRangeEstimatesItsKeys) {
  CheckInsertRangeEstimates<HashMap<std::uint64_t, int, CountingHash<std::uint64_t>>>();
  CheckInsertRangeEstimates<FlatHashMap<std::uint64_t, int, CountingHash<std::uint64_t>>>();
  CheckInsertRangeEstimates<SmallHashMap<std::uint64_t, int, 4, CountingHash<std::uint64_t>>>();
}

// Deduplicating a range reserves room for its first sixteenth at most, not for all its elements. A table with an
// index (reserve before insert) reserves nothing.
TEST(HashTableTest, InsertRangeOfDuplicatesReservesForItsKeys) {
  using SetType = HashSet<std::uint64_t, std::hash<std::uint64_t>, std::equal_to<std::uint64_t>,
                          BasicAllocatorWrapper<std::uint64_t, PeakAllocator>>;
  std::vector<std::uint64_t> values;
  for (std::uint64_t i = 0; i < 160000; ++i) {
    values.push_back(i % 10U);
  }
  const std::size_t sixteenthBytes = PeakBytesOf([&] {
    SetType sixteenth;
    sixteenth.reserve(SizeOf<SetType>(values.size() / 16U));
  });
  SetType s;
  EXPECT_LT(PeakBytesOf([&] { s.insert(values.begin(), values.end()); }), 2U * sixteenthBytes);
  EXPECT_EQ(s.size(), 10U);
  SetType tenReserved;
  tenReserved.reserve(10);
  EXPECT_EQ(s.bucket_count(), tenReserved.bucket_count());

  EXPECT_EQ(PeakBytesOf([&] { tenReserved.insert(values.begin(), values.end()); }), 0U);
  EXPECT_EQ(tenReserved.size(), 10U);
}

// The elements of a range whose length is not known in constant time are inserted as they come: the range is iterated
// once (not counted first), and the predicate of a filtered range called once per element
TEST(HashTableTest, InsertRangeIteratesOnce) {
  std::vector<std::pair<std::uint64_t, int>> values;
  for (int i = 0; i < 1000; ++i) {
    values.emplace_back(static_cast<std::uint64_t>(i % 700), i);
  }
  using It = CountingForwardIterator<std::pair<std::uint64_t, int>>;
  It::NbIncrements() = 0;
  HashMap<std::uint64_t, int> m;
  m.insert(It(values.data()), It(values.data() + values.size()));
  EXPECT_EQ(It::NbIncrements(), values.size());
  EXPECT_EQ(m.size(), 700U);
  It::NbIncrements() = 0;
  const FlatHashMap<std::uint64_t, int> constructed(It(values.data()), It(values.data() + values.size()));
  EXPECT_EQ(It::NbIncrements(), values.size());
  EXPECT_EQ(constructed.size(), 700U);
#ifdef AMC_CXX23
  int nbCalls = 0;
  HashSet<int> s;
  s.insert_range(std::views::iota(0, 1000) | std::views::filter([&nbCalls](int i) {
                   ++nbCalls;
                   return i % 2 == 0;
                 }));
  EXPECT_EQ(nbCalls, 1000);
  EXPECT_EQ(s.size(), 500U);
#endif
}

// A SmallHashMap or SmallHashSet inserts the elements of a range inline while they fit, without reserving
// (deduplicating into the inline storage allocates nothing), then estimates the rest like a HashMap.
TEST(HashTableTest, InsertRangeIntoInlineElements) {
  using SetType = SmallHashSet<std::uint64_t, 8, std::hash<std::uint64_t>, std::equal_to<std::uint64_t>,
                               BasicAllocatorWrapper<std::uint64_t, PeakAllocator>>;
  std::vector<std::uint64_t> fives;
  for (std::uint64_t i = 0; i < 100; ++i) {
    fives.push_back(i % 5U);
  }
  SetType s{3, 4, 5};
  EXPECT_EQ(PeakBytesOf([&] { s.insert(fives.begin(), fives.end()); }), 0U);
  EXPECT_EQ(s.size(), 6U);
  EXPECT_EQ(s.bucket_count(), 0U);
  EXPECT_EQ(PeakBytesOf([&] { const SetType constructed(fives.begin(), fives.end()); }), 0U);

  using MapType = SmallHashMap<std::uint64_t, int, 4, CountingHash<std::uint64_t>>;
  MapType m{{1, 1}, {2, 2}};
  std::vector<std::pair<std::uint64_t, int>> distinct;
  for (int i = 3; i < 10003; ++i) {
    distinct.emplace_back(static_cast<std::uint64_t>(i), i);
  }
  MapType reserved;
  reserved.reserve(10002);
  CountingHash<std::uint64_t>::NbCalls() = 0;
  m.insert(distinct.begin(), distinct.end());
  EXPECT_EQ(m.size(), 10002U);
  EXPECT_EQ(m.bucket_count(), reserved.bucket_count());
  EXPECT_LE(CountingHash<std::uint64_t>::NbCalls(), 10002 + 10000 / 16);
  CheckLookups(m);
}

/// A forward range which is not sized (inserted without an estimate) into a SmallHashMap holding inline elements: they
/// stay inline until the table leaves its inline storage, which draws the salt hashing all the next ones. Elements
/// whose key is given as is, and elements built from other types.
TEST(HashTableTest, ForwardRangeLeavingInlineElements) {
  std::list<std::pair<std::uint64_t, int>> keyed;
  for (int i = 0; i < 300; ++i) {
    keyed.emplace_back(static_cast<std::uint64_t>(i % 200) * 0x9E3779B97F4A7C15ULL, i);
  }
  SmallHashMap<std::uint64_t, int, 4> m{{1, -1}, {2, -2}};
  m.insert(keyed.begin(), keyed.end());
  EXPECT_EQ(m.size(), 202U);
  EXPECT_EQ(m.at(0x9E3779B97F4A7C15ULL * 199U), 199);
  CheckLookups(m);

  std::vector<std::string> names;
  for (int i = 0; i < 100; ++i) {
    names.push_back("name " + std::to_string(i % 50));
  }
  std::list<std::pair<const char*, int>> converted;
  for (int i = 0; i < 100; ++i) {
    converted.emplace_back(names[static_cast<std::size_t>(i)].c_str(), i);
  }
  SmallHashMap<std::string, int, 4> s{{"first", 0}};
  s.insert(converted.begin(), converted.end());
  EXPECT_EQ(s.size(), 51U);
  EXPECT_EQ(s.at("name 49"), 49);
  CheckLookups(s);
}

namespace {

/// Calls of the allocator by 'f', and the bytes allocated at their peak (see PeakAllocator).
template <class Func>
std::pair<std::size_t, std::size_t> AllocationsOf(Func f) {
  const std::size_t nbCalls = PeakAllocator::NbCalls();
  const std::size_t peak = PeakBytesOf(f);
  return {PeakAllocator::NbCalls() - nbCalls, peak};
}

/// A range shorter than the estimated ones is inserted in room reserved for all its elements at once: distinct keys
/// make the allocations of an exact reserve, also when they leave the inline storage of a SmallHashMap. With 5 elements
/// per key, the table shrinks at the end to the index of its keys.
template <class MapType>
void CheckShortRangeInsertions() {
  using Value = std::pair<std::uint64_t, int>;
  for (std::size_t n = 1; n <= 40; ++n) {
    SCOPED_TRACE(n);
    std::vector<Value> values;
    for (std::size_t i = 0; i < n; ++i) {
      values.emplace_back(static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ULL, static_cast<int>(i));
    }
    const auto reserved = AllocationsOf([&] {
      MapType m;
      m.reserve(SizeOf<MapType>(n));
      for (const Value& v : values) {
        m.insert(v);
      }
    });
    EXPECT_EQ(AllocationsOf([&] { const MapType m(values.begin(), values.end()); }), reserved);
    EXPECT_EQ(AllocationsOf([&] {
                MapType m;
                m.insert(values.begin(), values.end());
                EXPECT_EQ(m.size(), n);
                CheckLookups(m);
              }),
              reserved);
    if (n <= MapType::kInlineCapacity) {
      EXPECT_EQ(reserved.first, 0U);
    }
  }
  std::vector<Value> duplicates;
  for (int i = 0; i < 200; ++i) {
    duplicates.emplace_back(static_cast<std::uint64_t>(i % 40) * 0x9E3779B97F4A7C15ULL, i);
  }
  MapType keysReserved;
  keysReserved.reserve(40);
  const MapType m(duplicates.begin(), duplicates.end());
  EXPECT_EQ(m.size(), 40U);
  EXPECT_EQ(m.bucket_count(), keysReserved.bucket_count());
  CheckLookups(m);
}

}  // namespace

TEST(HashTableTest, ShortRangeInsertions) {
  using Alloc = BasicAllocatorWrapper<std::pair<const std::uint64_t, int>, PeakAllocator>;
  using Hash = std::hash<std::uint64_t>;
  using Equal = std::equal_to<std::uint64_t>;
  CheckShortRangeInsertions<HashMap<std::uint64_t, int, Hash, Equal, Alloc>>();
  CheckShortRangeInsertions<FlatHashMap<std::uint64_t, int, Hash, Equal, Alloc>>();
  CheckShortRangeInsertions<SmallHashMap<std::uint64_t, int, 4, Hash, Equal, Alloc>>();

  // an initializer list
  using MapType = HashMap<std::uint64_t, int, Hash, Equal, Alloc>;
  const auto reserved = AllocationsOf([] {
    MapType m;
    m.reserve(10);
  });
  EXPECT_EQ(AllocationsOf([] {
              const MapType m{{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}, {6, 6}, {7, 7}, {8, 8}, {9, 9}, {10, 10}};
              EXPECT_EQ(m.size(), 10U);
            }),
            reserved);

  // the inline storage full of the keys of the range: their other elements allocate nothing
  using SetType = SmallHashSet<std::uint64_t, 8, Hash, Equal, BasicAllocatorWrapper<std::uint64_t, PeakAllocator>>;
  std::vector<std::uint64_t> eights;
  for (std::uint64_t i = 0; i < 100; ++i) {
    eights.push_back(i % 8U);
  }
  EXPECT_EQ(AllocationsOf([&] {
              const SetType s(eights.begin(), eights.end());
              EXPECT_EQ(s.size(), 8U);
              EXPECT_EQ(s.bucket_count(), 0U);
            }),
            (std::pair<std::size_t, std::size_t>{0, 0}));
}

namespace {

template <class MapType>
void CheckInsertRangeThrowing() {
  std::vector<std::pair<int, int>> values;
  for (int i = 0; i < 1000; ++i) {
    values.emplace_back(i, i);
  }
  ThrowingHash::ThrowingKey() = 500;
  MapType m;
  EXPECT_THROW(m.insert(values.begin(), values.end()), HashException);
  ThrowingHash::ThrowingKey() = -1;
  EXPECT_EQ(m.size(), 500U);
  for (int i = 0; i < 500; ++i) {
    ASSERT_EQ(m.at(i), i);
  }
  CheckLookups(m);
}

}  // namespace

// The elements inserted before an exception are kept, in the room reserved for all of them
TEST(HashTableTest, InsertRangeKeepsTheElementsBeforeAnException) {
  CheckInsertRangeThrowing<HashMap<int, int, ThrowingHash>>();
  CheckInsertRangeThrowing<FlatHashMap<int, int, ThrowingHash>>();
}

// Room-bounded batch insertions in insertEach (dense) and insertEachAhead (dense and flat): duplicates at home and
// past home (ConstantHash), overflows, room exhaustion mid-batch (growth and re-entry), pre-existing holes filled LIFO
// before entering the zero-hole batch, kCacheHash strings, SmallHashMap, random-access / forward / non-noexcept-hash
// ranges, and uint8_t SizeType.
TEST(HashTableTest, BatchRangeInsertionEdgeCases) {
  using hash_details::TestAccess;
  const TestAccess::ChecksMoves noMoves(TestAccess::Moves::kNever);

  // 1. Crowded overflows and duplicates at home and past home (ConstantHash forces counter != 0 and findPastHome)
  const auto checkCrowded = [](auto makeMap, std::size_t reserveCount) {
    using MapType = decltype(makeMap());
    std::vector<std::pair<int, int>> vec;
    for (int i = 0; i < 60; ++i) {
      vec.emplace_back(i % 35, i);  // 35 distinct keys overflowing 3+ groups, plus 25 duplicates (home + past home)
    }
    // Random-access (insertEachAhead when reserveCount triggers it)
    {
      MapType m = makeMap();
      m.reserve(SizeOf<MapType>(reserveCount));
      m.insert(vec.begin(), vec.end());
      EXPECT_EQ(m.size(), 35U);
      for (int i = 0; i < 35; ++i) {
        ASSERT_EQ(m.at(i), i);
      }
      CheckLookups(m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
      EXPECT_TRUE(TestAccess::CountersMatch(m));
      if constexpr (!IsFlatTable<MapType>::value) {
        std::vector<int> expected(35);
        for (int i = 0; i < 35; ++i) {
          expected[static_cast<std::size_t>(i)] = i;
        }
        EXPECT_EQ(KeysInOrder(m), expected);
      }
    }
    // Forward iterator (std::list, exercises non-RA batch loop)
    {
      std::list<std::pair<int, int>> lst(vec.begin(), vec.end());
      MapType m = makeMap();
      m.reserve(SizeOf<MapType>(reserveCount));
      m.insert(lst.begin(), lst.end());
      EXPECT_EQ(m.size(), 35U);
      for (int i = 0; i < 35; ++i) {
        ASSERT_EQ(m.at(i), i);
      }
      CheckLookups(m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
      EXPECT_TRUE(TestAccess::CountersMatch(m));
    }
  };
  checkCrowded([] { return HashMap<int, int, ConstantHash>(); }, 64);          // dense small index (insertEach)
  checkCrowded([] { return HashMap<int, int, ConstantHash>(); }, 100000);      // dense large index (insertEachAhead)
  checkCrowded([] { return FlatHashMap<int, int, ConstantHash>(); }, 100000);  // flat large index (insertEachAhead)
  checkCrowded([] { return SmallHashMap<int, int, 4, ConstantHash>(); }, 64);

  // 2. Room exhaustion mid-batch: grows via fallback and re-enters the batch loop (small and large indexes, RA & list)
  {
    std::vector<std::pair<int, int>> vec;
    for (int i = 0; i < 500; ++i) {
      vec.emplace_back(i, i * 3);
    }
    // Dense small index: reserve 20, insert 500 (multiple growth boundaries)
    HashMap<int, int> m;
    m.reserve(20);
    m.insert(vec.begin(), vec.end());
    EXPECT_EQ(m.size(), 500U);
    CheckLookups(m);
    EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
    EXPECT_TRUE(TestAccess::CountersMatch(m));

    // Dense and flat large index: fill almost to capacity so steady-state RA batch hits limit mid-range, flushes,
    // grows through fallback, and re-enters batch for the rest
    const auto checkLargeExhaustion = [](auto makeEmpty) {
      using MapType = decltype(makeEmpty());
      MapType big = makeEmpty();
      big.reserve(73728);  // 8192 groups (kInsertLookAheadMinGroups), maxSize == 73728
      for (int i = 0; i < 73700; ++i) {
        big.emplace(i, i);
      }
      // 100 keys: 28 fit before limit, then growth happens mid-steady-state RA batch, then remaining 72 insert
      std::vector<std::pair<int, int>> tail;
      for (int i = 73690; i < 73800; ++i) {
        tail.emplace_back(i, i * 2);  // first 10 are duplicates (must not consume room!)
      }
      big.insert(tail.begin(), tail.end());
      EXPECT_EQ(big.size(), 73800U);
      EXPECT_EQ(big.at(73695), 73695);  // duplicate kept original value
      EXPECT_EQ(big.at(73799), 73799 * 2);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(big));
      EXPECT_TRUE(TestAccess::CountersMatch(big));
    };
    checkLargeExhaustion([] { return HashMap<int, int>(); });
    checkLargeExhaustion([] { return FlatHashMap<int, int>(); });
  }

  // 3. Pre-existing dense holes filled LIFO before entering zero-hole batch (exact DenseOrderModel)
  {
    HashMap<int, int> m;
    DenseOrderModel model;
    m.reserve(100);
    for (int i = 0; i < 20; ++i) {
      m.emplace(i, i);
      model.Insert(i);
    }
    for (int k : {3, 7, 12}) {
      ASSERT_EQ(m.erase(k), 1U);
      model.Erase(k);
    }
    std::vector<std::pair<int, int>> batch;
    for (int i = 15; i < 60; ++i) {
      batch.emplace_back(i, i * 10);  // 5 duplicates + 40 new (first 3 refill holes 12, 7, 3, then 37 in batch)
    }
    m.insert(batch.begin(), batch.end());
    for (const auto& kv : batch) {
      model.Insert(kv.first);
    }
    EXPECT_EQ(KeysInOrder(m), model.Order());
    CheckLookups(m);
    EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
    EXPECT_TRUE(TestAccess::CountersMatch(m));
  }

  // 4. kCacheHash strings (small index, large index, SmallHashMap, duplicates, ConstantHash overflows)
  {
    std::vector<std::pair<std::string, int>> elems;
    for (int i = 0; i < 80; ++i) {
      elems.emplace_back(Make<std::string>(i % 50), i);
    }
    const auto checkStrings = [&](auto m, std::size_t res) {
      m.reserve(SizeOf<decltype(m)>(res));
      m.insert(elems.begin(), elems.end());
      EXPECT_EQ(m.size(), 50U);
      for (int i = 0; i < 50; ++i) {
        ASSERT_EQ(m.at(Make<std::string>(i)), i);
      }
      CheckLookups(m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
      EXPECT_TRUE(TestAccess::CountersMatch(m));
    };
    struct ConstantStringHash {
      std::size_t operator()(const std::string&) const noexcept { return 42; }
    };
    checkStrings(HashMap<std::string, int>(), 80);
    checkStrings(HashMap<std::string, int>(), 100000);
    checkStrings(HashMap<std::string, int, ConstantStringHash>(), 80);
    checkStrings(HashMap<std::string, int, ConstantStringHash>(), 100000);
    checkStrings(SmallHashMap<std::string, int, 4>(), 80);
  }

  // 5. Non-HashesAhead dense batch (non-noexcept CountingHash) and uint8_t SizeType capacity boundary
  {
    std::vector<std::pair<std::uint64_t, int>> vec;
    for (std::uint64_t i = 0; i < 200; ++i) {
      vec.emplace_back(i % 120U, static_cast<int>(i));
    }
    HashMap<std::uint64_t, int, CountingHash<std::uint64_t>> m;
    m.reserve(200);
    m.insert(vec.begin(), vec.end());
    EXPECT_EQ(m.size(), 120U);
    CheckLookups(m);
    EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
    EXPECT_TRUE(TestAccess::CountersMatch(m));
  }
  {
    using SmallSizeMap = HashTable<int, int, std::hash<int>, std::equal_to<int>,
                                   amc::allocator<std::pair<const int, int>>, std::uint8_t, 0, false>;
    SmallSizeMap probe;
    const std::size_t maxElems = probe.max_size();
    std::vector<std::pair<int, int>> vec;
    for (std::size_t i = 0; i < maxElems + 20U; ++i) {
      const int k = static_cast<int>(i % maxElems);
      vec.emplace_back(k, k * 2);
    }
    SmallSizeMap m;
    m.reserve(static_cast<std::uint8_t>(maxElems));
    m.insert(vec.begin(), vec.end());
    EXPECT_EQ(m.size(), maxElems);
    CheckLookups(m);
    EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
    EXPECT_TRUE(TestAccess::CountersMatch(m));
  }

  // 6. insertEstimating slice 0 entering insertEachAhead with maxCount < avail (low max_load_factor)
  {
    std::vector<std::pair<int, int>> elems;
    elems.reserve(100000);
    for (int i = 0; i < 100000; ++i) {
      elems.emplace_back(i % 200, i);
    }
    const auto checkLowLoad = [&](auto m) {
      m.max_load_factor(0.0625F);  // 8192 groups hold 6144 elements: probed = 6250 triggers insertEachAhead on slice 0
      m.insert(elems.begin(), elems.end());
      EXPECT_EQ(m.size(), 200U);
      CheckLookups(m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(m));
      EXPECT_TRUE(TestAccess::CountersMatch(m));
    };
    checkLowLoad(HashMap<int, int>());
    checkLowLoad(FlatHashMap<int, int>());
  }
}

namespace {
/// Element recording whether it was copied from a non-const lvalue (moves keep the record).
struct CopySourceRecorder {
  explicit CopySourceRecorder(int v) noexcept : value(v) {}
  CopySourceRecorder(const CopySourceRecorder& o) noexcept : value(o.value) {}
  CopySourceRecorder(CopySourceRecorder& o) noexcept : value(o.value), fromNonConst(true) {}
  CopySourceRecorder(CopySourceRecorder&& o) noexcept : value(o.value), fromNonConst(o.fromNonConst) {}

  bool operator==(const CopySourceRecorder& o) const noexcept { return value == o.value; }

  int value;
  bool fromNonConst = false;
};

struct CopySourceRecorderHash {
  std::size_t operator()(const CopySourceRecorder& r) const noexcept { return std::hash<int>()(r.value); }
};

/// Whether all the elements of 't' were copied from a non-const lvalue, or none of them.
template <class C>
bool AllCopiedFrom(const C& t, bool fromNonConst) {
  return std::all_of(t.begin(), t.end(), [fromNonConst](const typename C::value_type& v) {
    if constexpr (IsHashMap<C>::value) {
      return v.second.fromNonConst == fromNonConst;
    } else {
      return v.fromNonConst == fromNonConst;
    }
  });
}

/// The range insertions from 'first' (pointers, or the iterators of a std::vector) into an empty, a reserved and a
/// constructed table C.
template <class C, class It>
void CheckCopySources(It first, It last, bool fromNonConst) {
  C inserted;
  inserted.insert(first, last);
  EXPECT_EQ(inserted.size(), 50U);
  EXPECT_TRUE(AllCopiedFrom(inserted, fromNonConst));
  C reserved;
  reserved.reserve(100);
  reserved.insert(first, last);
  EXPECT_TRUE(AllCopiedFrom(reserved, fromNonConst));
  EXPECT_TRUE(AllCopiedFrom(C(first, last), fromNonConst));
  EXPECT_TRUE(AllCopiedFrom(C(first, last, 64), fromNonConst));
}
}  // namespace

// The range insertions build their elements from the references of the iterators as they are, also when they read a
// contiguous range through pointers to share code: from a non-const lvalue for a range of non-const elements, which
// may select another constructor (CopySourceRecorder, and std::pair from C++23 for its members).
TEST(HashTableTest, RangeInsertionsBuildFromTheReferencesOfTheIterators) {
  std::vector<CopySourceRecorder> keys;
  for (int i = 0; i < 50; ++i) {
    keys.emplace_back(i);
  }
  using Set = HashSet<CopySourceRecorder, CopySourceRecorderHash>;
  CheckCopySources<Set>(keys.begin(), keys.end(), true);
  CheckCopySources<Set>(keys.data(), keys.data() + keys.size(), true);
  CheckCopySources<Set>(keys.cbegin(), keys.cend(), false);
  CheckCopySources<Set>(std::as_const(keys).data(), std::as_const(keys).data() + keys.size(), false);
  CheckCopySources<SmallHashSet<CopySourceRecorder, 4, CopySourceRecorderHash>>(keys.data(), keys.data() + keys.size(),
                                                                                true);

  std::vector<std::pair<const int, CopySourceRecorder>> values;
  for (int i = 0; i < 50; ++i) {
    values.emplace_back(i, CopySourceRecorder(i));
  }
  // std::pair copies its members from non-const lvalues when it has a constructor from a non-const pair (C++23)
  const bool pairFromNonConst = std::pair<const int, CopySourceRecorder>(values.front()).second.fromNonConst;
  using Map = HashMap<int, CopySourceRecorder>;
  CheckCopySources<Map>(values.begin(), values.end(), pairFromNonConst);
  CheckCopySources<Map>(values.data(), values.data() + values.size(), pairFromNonConst);
  CheckCopySources<Map>(values.cbegin(), values.cend(), false);
  CheckCopySources<SmallHashMap<int, CopySourceRecorder, 4>>(values.data(), values.data() + values.size(),
                                                             pairFromNonConst);
}

#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
namespace {
/// Contiguous iterator counting its increments and the dereferences of the end of its range, which checked iterators
/// reject.
template <class T>
class CountingContiguousIterator {
 public:
  using iterator_concept = std::contiguous_iterator_tag;
  using iterator_category = std::random_access_iterator_tag;
  using value_type = std::remove_cv_t<T>;
  using element_type = T;
  using difference_type = std::ptrdiff_t;
  using pointer = T*;
  using reference = T&;

  static int& NbIncrements() {
    static int nbIncrements = 0;
    return nbIncrements;
  }

  static int& NbEndDereferences() {
    static int nbEndDereferences = 0;
    return nbEndDereferences;
  }

  CountingContiguousIterator() noexcept = default;

  CountingContiguousIterator(T* p, T* pEnd) noexcept : _p(p), _pEnd(pEnd) {}

  reference operator*() const noexcept {
    countEnd();
    return *_p;
  }

  pointer operator->() const noexcept {
    countEnd();
    return _p;
  }

  reference operator[](difference_type n) const noexcept { return _p[n]; }

  CountingContiguousIterator& operator++() noexcept {
    ++NbIncrements();
    ++_p;
    return *this;
  }

  CountingContiguousIterator operator++(int) noexcept {
    CountingContiguousIterator copy = *this;
    ++*this;
    return copy;
  }

  CountingContiguousIterator& operator--() noexcept {
    --_p;
    return *this;
  }

  CountingContiguousIterator operator--(int) noexcept {
    CountingContiguousIterator copy = *this;
    --_p;
    return copy;
  }

  CountingContiguousIterator& operator+=(difference_type n) noexcept {
    _p += n;
    return *this;
  }

  CountingContiguousIterator& operator-=(difference_type n) noexcept {
    _p -= n;
    return *this;
  }

  friend CountingContiguousIterator operator+(CountingContiguousIterator it, difference_type n) noexcept {
    return it += n;
  }

  friend CountingContiguousIterator operator+(difference_type n, CountingContiguousIterator it) noexcept {
    return it += n;
  }

  friend CountingContiguousIterator operator-(CountingContiguousIterator it, difference_type n) noexcept {
    return it -= n;
  }

  friend difference_type operator-(const CountingContiguousIterator& lhs,
                                   const CountingContiguousIterator& rhs) noexcept {
    return lhs._p - rhs._p;
  }

  friend bool operator==(const CountingContiguousIterator& lhs, const CountingContiguousIterator& rhs) noexcept {
    return lhs._p == rhs._p;
  }

  friend auto operator<=>(const CountingContiguousIterator& lhs, const CountingContiguousIterator& rhs) noexcept {
    return lhs._p <=> rhs._p;
  }

 private:
  void countEnd() const noexcept {
    if (_p == _pEnd) {
      ++NbEndDereferences();
    }
  }

  T* _p = nullptr;
  T* _pEnd = nullptr;
};

template <class C>
typename C::value_type ValueFor(int i) {
  if constexpr (IsHashMap<C>::value) {
    return {Make<typename C::key_type>(i), Make<typename C::mapped_type>(i)};
  } else {
    return Make<typename C::key_type>(i);
  }
}

/// The range insertions and constructors from 'pValues' (V* or const V*) through a CountingContiguousIterator.
template <class C, class T>
void CheckContiguousRangeInsertionsFrom(T* pValues, std::size_t nbValues, const C& expected) {
  using It = CountingContiguousIterator<T>;
  static_assert(std::contiguous_iterator<It>);
  const It first(pValues, pValues + nbValues);
  const It last(pValues + nbValues, pValues + nbValues);
  const auto check = [&expected](const C& t, std::size_t expectedSize) {
    EXPECT_EQ(It::NbIncrements(), 0);
    EXPECT_EQ(It::NbEndDereferences(), 0);
    It::NbIncrements() = 0;
    It::NbEndDereferences() = 0;
    if (expectedSize == 0) {
      EXPECT_TRUE(t.empty());
      return;
    }
    EXPECT_TRUE(t == expected);
    if constexpr (!kFlatStorage<C>) {
      EXPECT_EQ(KeysInOrder(t), KeysInOrder(expected));
    }
    if constexpr (IsHashMap<C>::value) {
      CheckLookups(t);
    }
  };
  for (const bool empty : {false, true}) {
    const It from = empty ? last : first;
    const std::size_t size = empty ? 0 : expected.size();
    C inserted;
    inserted.insert(from, last);  // unindexed: estimates the distinct keys
    check(inserted, size);
    C reserved;
    reserved.reserve(SizeOf<C>(nbValues));
    reserved.insert(from, last);  // indexed
    check(reserved, size);
    check(C(from, last), size);
    check(C(from, last, 64), size);  // with a bucket count
#ifdef AMC_CXX23
    C ranged;
    ranged.insert_range(std::ranges::subrange(from, last));
    check(ranged, size);
#ifdef __cpp_lib_ranges_to_container
    check(C(std::from_range, std::ranges::subrange(from, last)), size);
    check(C(std::from_range, std::ranges::subrange(from, last), 64), size);
#endif
#endif
  }
}

template <class C>
void CheckContiguousRangeInsertions() {
  std::vector<typename C::value_type> values;
  C expected;
  for (int i = 0; i < 300; ++i) {
    values.push_back(ValueFor<C>(i % 200));  // 100 duplicates
    expected.insert(values.back());
  }
  CheckContiguousRangeInsertionsFrom(values.data(), values.size(), expected);
  CheckContiguousRangeInsertionsFrom(std::as_const(values).data(), values.size(), expected);
}
}  // namespace

// From C++20, the range insertions from a contiguous iterator other than a pointer (std::vector, std::array, std::span)
// pass the addresses of its elements, so that all these ranges share the code of pointers: the iterator is never
// incremented, nor the end of the range dereferenced (also when the range is empty), and the table is the one of the
// insertions one by one.
TEST(HashTableTest, ContiguousRangeInsertionsUsePointers) {
  CheckContiguousRangeInsertions<HashMap<int, int>>();
  CheckContiguousRangeInsertions<FlatHashMap<int, int>>();
  CheckContiguousRangeInsertions<HashMap<std::string, int>>();
  CheckContiguousRangeInsertions<HashSet<int>>();
  CheckContiguousRangeInsertions<FlatHashSet<int>>();
  CheckContiguousRangeInsertions<SmallHashMap<int, int, 4>>();
}
#endif

#ifdef AMC_CXX23
TEST(HashTableTest, InsertRange) {
  HashMap<int, int> m;
  m.insert_range(std::views::iota(0, 10) |
                 std::views::transform([](int i) { return std::pair<const int, int>(i, i); }));
  EXPECT_EQ(m.size(), 10U);
  HashSet<int> s;
  s.insert_range(std::views::iota(0, 10));
  EXPECT_EQ(s.size(), 10U);
}

// A sized range whose iterators can only be moved
TEST(HashTableTest, InsertRangeOfMoveOnlyIterators) {
  std::istringstream input("1 2 3 2 4 5");
  auto view = std::views::istream<int>(input);
  auto firsts = std::views::counted(view.begin(), 5);
  static_assert(std::ranges::sized_range<decltype(firsts)>, "");
  static_assert(!std::copyable<std::ranges::iterator_t<decltype(firsts)>>, "");
  HashSet<int> s;
  s.insert_range(std::move(firsts));
  EXPECT_EQ(std::vector<int>(s.begin(), s.end()), (std::vector<int>{1, 2, 3, 4}));
}

#ifdef __cpp_lib_ranges_to_container
TEST(HashTableTest, FromRange) {
  const auto pairs =
      std::views::iota(0, 10) | std::views::transform([](int i) { return std::pair<const int, int>(i, i % 4); });
  const HashMap<int, int> m(std::from_range, pairs);
  EXPECT_EQ(m.size(), 10U);
  EXPECT_EQ(m.at(7), 3);
  const FlatHashMap<int, int> f(std::from_range, pairs, 200);
  EXPECT_EQ(f.size(), 10U);
  EXPECT_GE(f.bucket_count(), 200U);
  const HashSet<int> s(std::from_range, std::views::iota(0, 10) | std::views::filter([](int i) { return i % 2 == 0; }));
  EXPECT_EQ(s.size(), 5U);
  const SmallHashSet<int, 8> small(std::from_range, std::views::iota(0, 4), 0, amc::allocator<int>());
  EXPECT_EQ(small.size(), 4U);
  EXPECT_EQ(small.bucket_count(), 0U);
  CheckLookups(m);
  CheckSetLookups(s);
  // mostly duplicates: shrunk at the end, like by the constructors from iterators
  const HashSet<int> tens(std::from_range,
                          std::views::iota(0, 1000) | std::views::transform([](int i) { return i % 10; }));
  HashSet<int> tenReserved;
  tenReserved.reserve(10);
  EXPECT_EQ(tens.size(), 10U);
  EXPECT_EQ(tens.bucket_count(), tenReserved.bucket_count());
  // also with a bucket count, which is kept
  const HashSet<int> tensWithBuckets(
      std::from_range, std::views::iota(0, 1000) | std::views::transform([](int i) { return i % 10; }), 100);
  EXPECT_EQ(tensWithBuckets.size(), 10U);
  EXPECT_EQ(tensWithBuckets.bucket_count(), HashSet<int>(100).bucket_count());
}
#endif
#endif

namespace {

struct EqualException {};

struct ThrowingIntEqual {
  static int& ThrowOnMatch() {
    static int key = -1;
    return key;
  }

  bool operator()(int a, int b) const {
    if (a == b && a == ThrowOnMatch()) {
      throw EqualException();
    }
    return a == b;
  }
};

struct StepException {};

/// Random-access iterator whose *, ++, != are noexcept (so HashesAhead is true), while operator+, which caps the slices
/// sampled by insertEstimating and reads ahead in insertEachAhead, can throw on a given call.
struct ThrowingPlusRAIter {
  using iterator_category = std::random_access_iterator_tag;
  using value_type = std::pair<int, int>;
  using difference_type = std::ptrdiff_t;
  using pointer = const value_type*;
  using reference = const value_type&;

  static int& CallsBeforeThrow() {
    static int n = -1;
    return n;
  }

  const value_type* p = nullptr;

  /// Convertible to the reference: the standard does not ask for more of operator[].
  struct Proxy {
    operator reference() const noexcept { return *p; }  // NOLINT(google-explicit-constructor)

    const value_type* p;
  };

  reference operator*() const noexcept { return *p; }
  pointer operator->() const noexcept { return p; }
  Proxy operator[](difference_type n) const noexcept { return {p + n}; }

  ThrowingPlusRAIter& operator++() noexcept {
    ++p;
    return *this;
  }
  ThrowingPlusRAIter operator++(int) noexcept {
    ThrowingPlusRAIter tmp = *this;
    ++p;
    return tmp;
  }
  ThrowingPlusRAIter& operator--() noexcept {
    --p;
    return *this;
  }
  ThrowingPlusRAIter& operator+=(difference_type n) noexcept {
    p += n;
    return *this;
  }
  ThrowingPlusRAIter& operator-=(difference_type n) noexcept {
    p -= n;
    return *this;
  }

  ThrowingPlusRAIter operator+(difference_type n) const {
    if (CallsBeforeThrow() >= 0) {
      if (CallsBeforeThrow() == 0) {
        throw StepException();
      }
      --CallsBeforeThrow();
    }
    return {p + n};
  }
  ThrowingPlusRAIter operator-(difference_type n) const noexcept { return {p - n}; }
  difference_type operator-(const ThrowingPlusRAIter& o) const noexcept { return p - o.p; }

  bool operator==(const ThrowingPlusRAIter& o) const noexcept { return p == o.p; }
  bool operator!=(const ThrowingPlusRAIter& o) const noexcept { return p != o.p; }
  bool operator<(const ThrowingPlusRAIter& o) const noexcept { return p < o.p; }
  bool operator<=(const ThrowingPlusRAIter& o) const noexcept { return p <= o.p; }
  bool operator>(const ThrowingPlusRAIter& o) const noexcept { return p > o.p; }
  bool operator>=(const ThrowingPlusRAIter& o) const noexcept { return p >= o.p; }
};

}  // namespace

// Exception safety of the room-bounded batch paths in insertEach (dense) and insertEachAhead (dense and flat):
// throwing element construction, KeyEqual (at home and past home), Hash, and random-access iterator arithmetic
// leave every previously inserted element (including pre-existing elements of the table) live with consistent
// pAlive, _end, _size, overflow counters and ASan annotations (heap-allocated containers so ASan annotations stay
// intact across unwinding regardless of detect_stack_use_after_return).
TEST(HashTableTest, BatchRangeInsertionExceptionSafety) {
  using Complex = ComplexTriviallyRelocatableType;
  using hash_details::TestAccess;
  const ChecksMoves noMoves(Moves::kNever);

  // 1. Throwing element construction mid-batch (dense small, dense large RA & list, flat large RA & list, SmallHashMap,
  //    and ConstantHash overflows for both dense and flat; both from empty and with pre-existing elements)
  const auto checkThrowingCopyDense = [](auto makeMap, std::size_t reserveCount, bool useList, int preCount) {
    using MapType = decltype(makeMap());
    std::vector<std::pair<int, ThrowingMoveType>> elems;
    for (int i = 0; i < 60; ++i) {
      elems.emplace_back(i % 45, ThrowingMoveType(i));
    }
    std::list<std::pair<int, ThrowingMoveType>> lst(elems.begin(), elems.end());
    const int baseLive = ThrowingMoveType::NbLive();
    for (const int failAt : {0, 1, 15, 16, 17, 30, 44}) {
      auto m = std::make_unique<MapType>(makeMap());
      m->reserve(SizeOf<MapType>(reserveCount));
      for (int p = 0; p < preCount; ++p) {
        m->emplace(1000 + p, ThrowingMoveType(1000 + p));
      }
      ThrowingMoveType::NbCopiesBeforeThrow() = failAt;
      if (useList) {
        EXPECT_THROW(m->insert(lst.begin(), lst.end()), CopyException);
      } else {
        EXPECT_THROW(m->insert(elems.begin(), elems.end()), CopyException);
      }
      ThrowingMoveType::NbCopiesBeforeThrow() = -1;
      EXPECT_EQ(m->size(), static_cast<std::size_t>(preCount + failAt));
      EXPECT_EQ(ThrowingMoveType::NbLive(), baseLive + preCount + failAt);
      for (int p = 0; p < preCount; ++p) {
        ASSERT_EQ(static_cast<int>(m->at(1000 + p)), 1000 + p);
      }
      for (int i = 0; i < failAt; ++i) {
        ASSERT_EQ(static_cast<int>(m->at(i)), i);
      }
      EXPECT_FALSE(m->contains(failAt));
      CheckLookups(*m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
      EXPECT_TRUE(TestAccess::CountersMatch(*m));
    }
  };
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType>(); }, 64, false, 0);
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType>(); }, 64, false, 10);
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType>(); }, 100000, false, 0);
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType>(); }, 100000, false, 10);
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType>(); }, 100000, true, 0);
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType, ConstantHash>(); }, 64, false, 0);
  checkThrowingCopyDense([] { return HashMap<int, ThrowingMoveType, ConstantHash>(); }, 100000, false, 0);
  checkThrowingCopyDense([] { return SmallHashMap<int, ThrowingMoveType, 4>(); }, 64, false, 0);

  // Flat large index throwing construction (home group + ConstantHash overflow)
  const auto checkThrowingCopyFlat = [](auto makeMap, bool useList, int preCount) {
    using MapType = decltype(makeMap());
    std::vector<std::pair<int, Complex>> elems;
    for (int i = 0; i < 60; ++i) {
      elems.emplace_back(i % 45, Complex(i));
    }
    std::list<std::pair<int, Complex>> lst(elems.begin(), elems.end());
    for (const int failAt : {0, 1, 15, 16, 17, 30, 44}) {
      auto m = std::make_unique<MapType>(makeMap());
      m->reserve(100000);
      for (int p = 0; p < preCount; ++p) {
        m->emplace(1000 + p, Complex(1000 + p));
      }
      TypeStats::_stats._nbCopiesBeforeThrow = failAt;
      if (useList) {
        EXPECT_THROW(m->insert(lst.begin(), lst.end()), CopyException);
      } else {
        EXPECT_THROW(m->insert(elems.begin(), elems.end()), CopyException);
      }
      TypeStats::_stats._nbCopiesBeforeThrow = -1;
      EXPECT_EQ(m->size(), static_cast<std::size_t>(preCount + failAt));
      for (int p = 0; p < preCount; ++p) {
        ASSERT_EQ(ToInt(m->at(1000 + p)), 1000 + p);
      }
      for (int i = 0; i < failAt; ++i) {
        ASSERT_EQ(ToInt(m->at(i)), i);
      }
      EXPECT_FALSE(m->contains(failAt));
      CheckLookups(*m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
      EXPECT_TRUE(TestAccess::CountersMatch(*m));
    }
  };
  checkThrowingCopyFlat([] { return FlatHashMap<int, Complex>(); }, false, 0);
  checkThrowingCopyFlat([] { return FlatHashMap<int, Complex>(); }, false, 10);
  checkThrowingCopyFlat([] { return FlatHashMap<int, Complex>(); }, true, 0);
  checkThrowingCopyFlat([] { return FlatHashMap<int, Complex, ConstantHash>(); }, false, 0);

  // 2. Throwing KeyEqual mid-batch (home group and past-home findPastHomeOutOfLine with ConstantHash)
  const auto checkThrowingEqual = [](auto makeMap, std::size_t reserveCount) {
    using MapType = decltype(makeMap());
    for (const int dupKey : {3, 25}) {
      std::vector<std::pair<int, int>> elems;
      for (int i = 0; i < 40; ++i) {
        elems.emplace_back(i, i);
      }
      elems.emplace_back(dupKey, 999);
      auto m = std::make_unique<MapType>(makeMap());
      m->reserve(SizeOf<MapType>(reserveCount));
      ThrowingIntEqual::ThrowOnMatch() = dupKey;
      EXPECT_THROW(m->insert(elems.begin(), elems.end()), EqualException);
      ThrowingIntEqual::ThrowOnMatch() = -1;
      EXPECT_EQ(m->size(), 40U);
      CheckLookups(*m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
      EXPECT_TRUE(TestAccess::CountersMatch(*m));
    }
  };
  checkThrowingEqual([] { return HashMap<int, int, ConstantHash, ThrowingIntEqual>(); }, 64);
  checkThrowingEqual([] { return HashMap<int, int, ConstantHash, ThrowingIntEqual>(); }, 100000);
  checkThrowingEqual([] { return FlatHashMap<int, int, ConstantHash, ThrowingIntEqual>(); }, 100000);

  // 3. Throwing Hash mid-batch (non-HashesAhead dense batch with reserve, into an empty table or not)
  for (const int preCount : {0, 10}) {
    std::vector<std::pair<int, int>> elems;
    for (int i = 0; i < 100; ++i) {
      elems.emplace_back(i, i * 2);
    }
    auto m = std::make_unique<HashMap<int, int, ThrowingHash>>();
    m->reserve(120);
    for (int p = 0; p < preCount; ++p) {
      m->emplace(1000 + p, 1000 + p);
    }
    ThrowingHash::ThrowingKey() = 42;
    EXPECT_THROW(m->insert(elems.begin(), elems.end()), HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(m->size(), static_cast<std::size_t>(preCount + 42));
    for (int p = 0; p < preCount; ++p) {
      ASSERT_EQ(m->at(1000 + p), 1000 + p);
    }
    for (int i = 0; i < 42; ++i) {
      ASSERT_EQ(m->at(i), i * 2);
    }
    EXPECT_FALSE(m->contains(42));
    CheckLookups(*m);
    EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
    EXPECT_TRUE(TestAccess::CountersMatch(*m));
  }

  // 4. Random-access iterator whose operator+ throws when it caps the first or the second slice sampled in a long range
  const auto checkThrowingPlus = [](auto makeMap) {
    using MapType = decltype(makeMap());
    std::vector<std::pair<int, int>> elems;
    for (int i = 0; i < 4096; ++i) {
      elems.emplace_back(i / 2, i);
    }
    const ThrowingPlusRAIter first{elems.data()};
    const ThrowingPlusRAIter last{elems.data() + elems.size()};
    for (const int nbSlices : {0, 1}) {
      auto m = std::make_unique<MapType>(makeMap());
      ThrowingPlusRAIter::CallsBeforeThrow() = nbSlices;
      EXPECT_THROW(m->insert(first, last), StepException);
      ThrowingPlusRAIter::CallsBeforeThrow() = -1;
      EXPECT_EQ(m->empty(), nbSlices == 0);
      CheckLookups(*m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
      EXPECT_TRUE(TestAccess::CountersMatch(*m));
      m->insert(first, last);
      EXPECT_EQ(m->size(), elems.size() / 2U);
      for (int i = 0; i < 2048; ++i) {
        ASSERT_EQ(m->at(i), i * 2);
      }
      CheckLookups(*m);
      EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
      EXPECT_TRUE(TestAccess::CountersMatch(*m));
    }
  };
  checkThrowingPlus([] { return HashMap<int, int>(); });
  checkThrowingPlus([] { return FlatHashMap<int, int>(); });

  // 5. The same iterator into a large index, where the key 16 positions ahead of each element is hashed before it is
  // inserted: the operator+ of the 49th call follows the loop, in which 16 of the 64 elements are not inserted yet
  const auto checkThrowingAhead = [](auto makeMap) {
    using MapType = decltype(makeMap());
    std::vector<std::pair<int, int>> elems;
    for (int i = 0; i < 64; ++i) {
      elems.emplace_back(i, i * 3);
    }
    for (const int preCount : {0, 10}) {
      for (const int nbInserted : {0, 1, 47, 48}) {
        auto m = std::make_unique<MapType>(makeMap());
        m->reserve(100000);
        for (int p = 0; p < preCount; ++p) {
          m->emplace(500 + p, 500 + p);
        }
        ThrowingPlusRAIter::CallsBeforeThrow() = nbInserted;
        const ThrowingPlusRAIter first{elems.data()};
        const ThrowingPlusRAIter last{elems.data() + elems.size()};
        EXPECT_THROW(m->insert(first, last), StepException);
        ThrowingPlusRAIter::CallsBeforeThrow() = -1;
        EXPECT_EQ(m->size(), static_cast<std::size_t>(preCount + nbInserted));
        for (int p = 0; p < preCount; ++p) {
          ASSERT_EQ(m->at(500 + p), 500 + p);
        }
        for (int i = 0; i < 64; ++i) {
          ASSERT_EQ(m->contains(i), i < nbInserted);
        }
        // the next insertions do not overwrite the elements of the batch
        m->insert(first, last);
        for (int i = 0; i < 64; ++i) {
          ASSERT_EQ(m->at(i), i * 3);
        }
        CheckLookups(*m);
        EXPECT_TRUE(TestAccess::AnnotationsMatch(*m));
        EXPECT_TRUE(TestAccess::CountersMatch(*m));
      }
    }
  };
  checkThrowingAhead([] { return HashMap<int, int>(); });
  checkThrowingAhead([] { return FlatHashMap<int, int>(); });

  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

}  // namespace amc
