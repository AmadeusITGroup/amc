#include <gtest/gtest.h>

#include <algorithm>
#include <amc/fixedcapacityvector.hpp>
#include <amc/smallvector.hpp>
#include <amc/vector.hpp>
#include <array>
#include <deque>
#include <exception>
#include <forward_list>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <list>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#if __has_include(<memory_resource>)
#include <memory_resource>
#endif

#ifdef AMC_CXX20
#include <ranges>
#endif

#ifdef AMC_CXX23
#if __has_include(<expected>)
#include <expected>
#endif
#endif

#include "asanannotations.hpp"
#include "testhelpers.hpp"
#include "testmallocfailure.hpp"
#include "testtypes.hpp"

namespace amc {

TypeStats TypeStats::_stats;

template <typename T>
class VectorTest : public ::testing::Test {
 public:
  using List = typename std::list<T>;
};

// Each type exercises a distinct combination of what the implementation dispatches on, as every type multiplies the
// compilation time of the typed tests:
//  - the vector flavor: FixedCapacityVector, SmallVector with inline elements, vector (no inline element)
//  - the element type: trivially copyable (and trivially default constructible or not), trivially relocatable, non
//    trivially relocatable, unaligned, over-aligned
//  - for growable vectors, the allocator: with 'reallocate' (amc::allocator, default) or without (std::allocator)
//  - small and signed size types, and for FixedCapacityVector, a size type larger than the type in which it stores its
//    size (inplace_vector: std::size_t, stored in a std::uint16_t), and the growing policies
typedef ::testing::Types<
    FixedCapacityVector<char, 23>, inplace_vector<TriviallyCopyableType, 18>,
    FixedCapacityVector<ComplexNonTriviallyRelocatableType, 17>,
    FixedCapacityVector<ComplexTriviallyRelocatableType, 29>,

    SmallVector<char, 5>, SmallVector<uint32_t, 4, std::allocator<uint32_t>, int32_t>,
    SmallVector<TriviallyCopyableType, 8>, SmallVector<ComplexNonTriviallyRelocatableType, 6>,
    SmallVector<ComplexTriviallyRelocatableType, 8>,
    SmallVector<NonTriviallyRelocatableType, 1, std::allocator<NonTriviallyRelocatableType>, int16_t>,
    SmallVector<UnalignedToPtr<3>, 4>, SmallVector<OverAlignedType, 3>,

    vector<int32_t, std::allocator<int32_t>, uint64_t>, vector<uint32_t, std::allocator<uint32_t>, signed char>,
    vector<TriviallyCopyableType>, vector<ComplexNonTriviallyRelocatableType>, vector<ComplexTriviallyRelocatableType>,
    vector<ComplexTriviallyRelocatableType, std::allocator<ComplexTriviallyRelocatableType>>, vector<OverAlignedType>>
    MyTypes;
TYPED_TEST_SUITE(VectorTest, MyTypes, );

template <class VecType>
void ChecksAgainstTab(const VecType& cont, std::initializer_list<typename VecType::value_type> expectedValues) {
  using ValueType = typename VecType::value_type;
  using SzType = typename VecType::size_type;
  using ConstIt = typename VecType::const_iterator;
  using RefVec = std::vector<ValueType>;

  EXPECT_FALSE(cont.empty());
  EXPECT_EQ(static_cast<uint32_t>(cont.size()), expectedValues.size());
  auto it = expectedValues.begin();
  EXPECT_EQ(cont.front(), *it);
  for (const ValueType& v : cont) {
    EXPECT_EQ(*it, v);
    ++it;
  }
  EXPECT_EQ(cont.back(), *(it - 1));
  for (int v = 0; v < 9; ++v) {
    VecType cpy = cont;
    EXPECT_EQ(cpy, cont);
    static uint32_t gTabPos;
    if (gTabPos >= expectedValues.size()) {
      gTabPos = 0;
    }
    ConstIt randIt = cpy.begin() + gTabPos;
    const ValueType& randValue = expectedValues.begin()[gTabPos++];
    cpy.erase(randIt);
    VecType cpy2 = cont;
    RefVec refTab(cont.begin(), cont.end());
    EXPECT_EQ(cpy2, VecType(refTab.begin(), refTab.end()));
    cpy2.swap(cpy);
    EXPECT_LT(cpy2.size(), cont.size());
    cpy2.swap(cpy);
    EXPECT_EQ(cpy2, cont);
    for (int i = std::max(0, v - 2);
         i < v + 3 && i <= static_cast<int>(cpy2.size()) && cpy2.size() + v <= cpy2.max_size(); ++i) {
      refTab.insert(refTab.begin() + i, v, static_cast<ValueType>(randValue + i));
      cpy2.insert(cpy2.begin() + i, static_cast<SzType>(v), static_cast<ValueType>(randValue + i));
      EXPECT_EQ(cpy2, VecType(refTab.begin(), refTab.end()));
    }

    EXPECT_LT(cpy.size(), cont.size());
    EXPECT_NE(cpy, cont);
    EXPECT_NE(std::find(cont.begin(), cont.end(), randValue), cont.end());
    if (gTabPos != expectedValues.size()) {
      EXPECT_EQ(cpy[static_cast<typename VecType::size_type>(gTabPos - 1)],
                cont[static_cast<typename VecType::size_type>(gTabPos)]);
    }
    cpy.emplace(cpy.begin() + cpy.size() / 2, static_cast<ValueType>(v / 2));
    cpy2 = cpy;
    EXPECT_EQ(cpy2, cpy);
    cpy.shrink_to_fit();
    EXPECT_EQ(cpy2, cpy);
    cpy.clear();
    EXPECT_TRUE(cpy.empty());
    cpy.resize(static_cast<SzType>(v + 1), ValueType(42));
    refTab.assign(v + 1, ValueType(42));
    EXPECT_EQ(cpy, VecType(refTab.begin(), refTab.end()));

#ifdef AMC_NONSTD_FEATURES
    ValueType lastEl = cpy.pop_back_val();
#else
    ValueType lastEl = std::move(cpy.back());
    cpy.pop_back();
#endif
    EXPECT_EQ(lastEl, ValueType(42));
    EXPECT_EQ(static_cast<int>(cpy.size()), v);
    EXPECT_TRUE(cpy.empty() || cpy.back() == ValueType(42));
    for (int copyType = 0; copyType < 2; ++copyType) {
      // Test Copy constructor
      cpy2.assign(static_cast<SzType>(v), static_cast<ValueType>(9 + v));
      VecType newCont = cpy2;
      refTab.assign(v, static_cast<ValueType>(9 + v));
      EXPECT_EQ(newCont, VecType(refTab.begin(), refTab.end()));
      for (int i = std::max(0, v - 1); i < v + 7; ++i) {
        // Test Copy assignment
        if (copyType == 0) {
          VecType c;
          newCont.swap(c);
        }
        VecType cpy3(static_cast<SzType>(i), static_cast<ValueType>(42 + v));
        newCont = cpy3;
        refTab.assign(i, static_cast<ValueType>(42 + v));
        EXPECT_EQ(newCont, VecType(refTab.begin(), refTab.end()));
      }
    }

    for (int moveType = 0; moveType < 2; ++moveType) {
      // Test Move constructor
      cpy2.assign(static_cast<SzType>(v), static_cast<ValueType>(9 + v));
      VecType newCont = std::move(cpy2);
      refTab.assign(v, static_cast<ValueType>(9 + v));
      EXPECT_EQ(newCont, VecType(refTab.begin(), refTab.end()));
      for (int i = std::max(0, v - 1); i < v + 7; ++i) {
        // Test Move assignment
        if (moveType == 0) {
          VecType c;
          newCont.swap(c);
        }
        newCont = VecType(static_cast<SzType>(i), static_cast<ValueType>(42 + v));
        refTab.assign(i, static_cast<ValueType>(42 + v));
        EXPECT_EQ(newCont, VecType(refTab.begin(), refTab.end()));
      }
    }
  }
}

TYPED_TEST(VectorTest, Main) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  VectorType s;
  EXPECT_TRUE(s.empty());
  s.push_back(Type(8));
  s.emplace_back(Type(15));
  s.insert(s.begin(), Type(3));
  s.insert(s.end(), Type(8));
  EXPECT_EQ(static_cast<unsigned int>(s.size()), 4U);
  EXPECT_EQ(s[1], Type(8));
  EXPECT_EQ(s.front(), Type(3));
  EXPECT_EQ(s.back(), Type(8));

  // 'at' checks its index, also rejecting the negative ones of a signed size type
  using SzType = typename VectorType::size_type;
  const VectorType& constS = s;
  EXPECT_EQ(s.at(1), Type(8));
  EXPECT_EQ(constS.at(2), Type(15));
  std::vector<SzType> outOfRangeIdxs{static_cast<SzType>(4), std::numeric_limits<SzType>::max()};
  if (std::is_signed<SzType>::value) {
    outOfRangeIdxs.push_back(static_cast<SzType>(-1));
    outOfRangeIdxs.push_back(std::numeric_limits<SzType>::min());
  }
  for (SzType idx : outOfRangeIdxs) {
    EXPECT_THROW(s.at(idx), std::out_of_range);
    EXPECT_THROW(constS.at(idx), std::out_of_range);
  }

  EXPECT_EQ(s, VectorType(s));

  {
    const Type kNewEls[]{18, 4, 3, 6, 4};
    s.insert(s.end(), kNewEls, kNewEls + 5);
    ChecksAgainstTab(s, {3, 8, 15, 8, 18, 4, 3, 6, 4});

    s.erase(s.begin());

    ChecksAgainstTab(VectorType(kNewEls, kNewEls + 5), {18, 4, 3, 6, 4});
  }
}

// Single pass input iterators (here, reading from a stream) can be traversed only once.
// Elements must be aligned according to their type, even when its alignment is larger than the one of malloc.
TYPED_TEST(VectorTest, ElementsAlignment) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  const auto isAligned = [](const VectorType& v) {
    return reinterpret_cast<std::uintptr_t>(v.data()) % alignof(Type) == 0U;
  };
  VectorType v;
  for (int i = 0; i < 16; ++i) {  // several reallocations
    v.push_back(Type(i));
    EXPECT_TRUE(isAligned(v));
  }
  v.erase(v.begin() + 2, v.end());
  v.shrink_to_fit();
  EXPECT_TRUE(isAligned(v));
  v.reserve(13U);
  EXPECT_TRUE(isAligned(v));
  VectorType copy(v);
  EXPECT_TRUE(isAligned(copy));
}

/// Unscoped enumeration: its values convert implicitly to the size types and to the element types.
enum SmallCount { kTwo = 2, kThree = 3 };

#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
TEST(VectorTest, SizedInputIterators) {
  // A view computing its elements has an input iterator_category, but its length is known before the first insertion.
  const auto computed = std::views::iota(0, 17) | std::views::transform([](int i) { return 2 * i; });
  using It = decltype(computed.begin());
  static_assert(std::is_same_v<typename std::iterator_traits<It>::iterator_category, std::input_iterator_tag>);
  static_assert(std::sized_sentinel_for<It, It>);
  vector<int> expected(17);
  std::copy(computed.begin(), computed.end(), expected.begin());
  const vector<int> constructed(computed.begin(), computed.end());
  EXPECT_EQ(constructed, expected);
  EXPECT_EQ(constructed.capacity(), constructed.size());

  vector<int> assigned{42};
  assigned.assign(computed.begin(), computed.end());
  EXPECT_EQ(assigned, expected);
  EXPECT_EQ(assigned.capacity(), expected.capacity());

#ifdef AMC_NONSTD_FEATURES
  vector<int> appended;
  appended.append(computed.begin(), computed.end());
  EXPECT_EQ(appended, expected);
  EXPECT_EQ(appended.capacity(), expected.capacity());
#endif

  vector<int> inserted{-1, 42};
  vector<int> reference(inserted);
  reference.insert(reference.begin() + 1, expected.begin(), expected.end());
  const auto pos = inserted.insert(inserted.begin() + 1, computed.begin(), computed.end());
  EXPECT_EQ(pos, inserted.begin() + 1);
  EXPECT_EQ(inserted, reference);
  EXPECT_EQ(inserted.capacity(), reference.capacity());

  // Measuring the range must not consume a single-pass iterator.
  std::istringstream stream("1 2 3 4 5");
  using Counted = std::counted_iterator<std::istream_iterator<int>>;
  static_assert(std::sized_sentinel_for<Counted, Counted>);
  const vector<int> fromStream(Counted(std::istream_iterator<int>(stream), 5), Counted());
  EXPECT_EQ(fromStream, vector<int>({1, 2, 3, 4, 5}));
  EXPECT_EQ(fromStream.capacity(), fromStream.size());
}

TEST(VectorTest, SizedInputIteratorsReadOnceInOrder) {
  // Each call leaves the stream just after its elements, whatever the size of the vector before it.
  std::istringstream stream("abcdefghijkl");
  using Counted = std::counted_iterator<std::istreambuf_iterator<char>>;
  vector<char> chunk;
  for (const char* expected : {"abcd", "efgh", "ijkl"}) {
    chunk.assign(Counted(std::istreambuf_iterator<char>(stream), 4), Counted());
    EXPECT_EQ(std::string(chunk.begin(), chunk.end()), expected);
  }

  // The view reads the vector during the insertion: no element may be moved before the whole view is read.
  const vector<std::string> initial{std::string(30, 'a'), std::string(30, 'b')};
  const auto prefixes = [](const vector<std::string>& v) {
    return std::views::iota(0, 2) | std::views::transform([&v](int i) { return v[i].substr(0, 3); });
  };
  vector<std::string> strings(initial);
  strings.reserve(10);
  const auto fromItself = prefixes(strings);
  strings.insert(strings.begin(), fromItself.begin(), fromItself.end());
  EXPECT_EQ(strings, vector<std::string>({"aaa", "bbb", initial[0], initial[1]}));

  vector<int> sums{1};
  const auto running = std::views::iota(1, 5) | std::views::transform([&sums](int i) { return sums.back() + i; });
  sums.insert(sums.end(), running.begin(), running.end());
  EXPECT_EQ(sums, vector<int>({1, 2, 4, 7, 11}));

  // The initial elements are kept if the view throws.
  vector<std::string> kept(initial);
  kept.reserve(10);
  const auto throwing = std::views::iota(0, 2) | std::views::transform([](int i) {
                          if (i == 1) {
                            throw std::runtime_error("view");
                          }
                          return std::string("new");
                        });
  EXPECT_THROW(kept.insert(kept.begin(), throwing.begin(), throwing.end()), std::runtime_error);
  ASSERT_GE(kept.size(), initial.size());
  EXPECT_TRUE(std::equal(initial.begin(), initial.end(), kept.begin()));
}
#endif

TYPED_TEST(VectorTest, InputIterators) {
  using VectorType = TypeParam;
  using InputIt = std::istream_iterator<int>;

  std::istringstream constructSs("1 2 3 4 5");
  InputIt first(constructSs);
  InputIt last;
  VectorType v(first, last);
  EXPECT_EQ(v, VectorType({1, 2, 3, 4, 5}));

  std::istringstream assignLessSs("6 7");
  v.assign(InputIt(assignLessSs), InputIt());
  EXPECT_EQ(v, VectorType({6, 7}));

  std::istringstream assignMoreSs("8 9 10 11");
  v.assign(InputIt(assignMoreSs), InputIt());
  EXPECT_EQ(v, VectorType({8, 9, 10, 11}));

  std::istringstream insertMiddleSs("12 13");
  typename VectorType::iterator it = v.insert(v.begin() + 1, InputIt(insertMiddleSs), InputIt());
  EXPECT_EQ(it, v.begin() + 1);
  EXPECT_EQ(v, VectorType({8, 12, 13, 9, 10, 11}));

  std::istringstream insertEndSs("14");
  it = v.insert(v.end(), InputIt(insertEndSs), InputIt());
  EXPECT_EQ(it, v.begin() + 6);
  EXPECT_EQ(v, VectorType({8, 12, 13, 9, 10, 11, 14}));

  std::istringstream insertEmptySs("");
  it = v.insert(v.begin(), InputIt(insertEmptySs), InputIt());
  EXPECT_EQ(it, v.begin());
  EXPECT_EQ(v, VectorType({8, 12, 13, 9, 10, 11, 14}));

#ifdef AMC_NONSTD_FEATURES
  std::istringstream appendSs("15 16");
  v.append(InputIt(appendSs), InputIt());
  EXPECT_EQ(v, VectorType({8, 12, 13, 9, 10, 11, 14, 15, 16}));
#endif

  // Like for std::vector, two values of the same type which is not an iterator (an unscoped enumeration, a double...)
  // are a count and a value: the overloads taking a range of iterators do not participate in overload resolution.
  using RefVector = std::vector<typename VectorType::value_type>;
  RefVector ref(kTwo, kThree);
  VectorType counted(kTwo, kThree);
  EXPECT_EQ(counted, VectorType(ref.begin(), ref.end()));

  ref.assign(kThree, kTwo);
  counted.assign(kThree, kTwo);
  EXPECT_EQ(counted, VectorType(ref.begin(), ref.end()));

  ref.insert(ref.begin() + 1, kTwo, kThree);
  it = counted.insert(counted.begin() + 1, kTwo, kThree);
  EXPECT_EQ(it, counted.begin() + 1);
  EXPECT_EQ(counted, VectorType(ref.begin(), ref.end()));

#ifdef AMC_NONSTD_FEATURES
  ref.insert(ref.end(), kThree, kTwo);
  counted.append(kThree, kTwo);
  EXPECT_EQ(counted, VectorType(ref.begin(), ref.end()));
#endif
}

// Number of elements putting all tested SmallVectors in their dynamic storage state, while fitting in the capacity of
// all tested FixedCapacityVectors
constexpr int kNbElemsLargeState = 12;

template <class VectorType>
VectorType CreateLargeVector() {
  using Type = typename VectorType::value_type;
  VectorType v;
  for (int i = 1; i <= kNbElemsLargeState; ++i) {
    v.push_back(Type(i));
  }
  return v;
}

TYPED_TEST(VectorTest, Shrink) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  VectorType v = CreateLargeVector<VectorType>();
  v.resize(3, Type(42));
  EXPECT_EQ(v, VectorType({1, 2, 3}));

  // Like 'assign', assigning an initializer list keeps the storage: only 'shrink_to_fit' releases it
  const Type* data = v.data();
  const auto capacity = v.capacity();
  v = {4, 5};
  EXPECT_EQ(v, VectorType({4, 5}));
  EXPECT_EQ(v.data(), data);
  EXPECT_EQ(v.capacity(), capacity);
  v = {};
  EXPECT_TRUE(v.empty());
  EXPECT_EQ(v.data(), data);
  EXPECT_EQ(v.capacity(), capacity);

  // An empty vector releases its dynamic storage, if any
  v.clear();
  v.shrink_to_fit();
  EXPECT_EQ(v.capacity(), VectorType().capacity());
  v.push_back(Type(4));
  EXPECT_EQ(v, VectorType{Type(4)});
}

// Like the ones of std::vector, the constructors allocate exactly the capacity of their elements: the growth factor of
// the vectors does not apply to the inline capacity of a SmallVector. A FixedCapacityVector has its fixed capacity.
TYPED_TEST(VectorTest, ConstructorsAllocateExactCapacity) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  constexpr bool kFixedCapacity = std::is_same<typename VectorType::allocator_type, vec::EmptyAlloc>::value;
  const SzType inlineCapacity = VectorType::kInlineCapacity;
  const SzType n = kFixedCapacity ? inlineCapacity : static_cast<SzType>(inlineCapacity + 3);
  VectorType source;
  for (SzType i = 0; i < n; ++i) {
    source.push_back(Type(static_cast<int>(i)));  // grows by the growth factor
  }
  const std::list<Type> list(source.begin(), source.end());

  if constexpr (std::is_default_constructible_v<Type>) {
    EXPECT_EQ(VectorType(n).capacity(), n);
  }
  EXPECT_EQ(VectorType(n, Type(1)).capacity(), n);
  EXPECT_EQ(VectorType(source).capacity(), n);
  EXPECT_EQ(VectorType(source, source.get_allocator()).capacity(), n);
  EXPECT_EQ(VectorType(source.begin(), source.end()).capacity(), n);
  EXPECT_EQ(VectorType(list.begin(), list.end()).capacity(), n);
  const VectorType fromList{1, 2, 3, 4, 5, 6, 7, 8, 9};
  EXPECT_EQ(fromList.capacity(), std::max(SzType{9}, inlineCapacity));
}

TYPED_TEST(VectorTest, SelfAssignment) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  VectorType v{1, 2, 3};
  VectorType& self = v;  // assignment through a reference, avoiding self assignment warnings
  v = self;
  EXPECT_EQ(v, VectorType({1, 2, 3}));
  v = std::move(self);
  EXPECT_EQ(v, VectorType({1, 2, 3}));

  // Copies of one of its elements: beyond the capacity (except for FixedCapacityVector), where the elements are
  // destroyed before the copies are constructed in a new storage, beyond the size, then within the size
  const SzType capacity = v.capacity();
  const SzType count = capacity < v.max_size() ? static_cast<SzType>(capacity + 1) : capacity;
  v.assign(count, v[2]);
  EXPECT_EQ(v, VectorType(count, Type(3)));
  v.assign({1, 2, 3});
  v.assign(SzType(4), v[0]);
  EXPECT_EQ(v, VectorType({1, 1, 1, 1}));
  v.assign({1, 2, 3});
  v.assign(SzType(2), v[1]);
  EXPECT_EQ(v, VectorType({2, 2}));
}

// The value given to assign is not copied on the stack, smaller than these elements, even if it is one of them
TEST(VectorTest, AssignElementsLargerThanTheStack) {
  struct Large {
    char bytes[16U << 20U];
  };
  const std::unique_ptr<Large> pLarge(new Large);
  std::fill_n(pLarge->bytes, sizeof(Large), 'a');
  vector<Large> v;
  v.reserve(2);
  v.assign(1, *pLarge);
  v.assign(2, v[0]);
  EXPECT_EQ(v[0].bytes[0], 'a');
  EXPECT_EQ(v[1].bytes[sizeof(Large) - 1U], 'a');
}

// A negative count of a signed size type is not taken as a smaller size: like the huge count it converts to for
// std::vector, it exceeds max_size() and throws, leaving the vector unchanged.
TYPED_TEST(VectorTest, NegativeCountThrows) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  if (!std::is_signed<SzType>::value) {
    GTEST_SKIP() << "unsigned size type";
  }
  for (SzType count : {static_cast<SzType>(-1), std::numeric_limits<SzType>::min()}) {
    VectorType v{Type(1), Type(2)};
    if constexpr (std::is_default_constructible_v<Type>) {
      EXPECT_THROW(v.resize(count), std::overflow_error);
#ifdef AMC_NONSTD_FEATURES
      EXPECT_THROW(v.append(count), std::overflow_error);
#endif
      EXPECT_THROW(static_cast<void>(VectorType(count)), std::overflow_error);
    }
    EXPECT_THROW(v.resize(count, Type(3)), std::overflow_error);
    EXPECT_THROW(v.reserve(count), std::overflow_error);
    EXPECT_THROW(v.assign(count, Type(3)), std::overflow_error);
    EXPECT_THROW(v.insert(v.begin(), count, Type(3)), std::overflow_error);
#ifdef AMC_NONSTD_FEATURES
    EXPECT_THROW(v.append(count, Type(3)), std::overflow_error);
#endif
    EXPECT_EQ(v, VectorType({1, 2}));
    EXPECT_THROW(static_cast<void>(VectorType(count, Type(3))), std::overflow_error);
  }
}

TYPED_TEST(VectorTest, InsertEmptyRange) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  VectorType v{1, 2, 3};
  const Type kElems[]{4};
  for (int pos = 0; pos <= 3; ++pos) {
    typename VectorType::iterator it = v.insert(v.begin() + pos, std::begin(kElems), std::begin(kElems));
    EXPECT_EQ(it, v.begin() + pos);
    EXPECT_EQ(v, VectorType({1, 2, 3}));
  }
}

// Swaps between all storage states of SmallVectors (inline and dynamic), in both directions
TYPED_TEST(VectorTest, SwapSmallAndLarge) {
  using VectorType = TypeParam;
  const VectorType kSmall{1, 2};
  const VectorType kLarge = CreateLargeVector<VectorType>();
  VectorType v1 = kSmall;
  VectorType v2 = kLarge;
  v1.swap(v2);
  EXPECT_EQ(v1, kLarge);
  EXPECT_EQ(v2, kSmall);
  v1.swap(v2);
  EXPECT_EQ(v1, kSmall);
  EXPECT_EQ(v2, kLarge);
}

TEST(VectorTest, Operators) {
  using VectorType = vector<int>;

  VectorType v1{1, 2, 3};
  VectorType v2{1, 4, 3};
  VectorType v3{1, 4, 3, -4};

  VectorType v4{1, 2, 3};

  EXPECT_EQ(v1, v4);
  EXPECT_NE(v1, v2);

  EXPECT_LT(v1, v2);
  EXPECT_LE(v1, v2);
  EXPECT_LE(v1, v1);
  EXPECT_GT(v3, v1);
  EXPECT_GE(v3, v1);
  EXPECT_GE(v3, v3);

#ifdef AMC_CXX20
  EXPECT_EQ(v1 <=> v1, std::strong_ordering::equal);
  EXPECT_EQ(v1 <=> v2, std::strong_ordering::less);
  EXPECT_EQ(v1 <=> v3, std::strong_ordering::less);
  EXPECT_EQ(v3 <=> v1, std::strong_ordering::greater);
#endif
}

template <typename T>
class VectorLessComparableTest : public ::testing::Test {};

using VectorsOfLessComparableTypes = ::testing::Types<vector<LessComparableType>, SmallVector<LessComparableType, 2>,
                                                      FixedCapacityVector<LessComparableType, 4>>;
TYPED_TEST_SUITE(VectorLessComparableTest, VectorsOfLessComparableTypes, );

// Vectors of elements only providing operator< are comparable (from C++20, with an ordering synthesized from it)
TYPED_TEST(VectorLessComparableTest, ComparisonOperators) {
  using VectorType = TypeParam;
  const VectorType v1{1, 2, 3};
  const VectorType v2{1, 3};
  const VectorType v3{1, 2};
  EXPECT_EQ(v1, VectorType({1, 2, 3}));
  EXPECT_NE(v1, v2);
  EXPECT_LT(v1, v2);
  EXPECT_LE(v3, v1);
  EXPECT_GT(v2, v3);
  EXPECT_GE(v1, v1);
#ifdef AMC_CXX20
  static_assert(std::is_same_v<decltype(v1 <=> v2), std::weak_ordering>, "ordering synthesized from operator<");
  EXPECT_EQ(v1 <=> v2, std::weak_ordering::less);
  EXPECT_EQ(v1 <=> v1, std::weak_ordering::equivalent);
  EXPECT_EQ(v2 <=> v3, std::weak_ordering::greater);
#endif
}

#ifdef AMC_CXX20
template <class T>
using VectorOf = vector<T>;

template <class T>
using SmallVectorOf = SmallVector<T, 3>;

template <class T>
using FixedCapacityVectorOf = FixedCapacityVector<T, 3>;

/// Tells whether the vectors 'Vec' of several element types have the three-way comparison of std::vector.
template <template <class> class Vec>
constexpr bool HasThreeWayComparisonOfStdVector() {
  return HasThreeWayComparisonOf<Vec<int>, std::vector<int>>() &&        // std::strong_ordering
         HasThreeWayComparisonOf<Vec<double>, std::vector<double>>() &&  // std::partial_ordering
         HasThreeWayComparisonOf<Vec<LessComparableType>, std::vector<LessComparableType>>() &&  // weak
         HasThreeWayComparisonOf<Vec<NonComparableType>, std::vector<NonComparableType>>() &&    // none
         HasThreeWayComparisonOf<Vec<Vec<NonComparableType>>, std::vector<std::vector<NonComparableType>>>();
}

// Like the one of std::vector, operator<=> is only defined for elements ordered by operator<=> or operator<: type
// traits tell that vectors of other elements are not three-way comparable, instead of failing to compile.
TEST(VectorTest, ThreeWayComparableLikeStdVector) {
  static_assert(HasThreeWayComparisonOfStdVector<VectorOf>());
  static_assert(HasThreeWayComparisonOfStdVector<SmallVectorOf>());
  static_assert(HasThreeWayComparisonOfStdVector<FixedCapacityVectorOf>());
}

TEST(VectorTest, Erase) {
  using VectorType = vector<int>;

  VectorType v1{1, 2, 3};
  EXPECT_EQ(erase(v1, 2), 1U);
  EXPECT_EQ(v1, VectorType({1, 3}));

  VectorType v2{1, 4, 3};
  EXPECT_EQ(erase(v2, 2), 0U);
  EXPECT_EQ(v2, VectorType({1, 4, 3}));

  VectorType v3{1, 4, 3, -4};
  EXPECT_EQ(erase(v3, 1), 1U);
  EXPECT_EQ(v3, VectorType({4, 3, -4}));

  VectorType v4{1, 2, 3, 1, 2, 3, 4};
  EXPECT_EQ(erase(v4, 3), 2U);
  EXPECT_EQ(v4, VectorType({1, 2, 1, 2, 4}));
}

TEST(VectorTest, EraseIf) {
  using VectorType = vector<int>;

  VectorType v1{1, 2, 3};
  EXPECT_EQ(erase_if(v1, [](int v) { return v > 2; }), 1U);
  EXPECT_EQ(v1, VectorType({1, 2}));

  VectorType v2{1, 4, 3};
  EXPECT_EQ(erase_if(v2, [](int v) { return (v % 2) == 0; }), 1U);
  EXPECT_EQ(v2, VectorType({1, 3}));

  VectorType v3{1, 4, 3, -4};
  EXPECT_EQ(erase_if(v3, [](int v) { return v < 2; }), 2U);
  EXPECT_EQ(v3, VectorType({4, 3}));

  VectorType v4{1, 2, 3, 1, 2, 3, 4};
  EXPECT_EQ(erase_if(v4, [](int v) { return v > 2; }), 3U);
  EXPECT_EQ(v4, VectorType({1, 2, 1, 2}));
}
#endif

// Erasing an empty range must not modify any element, even for types not supporting self move assignment.
template <class VectorType>
void CheckEraseEmptyRange() {
  VectorType v{1, 2, 3};
  for (int pos = 0; pos <= 3; ++pos) {
    typename VectorType::iterator it = v.erase(v.begin() + pos, v.begin() + pos);
    EXPECT_EQ(it, v.begin() + pos);
    EXPECT_EQ(v, VectorType({1, 2, 3}));
  }
}

TEST(VectorTest, EraseEmptyRange) {
  CheckEraseEmptyRange<vector<SelfMoveUnsafeType>>();
  CheckEraseEmptyRange<SmallVector<SelfMoveUnsafeType, 4>>();
  CheckEraseEmptyRange<FixedCapacityVector<SelfMoveUnsafeType, 4>>();
  CheckEraseEmptyRange<vector<ComplexTriviallyRelocatableType>>();
}

template <typename T>
class VectorRefTest : public ::testing::Test {
 public:
  using List = typename std::list<T>;
};

// Same selection principle as 'MyTypes', for larger vectors (no value construction here, hence no need to distinguish
// trivially default constructible types)
typedef ::testing::Types<
    FixedCapacityVector<int32_t, 1000>, FixedCapacityVector<ComplexNonTriviallyRelocatableType, 1000>,
    FixedCapacityVector<ComplexTriviallyRelocatableType, 1000>,

    SmallVector<int32_t, 80>, SmallVector<int32_t, 100, std::allocator<int32_t>>,
    SmallVector<ComplexNonTriviallyRelocatableType, 120>, SmallVector<ComplexTriviallyRelocatableType, 130>,

    vector<int32_t>, vector<ComplexNonTriviallyRelocatableType>,
    vector<ComplexTriviallyRelocatableType, std::allocator<ComplexTriviallyRelocatableType>>,
    vector<NonTriviallyRelocatableType, std::allocator<NonTriviallyRelocatableType>, uint64_t>>
    MyTypesForRef;
TYPED_TEST_SUITE(VectorRefTest, MyTypesForRef, );

template <class T, class A, class S, class G, S N>
inline bool operator==(const Vector<T, A, S, G, N>& lhs, const typename std::vector<T>& rhs) {
  return lhs.size() == rhs.size() && std::equal(lhs.begin(), lhs.end(), rhs.begin());
}

TYPED_TEST(VectorRefTest, CompareToRefVector) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  using RefVecType = typename std::vector<Type>;

  VectorType v(100U, 2);
  RefVecType r(100U, 2);
  EXPECT_EQ(v, r);

  std::array<Type, 200U> kTab;
  std::iota(kTab.begin(), kTab.end(), 0);
  for (int i = 10, s = 19; i < 100; i += 7, s += 3) {
    v.insert(std::min(v.begin() + i, v.end()), static_cast<SzType>(s), static_cast<Type>(s));
    r.insert(std::min(r.begin() + i, r.end()), static_cast<typename RefVecType::size_type>(s), static_cast<Type>(s));
    EXPECT_EQ(v, r);
    v.erase(v.begin(), v.begin() + s);
    r.erase(r.begin(), r.begin() + s);
    EXPECT_EQ(v, r);

    if (i % 4 == 0) {
      v.shrink_to_fit();
      r.shrink_to_fit();
      EXPECT_EQ(v, r);
    }

    v.insert(std::max(v.begin(), v.end() - i), kTab.begin() + s, kTab.end() - s);
    r.insert(std::max(r.begin(), r.end() - i), kTab.begin() + s, kTab.end() - s);
    EXPECT_EQ(v, r);
    v.erase(v.begin() + 3, v.begin() + 3 + (kTab.size() - 2 * s));
    r.erase(r.begin() + 3, r.begin() + 3 + (kTab.size() - 2 * s));
    EXPECT_EQ(v, r);
  }
}

TEST(VectorTest, CustomOperations) {
  constexpr uint32_t kStaticSize = 15;
  using IntVectorType = FixedCapacityVector<int, kStaticSize>;
  using OtherVectorType = FixedCapacityVector<NonTriviallyRelocatableType, 42>;

#ifdef AMC_ASAN_ANNOTATIONS
  // its destructor unpoisons its inline storage (see the AddressSanitizer annotations)
  static_assert(!std::is_trivially_destructible<IntVectorType>::value,
                "FixedCapacityVector with inline elements has a destructor with the AddressSanitizer annotations");
#else
  static_assert(std::is_trivially_destructible<IntVectorType>::value,
                "FixedCapacityVector of a trivially copyable type should be trivially destructible");
#endif
  static_assert(std::is_trivially_destructible<FixedCapacityVector<int, 0>>::value,
                "FixedCapacityVector without capacity of a trivially copyable type should be trivially destructible");
  static_assert(!std::is_trivially_destructible<OtherVectorType>::value,
                "FixedCapacityVector of a non trivially copyable type should not be trivially destructible");
  static_assert(!std::is_trivially_destructible<FixedCapacityVector<NonTriviallyRelocatableType, 0>>::value, "");
  static_assert(!std::is_trivially_destructible<SmallVector<int, 10>>::value,
                "SmallVector should not be trivially destructible");

  static_assert(is_trivially_relocatable<IntVectorType>::value, "FixedCapacityVector should be trivially relocatable");
  static_assert(is_trivially_relocatable<SmallVector<int, 0>>::value,
                "SmallVector without inline storage should be trivially relocatable");
  static_assert(is_trivially_relocatable<vector<NonTriviallyRelocatableType>>::value,
                "vector should be trivially relocatable");
  static_assert(is_trivially_relocatable<SmallVector<int, 10>>::value,
                "SmallVector with inline storage should be trivially relocatable if T is");

  // Vectors with a dynamic storage are only trivially relocatable if their allocator is
  static_assert(is_trivially_relocatable<std::allocator<int>>::value, "std::allocator should be trivially relocatable");
  static_assert(is_trivially_relocatable<vector<int, std::allocator<int>>>::value, "");
  static_assert(is_trivially_relocatable<SmallVector<int, 10, std::allocator<int>>>::value, "");
  static_assert(is_trivially_relocatable<vector<int, ArenaAllocatorOf<int>>>::value, "");
  static_assert(is_trivially_relocatable<SmallVector<int, 10, PropagatingArenaAllocator<int>>>::value, "");
  static_assert(is_trivially_relocatable<BasicAllocatorWrapper<int, TriviallyRelocatableBasicAllocator>>::value,
                "BasicAllocatorWrapper should be trivially relocatable if its basic allocator is");
  static_assert(!is_trivially_relocatable<BasicAllocatorWrapper<int, SelfAddressBasicAllocator>>::value, "");
  static_assert(!is_trivially_relocatable<vector<int, SelfAddressAllocator<int>>>::value,
                "vector should not be trivially relocatable if its allocator is not");
  static_assert(!is_trivially_relocatable<SmallVector<int, 0, SelfAddressAllocator<int>>>::value, "");
  static_assert(!is_trivially_relocatable<SmallVector<int, 10, SelfAddressAllocator<int>>>::value,
                "SmallVector should not be trivially relocatable if its allocator is not");
  static_assert(!is_trivially_relocatable<vector<int, BasicAllocatorWrapper<int, SelfAddressBasicAllocator>>>::value,
                "");
  static_assert(!is_trivially_relocatable<SmallVector<NonTriviallyRelocatableType, 10>>::value, "");

  EXPECT_EQ(IntVectorType().capacity(), kStaticSize);
  EXPECT_EQ(OtherVectorType().max_size(), 42U);
  IntVectorType v;
  v = {3, 3, 3, 3, 3};
  ChecksAgainstTab(v, {3, 3, 3, 3, 3});

  v = IntVectorType({2, 2, 2});
  ChecksAgainstTab(v, {2, 2, 2});

  IntVectorType v1 = v;
  v1[1] = 3;
  EXPECT_LT(v, v1);
  EXPECT_GT(v1, v);
  v1[1] = 2;
  EXPECT_LE(v, v1);
  EXPECT_GE(v1, v);

  // not the constant kStaticSize + 1, with which MSVC warns in Release about the overrun of 'v' (C4789) by the elements
  // that assign does not write: it does not know that the capacity is kStaticSize, which makes assign throw before
  const auto tooManyElements = static_cast<IntVectorType::size_type>(v.capacity() + 1U);
  EXPECT_THROW(v.assign(tooManyElements, 0), std::out_of_range);

  FixedCapacityVector<int, 10, vec::UncheckedGrowingPolicy> v2(6U);
#ifndef NDEBUG
  EXPECT_DEATH(v2.insert(v2.begin() + 3, 6U, 10), "");
#endif

  IntVectorType throwingV(kStaticSize);
  EXPECT_EQ(std::accumulate(throwingV.begin(), throwingV.end(), 0U), 0U);

  EXPECT_THROW(throwingV.assign(tooManyElements, 0), std::out_of_range);

  EXPECT_EQ(v.insert(v.begin() + 2, {18, 18, 18}), v.begin() + 2);
  {
    ChecksAgainstTab(v, {2, 2, 18, 18, 18, 2});
    const int kTab[]{2, 2, 18, 17, 18, 2};
    EXPECT_EQ(v.insert(v.begin() + 4, kTab + 1, kTab + 4), v.begin() + 4);
    ChecksAgainstTab(v, {2, 2, 18, 18, 2, 18, 17, 18, 2});
    const int kTab2[]{2, 18, 18, 2, 18, 17, 18};
    EXPECT_THROW(v.insert(v.begin(), kTab2, kTab2 + 7), std::out_of_range);
    v.erase(v.begin() + 1, v.begin() + 2);
    v.insert(v.begin(), kTab2 + 2, kTab2 + 4);
    ChecksAgainstTab(v, {18, 2, 2, 18, 18, 2, 18, 17, 18, 2});
  }
}

// A FixedCapacityVector without capacity is always empty: any growth goes through its growing policy.
TEST(VectorTest, FixedCapacityVectorWithoutCapacity) {
  using VectorType = FixedCapacityVector<int, 0>;
  using SizeType = VectorType::size_type;
  static_assert(is_trivially_relocatable<VectorType>::value, "");
  VectorType v;
  EXPECT_TRUE(v.empty());
  EXPECT_EQ(v.capacity(), 0U);
  EXPECT_EQ(v.max_size(), 0U);
  EXPECT_EQ(v.begin(), v.end());
  v.reserve(0);
  v.resize(0);
  v.shrink_to_fit();
  v.insert(v.begin(), SizeType{0}, 1);
  EXPECT_THROW(v.push_back(1), std::out_of_range);
  EXPECT_THROW(v.emplace(v.begin(), 1), std::out_of_range);
  EXPECT_THROW(v.insert(v.begin(), SizeType{2}, 1), std::out_of_range);
  EXPECT_THROW(v.reserve(1), std::out_of_range);
  EXPECT_THROW(v.resize(1), std::out_of_range);
  EXPECT_EQ(v.try_push_back(1), nullptr);
  VectorType copy(v);
  VectorType moved(std::move(copy));
  moved = v;
  moved.swap(v);
  EXPECT_EQ(moved, v);
  EXPECT_TRUE(v.empty());

  FixedCapacityVector<std::string, 0> strings;
  EXPECT_THROW(strings.emplace_back("abc"), std::out_of_range);
  EXPECT_THROW((inplace_vector<int, 0>().push_back(1)), std::bad_alloc);
}

/// Type in which a FixedCapacityVector of size type 'SizeType' and capacity 'N' stores its size and capacity
template <class SizeType, std::uintmax_t N>
using StoredSizeType = typename vec::BaseGrowingPolicy<vec::ExceptionGrowingPolicy, SizeType, N>::type::StoredSizeType;

// A FixedCapacityVector whose size type is larger than the smallest unsigned type holding N, like inplace_vector (whose
// size type is std::size_t, like the one of std::inplace_vector), stores its size and capacity in the smaller type, but
// at least in a std::uint16_t (a std::uint8_t, a character type, would alias the elements): with elements aligned on 4
// bytes or more, it is as small as with the default size type. Its counts are checked as values of its size type,
// before any narrowing.
TEST(VectorTest, FixedCapacityVectorStoresSmallestSizeType) {
  static_assert(std::is_same<inplace_vector<int, 4>::size_type, std::size_t>::value, "");
  static_assert(std::is_same<StoredSizeType<std::size_t, 4>, uint16_t>::value, "");
  static_assert(std::is_same<StoredSizeType<std::size_t, 300>, uint16_t>::value, "");
  static_assert(std::is_same<StoredSizeType<std::size_t, 70000>, uint32_t>::value, "");
  static_assert(std::is_same<StoredSizeType<uint16_t, 200>, uint16_t>::value, "");
  static_assert(std::is_same<StoredSizeType<uint8_t, 200>, uint8_t>::value, "");  // the default size type is kept
  using FixedCapacityVectorChar3 = FixedCapacityVector<char, 3, vec::BadAllocGrowingPolicy, uint16_t>;
  using FixedCapacityVectorChar0 = FixedCapacityVector<char, 0, vec::BadAllocGrowingPolicy, uint16_t>;
  static_assert(sizeof(inplace_vector<int, 4>) == sizeof(FixedCapacityVector<int, 4>), "");
  static_assert(sizeof(inplace_vector<char, 300>) == sizeof(FixedCapacityVector<char, 300>), "");
  static_assert(sizeof(inplace_vector<char, 3>) == sizeof(FixedCapacityVectorChar3), "");
  static_assert(sizeof(inplace_vector<char, 0>) == sizeof(FixedCapacityVectorChar0), "");
  static_assert(sizeof(FixedCapacityVector<int, 10, vec::ExceptionGrowingPolicy, uint32_t>) ==
                    sizeof(FixedCapacityVector<int, 10>),
                "");
#ifndef AMC_ASAN_ANNOTATIONS
  static_assert(std::is_trivially_destructible<inplace_vector<int, 4>>::value, "");
#endif
  static_assert(is_trivially_relocatable<inplace_vector<int, 4>>::value, "");

  using VectorType = inplace_vector<uint32_t, 300>;  // size and capacity stored in a uint16_t
  VectorType v;
  EXPECT_EQ(v.capacity(), 300U);
  EXPECT_EQ(v.max_size(), 300U);
  for (uint32_t i = 0; i < 300U; ++i) {
    v.push_back(i);
  }
  EXPECT_EQ(v.size(), 300U);
  EXPECT_EQ(v.try_push_back(1), nullptr);
  EXPECT_THROW(v.push_back(1), std::bad_alloc);
  // counts which would wrap around to a smaller value in a uint16_t
  constexpr std::size_t kWrappingCount = static_cast<std::size_t>(1) << 16;
  EXPECT_THROW(v.resize(kWrappingCount + 1), std::bad_alloc);
  EXPECT_THROW(v.reserve(kWrappingCount), std::bad_alloc);
  EXPECT_THROW(v.insert(v.begin(), kWrappingCount, 1U), std::bad_alloc);
  EXPECT_THROW(static_cast<void>(VectorType(kWrappingCount + 2, 1U)), std::bad_alloc);
  EXPECT_EQ(v.size(), 300U);

  VectorType other(v.begin() + 100, v.end());
  EXPECT_EQ(other.size(), 200U);
  v.swap(other);
  EXPECT_EQ(v.size(), 200U);
  EXPECT_EQ(other.size(), 300U);
  EXPECT_EQ(v.front(), 100U);
  v.erase(v.begin(), v.begin() + 50);
  v.insert(v.begin(), 150, 7U);
  EXPECT_EQ(v.size(), 300U);
  EXPECT_EQ(v[149], 7U);
  EXPECT_EQ(v[150], 150U);
  other = std::move(v);
  EXPECT_EQ(other.size(), 300U);
  EXPECT_TRUE(v.empty());
}

/// Growing policy of a program, which may be final: the vectors do not derive from it.
struct FinalGrowingPolicy final {
  static void Check(std::uintmax_t capacity, std::uintmax_t maxCapacity) {
    if (maxCapacity < capacity) {
      throw std::length_error("FinalGrowingPolicy");
    }
  }
};

TEST(VectorTest, FixedCapacityVectorFinalGrowingPolicy) {
  FixedCapacityVector<int, 4, FinalGrowingPolicy> v{1, 2, 3, 4};
  EXPECT_THROW(v.push_back(5), std::length_error);
  // size and capacity stored in a smaller type than the size type
  FixedCapacityVector<int, 4, FinalGrowingPolicy, std::size_t> wide(v.begin(), v.end());
  EXPECT_THROW(wide.insert(wide.begin(), 0), std::length_error);
  EXPECT_THROW(wide.reserve(5), std::length_error);
  EXPECT_EQ(wide, decltype(wide)({1, 2, 3, 4}));
}

#ifdef AMC_CXX23
TEST(VectorTest, AppendRange) {
  using IntVectorType = SmallVector<int, 4>;
  IntVectorType v{1, 2, 3};
  std::list<int> l{4, 5, 6};
  v.append_range(l);
  EXPECT_EQ(v, IntVectorType({1, 2, 3, 4, 5, 6}));
  v.append_range(std::vector<int>{7, 8, 9, 10, 11});
  EXPECT_EQ(v, IntVectorType({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}));
}

TEST(VectorTest, InsertRange) {
  using IntVectorType = SmallVector<int, 4>;
  IntVectorType v{1, 2, 3};
  std::list<int> l{4, 5, 6};
  v.insert_range(v.begin() + 1, l);
  EXPECT_EQ(v, IntVectorType({1, 4, 5, 6, 2, 3}));
  v.insert_range(v.end(), std::vector<int>{7, 8, 9, 10, 11});
  EXPECT_EQ(v, IntVectorType({1, 4, 5, 6, 2, 3, 7, 8, 9, 10, 11}));
}

TEST(VectorTest, TryAppendRangeInputIterator) {
  using IntVectorType = FixedCapacityVector<int, 5>;
  IntVectorType v{1, 2, 3};
  std::list<int> rg{4, 5, 6};
  EXPECT_EQ(v.try_append_range(rg), std::next(rg.begin(), 2));
}

TEST(VectorTest, TryAppendRangeRandomAccessIterator) {
  using IntVectorType = FixedCapacityVector<int, 5>;
  IntVectorType v{1, 2, 3};
  std::vector<int> rg{4, 5, 6, 7};
  EXPECT_EQ(v.try_append_range(rg), rg.begin() + 2);
}

TEST(VectorTest, TryAppendRangeInputIteratorConstructElements) {
  using ValueType = ComplexNonTriviallyRelocatableType;
  using VectorType = FixedCapacityVector<ValueType, 3>;
  std::list<ValueType> rg{1, 2, 3, 4};
  VectorType v{0};

  TypeStats& stats = TypeStats::_stats;
  stats = TypeStats();
  stats.start();
  EXPECT_EQ(v.try_append_range(rg), std::next(rg.begin(), 2));
  stats.end();

  EXPECT_EQ(stats._nbCopyAssignments, 0U);
  EXPECT_EQ(stats._nbMoveAssignments, 0U);
  EXPECT_EQ(stats._nbCopyConstructs, 2U);
  EXPECT_EQ(v, VectorType({0, 1, 2}));
}

// try_append_range appends elements up to the capacity, even if the size of the range does not fit in size_type, or if
// the range is not sized, not common or a non borrowed rvalue.
TYPED_TEST(VectorTest, TryAppendRangeUpToCapacity) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SizeType = typename VectorType::size_type;
  VectorType v;
  v.push_back(Type(1));
  v.reserve(10U);
  const std::size_t capacity = static_cast<std::size_t>(v.capacity());

  // 256 elements do not fit in an 8 bits size_type
  const std::vector<int> rg(256, 7);
  std::vector<int>::const_iterator it = v.try_append_range(rg);
  EXPECT_EQ(static_cast<std::size_t>(it - rg.begin()), capacity - 1U);
  EXPECT_EQ(static_cast<std::size_t>(v.size()), capacity);
  EXPECT_TRUE(std::all_of(v.begin() + 1, v.end(), [](const Type& e) { return e == Type(7); }));

  // unbounded, hence not sized and not common, random access range
  v.clear();
  auto iotaIt = v.try_append_range(std::views::iota(0));
  EXPECT_EQ(static_cast<std::size_t>(*iotaIt), capacity);
  EXPECT_EQ(static_cast<std::size_t>(v.size()), capacity);
  for (std::size_t i = 0; i < capacity; ++i) {
    EXPECT_EQ(v[static_cast<SizeType>(i)], Type(static_cast<int>(i)));
  }

  // non borrowed rvalue range: returns std::ranges::dangling
  v.clear();
  std::ranges::dangling dangling = v.try_append_range(std::vector<int>{3, 4});
  (void)dangling;
  EXPECT_EQ(v, VectorType({3, 4}));
}

// append_range, assign_range and insert_range accept ranges that are not common (whose end is a sentinel of another
// type than their iterator), forward or single pass input ones.
template <class VectorType>
void CheckRangesMethodsNonCommonRanges() {
  using Type = typename VectorType::value_type;
  const auto toType = std::views::transform([](int i) { return Type(i); });
  auto upTo3 = std::views::iota(1) | std::views::take_while([](int i) { return i <= 3; }) | toType;
  static_assert(std::ranges::forward_range<decltype(upTo3)> && !std::ranges::common_range<decltype(upTo3)>);
  VectorType v;
  v.append_range(upTo3);
  EXPECT_EQ(v, VectorType({1, 2, 3}));
  v.insert_range(v.begin() + 1, upTo3);
  EXPECT_EQ(v, VectorType({1, 1, 2, 3, 2, 3}));
  v.assign_range(upTo3);
  EXPECT_EQ(v, VectorType({1, 2, 3}));

  std::istringstream ss1("4 5");
  v.append_range(std::views::istream<int>(ss1) | toType);
  EXPECT_EQ(v, VectorType({1, 2, 3, 4, 5}));
  std::istringstream ss2("6 7");
  v.insert_range(v.begin() + 1, std::views::istream<int>(ss2) | toType);
  EXPECT_EQ(v, VectorType({1, 6, 7, 2, 3, 4, 5}));
  std::istringstream ss3("8 9");
  v.assign_range(std::views::istream<int>(ss3) | toType);
  EXPECT_EQ(v, VectorType({8, 9}));
}

TEST(VectorTest, RangesMethodsNonCommonRanges) {
  CheckRangesMethodsNonCommonRanges<FixedCapacityVector<int, 10>>();
  CheckRangesMethodsNonCommonRanges<SmallVector<int, 4>>();
  CheckRangesMethodsNonCommonRanges<vector<ComplexNonTriviallyRelocatableType>>();
}

#ifdef __cpp_lib_ranges_as_rvalue
// The elements of a range of rvalues are moved, not copied.
TEST(VectorTest, RangesMethodsMoveRvalues) {
  using VectorType = vector<std::unique_ptr<int>>;
  auto makePtrs = [](int first) {
    std::vector<std::unique_ptr<int>> ptrs;
    ptrs.push_back(std::make_unique<int>(first));
    ptrs.push_back(std::make_unique<int>(first + 1));
    return ptrs;
  };
  VectorType v;
  auto ptrs = makePtrs(1);
  v.append_range(ptrs | std::views::as_rvalue);
  EXPECT_FALSE(ptrs.front());
  ptrs = makePtrs(3);
  v.insert_range(v.begin() + 1, ptrs | std::views::as_rvalue);
  ptrs = makePtrs(5);
  v.assign_range(ptrs | std::views::as_rvalue);
  ASSERT_EQ(v.size(), 2U);
  EXPECT_EQ(*v[0], 5);
  EXPECT_EQ(*v[1], 6);
  EXPECT_FALSE(ptrs.back());
}
#endif

#endif

TEST(VectorTest, TryEmplacePushBack) {
  using VectorType = FixedCapacityVector<Foo, 4>;
  VectorType v;
  // Like for C++26 std::inplace_vector, the 'try_' methods return a pointer (null when the vector is full), the
  // 'unchecked_' ones a reference
  static_assert(std::is_same<decltype(v.try_push_back(std::declval<const Foo&>())), Foo*>::value, "");
  static_assert(std::is_same<decltype(v.try_push_back(Foo())), Foo*>::value, "");
  static_assert(std::is_same<decltype(v.try_emplace_back(1)), Foo*>::value, "");
  static_assert(std::is_same<decltype(v.unchecked_push_back(std::declval<const Foo&>())), Foo&>::value, "");
  static_assert(std::is_same<decltype(v.unchecked_push_back(Foo())), Foo&>::value, "");
  static_assert(std::is_same<decltype(v.unchecked_emplace_back(1)), Foo&>::value, "");
  for (int i = 0; i < 10; ++i) {
    VectorType::pointer p;
    if (i % 2 == 0) {
      if (i == 0) {
        p = &v.unchecked_push_back(i);
      } else {
        p = v.try_emplace_back(i);
      }

    } else {
      p = v.try_push_back(i);
    }
    if (i < 4) {
      EXPECT_EQ(p, &v.back());
      EXPECT_EQ(*p, i);
    } else {
      EXPECT_EQ(p, nullptr);
    }
    EXPECT_EQ(v.size(), static_cast<uint32_t>(std::min(i + 1, 4)));
  }
}

TEST(VectorTest, TryUncheckedPushBackConstructElements) {
  using ValueType = ComplexNonTriviallyRelocatableType;
  using VectorType = FixedCapacityVector<ValueType, 4>;
  const ValueType lvalue(42);
  VectorType v;

  TypeStats& stats = TypeStats::_stats;
  stats = TypeStats();
  stats.start();
  EXPECT_NE(v.try_push_back(lvalue), nullptr);
  EXPECT_NE(v.try_push_back(ValueType(43)), nullptr);
  const ValueType& copy = v.unchecked_push_back(lvalue);
  const ValueType& moved = v.unchecked_push_back(ValueType(44));
  EXPECT_EQ(v.try_push_back(lvalue), nullptr);
  stats.end();

  EXPECT_EQ(stats._nbCopyAssignments, 0U);
  EXPECT_EQ(stats._nbMoveAssignments, 0U);
  EXPECT_EQ(stats._nbCopyConstructs, 2U);
  EXPECT_EQ(stats._nbMoveConstructs, 2U);
  EXPECT_EQ(v, VectorType({42, 43, 42, 44}));
  EXPECT_EQ(&copy, &v[2]);
  EXPECT_EQ(&moved, &v[3]);
}

TEST(VectorTest, NonCopyableType) {
  using NonCopyableTypeVectorType = SmallVector<NonCopyableType, 6>;
  NonCopyableTypeVectorType v(6);
  EXPECT_EQ(v.front(), NonCopyableType());
  EXPECT_EQ(v.back(), NonCopyableType());
  v.resize(7);
  EXPECT_EQ(v[6], NonCopyableType());
  v.resize(2);
  EXPECT_EQ(v.size(), 2U);

  v.emplace_back(1);
  EXPECT_EQ(v.back(), NonCopyableType(1));
}

template <class VecType>
bool UsesInlineStorage(const VecType& v) {
  const char* first = reinterpret_cast<const char*>(std::addressof(v));
  const char* data = reinterpret_cast<const char*>(v.data());
  return first <= data && data < first + sizeof(VecType);
}

// A small SmallVector has its inline capacity, and a large one always has a larger capacity.
template <class VecType>
void ExpectInlineCapacityInvariant(const VecType& v) {
  if (UsesInlineStorage(v)) {
    EXPECT_EQ(v.capacity(), VecType::kInlineCapacity);
  } else {
    EXPECT_GT(v.capacity(), VecType::kInlineCapacity);
  }
}

#ifdef AMC_NONSTD_FEATURES
TEST(VectorTest, CustomSwap) {
  using ObjType = NonTriviallyRelocatableType;
  using Bar7Vector = FixedCapacityVector<ObjType, 7>;
  using Bar10Vector = FixedCapacityVector<ObjType, 10>;
  using Bar6Vector = SmallVector<ObjType, 6>;
  using BarVector = vector<ObjType>;
  Bar7Vector bar7(3U);
  Bar10Vector bar10(7U);
  EXPECT_EQ(bar7.capacity(), 7U);
  bar7.swap2(bar10);
  EXPECT_EQ(bar7.size(), 7U);
  bar10.shrink_to_fit();
  EXPECT_EQ(bar10.size(), 3U);
  EXPECT_EQ(bar10.capacity(), 10U);

  Bar6Vector bar6;
  EXPECT_EQ(bar6.capacity(), 6U);
  bar6.swap2(bar7);
  EXPECT_GE(bar6.capacity(), 7U);
  EXPECT_EQ(bar6.size(), 7U);
  EXPECT_TRUE(bar7.empty());
  bar7.swap2(bar6);
  EXPECT_EQ(bar7.size(), 7U);
  EXPECT_TRUE(bar6.empty());
  bar6.shrink_to_fit();
  EXPECT_EQ(bar6.capacity(), 6U);

  BarVector bar(5, 37);
  // to force compilation of all possible template combinations
  bar.swap2(bar6);
  EXPECT_EQ(bar6, Bar6Vector(5, 37));
  EXPECT_TRUE(bar.empty());
  bar6.swap2(bar);
  EXPECT_EQ(bar, BarVector(5, 37));
  EXPECT_TRUE(bar6.empty());

  bar.swap2(bar7);

  bar7.swap2(bar);

  vector<ObjType, std::allocator<ObjType>, int32_t> barvec2(4, 56);

  bar.swap2(barvec2);
  barvec2.swap2(bar);
  bar7.swap2(barvec2);
  barvec2.swap2(bar7);
  bar6.swap2(barvec2);
  barvec2.swap2(bar6);

  SmallVector<ObjType, 6, std::allocator<ObjType>, int16_t> bar62(2, 62);
  bar.swap2(bar62);
  bar62.swap2(bar);
  bar7.swap2(bar62);
  bar62.swap2(bar7);
  bar6.swap2(bar62);
  bar62.swap2(bar6);

  bar.swap2(barvec2);
  barvec2.swap2(bar);
  bar7.swap2(barvec2);
  barvec2.swap2(bar7);
  bar6.swap2(barvec2);
  barvec2.swap2(bar6);
}

// swap2 of vectors with different size types: dynamic storages can be exchanged only if each capacity fits in the size
// type of the other vector. Otherwise, elements are swapped one by one if sizes fit, or swap2 throws.
template <class SmallSizeTypeVec, class LargeSizeTypeVec>
void CheckSwap2DifferentSizeTypes() {
  static_assert(std::is_same<typename SmallSizeTypeVec::size_type, uint8_t>::value, "");
  std::vector<int> values(10);
  std::iota(values.begin(), values.end(), 0);
  {
    // capacity of 'largeSizeVec' does not fit in the size type of 'smallSizeVec'
    SmallSizeTypeVec smallSizeVec;
    LargeSizeTypeVec largeSizeVec(values.begin(), values.end());
    largeSizeVec.reserve(1000);
    smallSizeVec.swap2(largeSizeVec);
    EXPECT_EQ(smallSizeVec, SmallSizeTypeVec(values.begin(), values.end()));
    EXPECT_TRUE(largeSizeVec.empty());
    EXPECT_EQ(largeSizeVec.capacity(), 1000U);
    largeSizeVec.swap2(smallSizeVec);
    EXPECT_EQ(largeSizeVec, LargeSizeTypeVec(values.begin(), values.end()));
    EXPECT_TRUE(smallSizeVec.empty());
  }
  {
    // size of 'largeSizeVec' does not fit in the size type of 'smallSizeVec': vectors should not be modified
    SmallSizeTypeVec smallSizeVec(values.begin(), values.end());
    LargeSizeTypeVec largeSizeVec(300, 42);
    EXPECT_THROW(smallSizeVec.swap2(largeSizeVec), std::overflow_error);
    EXPECT_THROW(largeSizeVec.swap2(smallSizeVec), std::overflow_error);
    EXPECT_EQ(smallSizeVec, SmallSizeTypeVec(values.begin(), values.end()));
    EXPECT_EQ(largeSizeVec, LargeSizeTypeVec(300, 42));
  }
  {
    // capacities fit in the size type of each other: dynamic storages are exchanged
    SmallSizeTypeVec smallSizeVec(values.begin(), values.end());
    smallSizeVec.reserve(100);
    LargeSizeTypeVec largeSizeVec(5, 42);
    largeSizeVec.reserve(50);
    const int* smallData = smallSizeVec.data();
    const int* largeData = largeSizeVec.data();
    smallSizeVec.swap2(largeSizeVec);
    EXPECT_EQ(smallSizeVec.data(), largeData);
    EXPECT_EQ(largeSizeVec.data(), smallData);
    EXPECT_EQ(smallSizeVec, SmallSizeTypeVec(5, 42));
    EXPECT_EQ(largeSizeVec, LargeSizeTypeVec(values.begin(), values.end()));
    EXPECT_EQ(smallSizeVec.capacity(), 50U);
    EXPECT_EQ(largeSizeVec.capacity(), 100U);
  }
}

TEST(VectorTest, Swap2DifferentSizeTypes) {
  using Alloc = amc::allocator<int>;
  CheckSwap2DifferentSizeTypes<vector<int, Alloc, uint8_t>, vector<int, Alloc, uint32_t>>();
  CheckSwap2DifferentSizeTypes<SmallVector<int, 4, Alloc, uint8_t>, vector<int, Alloc, uint32_t>>();
  CheckSwap2DifferentSizeTypes<vector<int, Alloc, uint8_t>, SmallVector<int, 4, Alloc, uint32_t>>();
  CheckSwap2DifferentSizeTypes<SmallVector<int, 4, Alloc, uint8_t>, SmallVector<int, 8, Alloc, uint32_t>>();
}

// swap2 deeply swapping the elements of a small SmallVector should keep it small, with its elements inline, as swap2
// exchanging the dynamic storages of large vectors should keep them large, whatever their sizes and capacities.
template <class OtherVec>
void CheckSwap2SmallVectorStates() {
  using SV = SmallVector<int, 2>;
  {
    SV sv{1};
    OtherVec o{2, 3};
    sv.swap2(o);
    EXPECT_TRUE(UsesInlineStorage(sv));
    EXPECT_EQ(sv, SV({2, 3}));
    EXPECT_EQ(sv.capacity(), 2U);
    EXPECT_EQ(o, OtherVec{1});
    o.swap2(sv);
    EXPECT_TRUE(UsesInlineStorage(sv));
    EXPECT_EQ(sv, SV{1});
    EXPECT_EQ(o, OtherVec({2, 3}));
    sv.push_back(4);
    EXPECT_TRUE(UsesInlineStorage(sv));
    sv.push_back(5);
    EXPECT_FALSE(UsesInlineStorage(sv));
    EXPECT_EQ(sv, SV({1, 4, 5}));
  }
  {
    SV sv{1, 2};
    OtherVec o{3};
    o.swap2(sv);
    EXPECT_TRUE(UsesInlineStorage(sv));
    EXPECT_EQ(sv, SV{3});
    EXPECT_EQ(sv.capacity(), 2U);
    EXPECT_EQ(o, OtherVec({1, 2}));
    sv.push_back(4);
    EXPECT_TRUE(UsesInlineStorage(sv));
    EXPECT_EQ(sv, SV({3, 4}));
  }
}

TEST(VectorTest, Swap2SmallVectorStates) {
  CheckSwap2SmallVectorStates<FixedCapacityVector<int, 2>>();
  CheckSwap2SmallVectorStates<SmallVector<int, 3>>();
  CheckSwap2SmallVectorStates<vector<int>>();

  // large vectors exchanging their dynamic storages, the capacity of each being smaller than the size of the other
  using SV = SmallVector<int, 2>;
  const std::initializer_list<int> values{1, 2, 3, 4, 5, 6, 7, 8};
  {
    SV sv(values);
    vector<int> v{9, 10, 11};
    v.shrink_to_fit();
    sv.swap2(v);
    EXPECT_EQ(sv, SV({9, 10, 11}));
    EXPECT_EQ(sv.capacity(), 3U);
    EXPECT_EQ(v, vector<int>(values));
    v.swap2(sv);
    EXPECT_EQ(sv, SV(values));
    EXPECT_EQ(v, vector<int>({9, 10, 11}));
  }
  {
    SV sv(values);
    SmallVector<int, 1> o{9, 10, 11};
    o.shrink_to_fit();
    sv.swap2(o);
    EXPECT_EQ(sv, SV({9, 10, 11}));
    EXPECT_EQ(sv.capacity(), 3U);
    EXPECT_EQ(o, (SmallVector<int, 1>(values)));
    o.swap2(sv);
    EXPECT_EQ(sv, SV(values));
    EXPECT_EQ(o, (SmallVector<int, 1>{9, 10, 11}));
  }
}

// swap2 only gives a SmallVector a dynamic storage larger than its inline capacity: otherwise, elements are swapped one
// by one, as with a vector without storage.
TEST(VectorTest, Swap2SmallVectorOnlyTakesStorageLargerThanInline) {
  using SV = SmallVector<int, 4>;
  const std::initializer_list<int> values{1, 2, 3, 4, 5, 6};
  for (uint32_t capacity = 0; capacity <= 6; ++capacity) {
    for (int fromSmallVector = 0; fromSmallVector < 2; ++fromSmallVector) {
      SV sv(values);
      sv.reserve(8);
      vector<int> v;
      v.reserve(capacity);
      for (int i = 0; i < static_cast<int>(capacity) && i < 3; ++i) {
        v.push_back(10 + i);
      }
      const SV expected(v.begin(), v.end());
      const int* svData = sv.data();
      const int* vData = v.data();
      if (fromSmallVector == 1) {
        sv.swap2(v);
      } else {
        v.swap2(sv);
      }
      EXPECT_EQ(sv, expected);
      EXPECT_EQ(v, vector<int>(values));
      ExpectInlineCapacityInvariant(sv);
      EXPECT_FALSE(UsesInlineStorage(sv));
      if (capacity > 4U) {
        EXPECT_EQ(sv.data(), vData);
        EXPECT_EQ(v.data(), svData);
        EXPECT_EQ(sv.capacity(), capacity);
      } else {
        EXPECT_EQ(sv.data(), svData);
        EXPECT_EQ(sv.capacity(), 8U);
      }
    }
  }

  // between large SmallVectors of different inline capacities
  for (uint32_t capacity = 4; capacity <= 9; capacity += 5) {
    for (int fromLargerInline = 0; fromLargerInline < 2; ++fromLargerInline) {
      SmallVector<int, 8> sv8(10, 1);
      SmallVector<int, 2> sv2{7, 8, 9};
      sv2.reserve(capacity);
      EXPECT_EQ(sv2.capacity(), capacity);
      const int* sv8Data = sv8.data();
      const int* sv2Data = sv2.data();
      if (fromLargerInline == 1) {
        sv8.swap2(sv2);
      } else {
        sv2.swap2(sv8);
      }
      EXPECT_EQ(sv8, (SmallVector<int, 8>{7, 8, 9}));
      EXPECT_EQ(sv2, (SmallVector<int, 2>(10, 1)));
      ExpectInlineCapacityInvariant(sv8);
      ExpectInlineCapacityInvariant(sv2);
      // sv8 can only take the storage of sv2 if its capacity is larger than 8
      EXPECT_EQ(sv8.data() == sv2Data, capacity > 8U);
      EXPECT_EQ(sv2.data() == sv8Data, capacity > 8U);
    }
  }
}
#endif

// A SmallVector built from a vector steals its dynamic storage only if its capacity is larger than the inline one.
// Otherwise, the elements are relocated inline: a large SmallVector always has a capacity larger than its inline one,
// which the move assignment of a small SmallVector relies on.
template <class T>
void CheckSmallVectorFromVector() {
  using SV = SmallVector<T, 4>;
  for (uint32_t capacity = 0; capacity <= 6; ++capacity) {
    for (uint32_t size = 0; size <= capacity; ++size) {
      vector<T> v;
      v.reserve(capacity);
      SV expected;
      for (uint32_t i = 0; i < size; ++i) {
        v.emplace_back(i);
        expected.emplace_back(i);
      }
      const T* data = v.data();
      SV sv(std::move(v));
      EXPECT_TRUE(v.empty());
      EXPECT_EQ(v.capacity(), 0U);
      EXPECT_EQ(v.data(), nullptr);
      EXPECT_EQ(sv, expected);
      ExpectInlineCapacityInvariant(sv);
      EXPECT_EQ(UsesInlineStorage(sv), capacity <= 4U);
      if (capacity > 4U) {
        EXPECT_EQ(sv.data(), data);
        EXPECT_EQ(sv.capacity(), capacity);
      }

      // move assignment of a full small SmallVector, which keeps the dynamic storage of a large one
      const T* svData = sv.data();
      sv = SV{10, 11, 12, 13};
      EXPECT_EQ(sv, (SV{10, 11, 12, 13}));
      ExpectInlineCapacityInvariant(sv);
      if (capacity > 4U) {
        EXPECT_EQ(sv.data(), svData);
      }
      sv.emplace_back(14);
      EXPECT_EQ(sv, (SV{10, 11, 12, 13, 14}));
      ExpectInlineCapacityInvariant(sv);
    }
  }
}

TEST(VectorTest, SmallVectorFromVector) {
  CheckSmallVectorFromVector<int>();
  CheckSmallVectorFromVector<ComplexTriviallyRelocatableType>();
  CheckSmallVectorFromVector<ComplexNonTriviallyRelocatableType>();
}

// If a move throws when relocating the elements of the vector inline, the vector keeps all of them (ThrowingMoveType
// copies its value when moved).
TEST(VectorTest, SmallVectorFromVectorThrowingMove) {
  using SV = SmallVector<ThrowingMoveType, 4>;
  const int nbLive = ThrowingMoveType::NbLive();
  {
    vector<ThrowingMoveType> v;
    v.reserve(3);
    v.emplace_back(1);
    v.emplace_back(2);
    v.emplace_back(3);
    ThrowingMoveType::NbMovesBeforeThrow() = 1;
    EXPECT_THROW({ SV sv(std::move(v)); }, MoveForbiddenException);
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    EXPECT_EQ(v.size(), 3U);
    EXPECT_EQ(v.capacity(), 3U);
    EXPECT_EQ(v.back(), 3);
    EXPECT_EQ(ThrowingMoveType::NbLive(), nbLive + 3);
    SV sv(std::move(v));
    EXPECT_TRUE(UsesInlineStorage(sv));
    EXPECT_EQ(sv.size(), 3U);
    EXPECT_EQ(sv[0], 1);
    EXPECT_EQ(sv[2], 3);
    EXPECT_EQ(ThrowingMoveType::NbLive(), nbLive + 3);
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), nbLive);
}

TEST(VectorTest, TrickyEmplace) {
  using VectorType = vector<ComplexTriviallyRelocatableType>;
  VectorType v;
  v.emplace_back(2);
  v.emplace(v.begin(), 3);
  VectorType::const_iterator it = v.begin() + 1;
  v.emplace(v.begin() + 1, it);

  const ComplexTriviallyRelocatableType expectedRes[]{
      ComplexTriviallyRelocatableType(3), ComplexTriviallyRelocatableType(2), ComplexTriviallyRelocatableType(2)};

  EXPECT_EQ(v.size(), sizeof(expectedRes) / sizeof(expectedRes[0]));
  EXPECT_TRUE(std::equal(v.begin(), v.end(), expectedRes));
}

TEST(VectorTest, TrickyPushBack) {
  using VectorType = SmallVector<SimpleNonTriviallyCopyableType, 1U>;
  VectorType v(1, 42);
  v.push_back(v.front());
  --v.front()._i;
  v.push_back(v.front());
  --v.front()._i;
  v.push_back(v.front());
  --v.front()._i;
  v.push_back(v.front());
  --v.front()._i;
  const SimpleNonTriviallyCopyableType expectedRes[]{38, 42, 41, 40, 39};
  EXPECT_EQ(v.size(), sizeof(expectedRes) / sizeof(expectedRes[0]));
  EXPECT_TRUE(std::equal(v.begin(), v.end(), expectedRes));
  v.insert(v.begin() + 2, 3U, v.front());
  const SimpleNonTriviallyCopyableType expectedRes2[]{38, 42, 38, 38, 38, 41, 40, 39};
  EXPECT_EQ(v.size(), sizeof(expectedRes2) / sizeof(expectedRes2[0]));
  EXPECT_TRUE(std::equal(v.begin(), v.end(), expectedRes2));
}

// Inserting a 'const_reference' that aliases an element located at or after the insertion point must be
// well-defined (see GitHub issue #63): 'shift_right' moves the source element out of the way, so a naive
// implementation ends up inserting a neighbouring value instead of the intended one.
TYPED_TEST(VectorTest, InsertSelfReferenceAfterPosition) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  for (bool inplace : {true, false}) {
    VectorType vec;
    for (int i = 0; i < 6; ++i) {
      vec.push_back(Type(i + 1));  // {1, 2, 3, 4, 5, 6}
    }
    if (inplace) {
      vec.reserve(vec.size() + 1U);  // no reallocation will happen during insert
    } else {
      vec.shrink_to_fit();  // force a reallocation during insert for growable vectors
    }
    // Insert element #4 (value 5) at index 2. Its source is *after* the insertion point, hence among the
    // elements shifted to the right by insert.
    typename VectorType::iterator p = vec.insert(vec.begin() + 2, vec[4]);
    EXPECT_EQ(*p, Type(5));
    EXPECT_EQ(static_cast<uint32_t>(vec.size()), 7U);
    const Type kExpected[]{Type(1), Type(2), Type(5), Type(3), Type(4), Type(5), Type(6)};
    EXPECT_TRUE(std::equal(vec.begin(), vec.end(), kExpected));
  }
}

// Same aliasing concern as above, but for the 'insert(pos, count, const_reference)' overload: 'fill_after_shift'
// must read the source value from its post-shift location when it aliases a shifted element.
TYPED_TEST(VectorTest, InsertCountSelfReferenceAfterPosition) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  for (bool inplace : {true, false}) {
    VectorType vec;
    for (int i = 0; i < 6; ++i) {
      vec.push_back(Type(i + 1));  // {1, 2, 3, 4, 5, 6}
    }
    if (inplace) {
      vec.reserve(vec.size() + 3U);  // no reallocation will happen during insert
    } else {
      vec.shrink_to_fit();  // force a reallocation during insert for growable vectors
    }
    // Insert 3 copies of element #4 (value 5) at index 1. The source is among the shifted elements.
    typename VectorType::iterator p = vec.insert(vec.begin() + 1, static_cast<SzType>(3), vec[4]);
    EXPECT_EQ(*p, Type(5));
    EXPECT_EQ(static_cast<uint32_t>(vec.size()), 9U);
    const Type kExpected[]{Type(1), Type(5), Type(5), Type(5), Type(2), Type(3), Type(4), Type(5), Type(6)};
    EXPECT_TRUE(std::equal(vec.begin(), vec.end(), kExpected));
  }
}

// The 'T&&' overload of 'insert' may also be given an element of the vector, like 'push_back(T&&)'. When the vector is
// full, the new element is moved from it before the elements are relocated to the new storage, like the standard
// library implementations do. Otherwise, it is moved from after the shift, as allowed for an rvalue reference
// ([res.on.arguments]) and like the standard library implementations as well: this case is not checked.
TYPED_TEST(VectorTest, InsertRvalueSelfReferenceGrowing) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  // Full vector of 4 elements, or of its inline capacity if it is larger (a FixedCapacityVector cannot grow)
  const auto createFullVector = [] {
    VectorType v;
    for (int i = 0; i < 4; ++i) {
      v.push_back(Type(i + 1));
    }
    v.shrink_to_fit();
    while (v.size() < v.capacity() && v.capacity() < v.max_size()) {
      v.push_back(Type(static_cast<int>(v.size()) + 1));
    }
    return v;
  };
  const VectorType full = createFullVector();
  if (full.size() != full.capacity()) {
    return;  // a FixedCapacityVector cannot grow
  }
  const int size = static_cast<int>(full.size());
  for (int pos = 0; pos <= size; ++pos) {
    for (int src = 0; src < size; ++src) {
      VectorType vec = createFullVector();
      std::vector<Type> expected(vec.begin(), vec.end());
      expected.insert(expected.begin() + pos, expected[static_cast<std::size_t>(src)]);

      typename VectorType::iterator it = vec.insert(vec.begin() + pos, std::move(vec[static_cast<SzType>(src)]));

      EXPECT_EQ(it, vec.begin() + pos);
      ASSERT_EQ(static_cast<std::size_t>(vec.size()), expected.size());
      const int movedFrom = src < pos ? src : src + 1;  // its value is unspecified
      for (int i = 0; i <= size; ++i) {
        if (i != movedFrom) {
          EXPECT_EQ(vec[static_cast<SzType>(i)], expected[static_cast<std::size_t>(i)]);
        }
      }
    }
  }
}

// Same aliasing concern for 'emplace', whose arguments may reference an element of the vector (see LWG 2164).
TYPED_TEST(VectorTest, EmplaceSelfReference) {
  using VectorType = TypeParam;
  using Type = typename VectorType::value_type;
  for (bool inplace : {true, false}) {
    VectorType vec;
    for (int i = 0; i < 6; ++i) {
      vec.push_back(Type(i + 1));  // {1, 2, 3, 4, 5, 6}
    }
    if (inplace) {
      vec.reserve(vec.size() + 4U);  // no reallocation will happen during emplace
    } else {
      vec.shrink_to_fit();  // force a reallocation during first emplace for growable vectors
    }
    // Emplace a copy of element #4 (value 5) at index 2. The source is among the shifted elements.
    typename VectorType::iterator p = vec.emplace(vec.begin() + 2, vec[4]);
    EXPECT_EQ(*p, Type(5));
    // Emplace a copy of element #1 (value 2) at index 1. The source is the element at the emplace position.
    p = vec.emplace(vec.begin() + 1, vec[1]);
    EXPECT_EQ(*p, Type(2));
    if (!inplace) {
      vec.shrink_to_fit();  // force a reallocation during next emplace for growable vectors
    }
    // Emplace a copy of element #0 (value 1) at the end, without any element to shift
    p = vec.emplace(vec.end(), vec[0]);
    EXPECT_EQ(*p, Type(1));
    if (!inplace) {
      vec.shrink_to_fit();  // force a reallocation during emplace_back for growable vectors
    }
    // Emplace back a copy of element #3 (value 5)
    EXPECT_EQ(vec.emplace_back(vec[3]), Type(5));
    EXPECT_EQ(static_cast<uint32_t>(vec.size()), 10U);
    const Type kExpected[]{Type(1), Type(2), Type(2), Type(5), Type(3), Type(4), Type(5), Type(6), Type(1), Type(5)};
    EXPECT_TRUE(std::equal(vec.begin(), vec.end(), kExpected));
  }
}

// 'emplace' arguments may also reference an element of the vector indirectly, here through a pointer.
template <class VectorType>
void CheckEmplaceFromPointerToShiftedElement() {
  using Type = typename VectorType::value_type;
  VectorType vec{3, 2, 1};
  vec.reserve(4U);                               // no reallocation will happen during emplace
  vec.emplace(vec.begin() + 1, vec.data() + 2);  // Type(const Type *) copies the pointed element
  const Type kExpected[]{Type(3), Type(1), Type(2), Type(1)};
  EXPECT_EQ(static_cast<uint32_t>(vec.size()), 4U);
  EXPECT_TRUE(std::equal(vec.begin(), vec.end(), kExpected));
}

TEST(VectorTest, EmplaceFromPointerToShiftedElement) {
  CheckEmplaceFromPointerToShiftedElement<vector<ComplexTriviallyRelocatableType>>();
  CheckEmplaceFromPointerToShiftedElement<vector<ComplexNonTriviallyRelocatableType>>();
  CheckEmplaceFromPointerToShiftedElement<SmallVector<ComplexNonTriviallyRelocatableType, 4>>();
  CheckEmplaceFromPointerToShiftedElement<FixedCapacityVector<ComplexTriviallyRelocatableType, 4>>();
  CheckEmplaceFromPointerToShiftedElement<FixedCapacityVector<ComplexNonTriviallyRelocatableType, 4>>();
}

// An rvalue of the element type may be followed by other constructor arguments (std::string(std::string&&, pos)
// constructs the substring from 'pos'): before C++20, the emulation of std::construct_at took them for a move and did
// not compile. Elements are emplaced at the end and in the middle, with and without growth.
template <class VectorType>
void CheckEmplaceRvalueWithMoreArguments() {
  using size_type = std::string::size_type;
  VectorType v;
  EXPECT_EQ(v.emplace_back(std::string("hello"), size_type{1}), "ello");
  v.emplace_back(std::string("world"), size_type{2});
  EXPECT_EQ(*v.emplace(v.begin(), std::string("abc"), size_type{1}), "bc");
  v.emplace(v.end(), std::string("xyz"), size_type{2});
  EXPECT_EQ(*v.emplace(v.begin() + 1, std::string("ok"), size_type{0}, size_type{1}), "o");
  v.shrink_to_fit();  // the next emplace grows a growable vector
  v.emplace(v.begin() + 2, std::string("amc"), size_type{2});
  EXPECT_EQ(v, VectorType({"bc", "o", "c", "ello", "rld", "z"}));
}

TEST(VectorTest, EmplaceRvalueWithMoreArguments) {
  CheckEmplaceRvalueWithMoreArguments<vector<std::string>>();
  CheckEmplaceRvalueWithMoreArguments<vector<std::string, std::allocator<std::string>>>();
  CheckEmplaceRvalueWithMoreArguments<SmallVector<std::string, 2>>();
  CheckEmplaceRvalueWithMoreArguments<FixedCapacityVector<std::string, 8>>();
  // the allocator constructs the elements of a std::vector with amc::construct_at
  CheckEmplaceRvalueWithMoreArguments<std::vector<std::string, amc::allocator<std::string>>>();

  FixedCapacityVector<std::string, 2> v;
  EXPECT_EQ(*v.try_emplace_back(std::string("hello"), std::string::size_type{1}), "ello");
  EXPECT_EQ(v.unchecked_emplace_back(std::string("world"), std::string::size_type{2}), "rld");
  EXPECT_EQ(v.try_emplace_back(std::string("full"), std::string::size_type{1}), nullptr);
}

// When the vector is full, emplace methods construct the new element before relocating the elements (arguments may
// reference them): in a temporary storage when the allocator may reallocate the storage in place, directly in the new
// storage otherwise. This element must be destroyed if the growth throws.
template <class VectorType>
void CheckEmplaceGrowFailureDoesNotLeak() {
  static_assert(std::is_same<typename VectorType::size_type, uint8_t>::value, "growing beyond 255 elements throws");
  VectorType v(255);
  EXPECT_EQ(v.capacity(), 255U);

  TypeStats& stats = TypeStats::_stats;
  stats = TypeStats();
  stats.start();
  EXPECT_THROW(v.emplace_back(42), std::overflow_error);
  EXPECT_THROW(v.emplace(v.begin() + 1, 42), std::overflow_error);
  EXPECT_THROW(v.emplace(v.end(), 42), std::overflow_error);
  stats.end();

  EXPECT_EQ(stats._nbConstructs + stats._nbCopyConstructs + stats._nbMoveConstructs, stats._nbDestructs);
  EXPECT_EQ(v.size(), 255U);
}

TEST(VectorTest, EmplaceGrowFailureDoesNotLeak) {
  using NonTrivRelocType = ComplexNonTriviallyRelocatableType;
  using TrivRelocType = ComplexTriviallyRelocatableType;
  CheckEmplaceGrowFailureDoesNotLeak<vector<NonTrivRelocType, std::allocator<NonTrivRelocType>, uint8_t>>();
  CheckEmplaceGrowFailureDoesNotLeak<vector<TrivRelocType, std::allocator<TrivRelocType>, uint8_t>>();
  CheckEmplaceGrowFailureDoesNotLeak<SmallVector<NonTrivRelocType, 4, std::allocator<NonTrivRelocType>, uint8_t>>();
  CheckEmplaceGrowFailureDoesNotLeak<SmallVector<TrivRelocType, 4, std::allocator<TrivRelocType>, uint8_t>>();
  // With 'reallocate': temporary storage
  CheckEmplaceGrowFailureDoesNotLeak<vector<TrivRelocType, amc::allocator<TrivRelocType>, uint8_t>>();
  CheckEmplaceGrowFailureDoesNotLeak<SmallVector<TrivRelocType, 4, amc::allocator<TrivRelocType>, uint8_t>>();
}

/// Checks the operations on the elements of 'emplace_back' ('method' 0) or 'emplace' ('method' 1) at each position of
/// full vectors of a few sizes.
template <class VectorType>
void CheckEmplaceGrowthOperations() {
  using Type = typename VectorType::value_type;
  const std::size_t nbMovesPerElem = is_trivially_relocatable<Type>::value ? 0U : 1U;
  TypeStats& stats = TypeStats::_stats;
  for (int method = 0; method < 2; ++method) {
    for (uint32_t nbElems : {0U, 1U, 2U, 5U}) {
      for (uint32_t pos = method == 0 ? nbElems : 0U; pos <= nbElems; ++pos) {
        VectorType v;
        for (uint32_t i = 0; i < nbElems; ++i) {
          v.emplace_back(i + 1U);
        }
        v.shrink_to_fit();
        if (static_cast<uint32_t>(v.capacity()) != nbElems) {
          continue;  // room left in the inline storage
        }
        std::vector<Type> expected(v.begin(), v.end());
        expected.insert(expected.begin() + pos, Type(42U));

        stats = TypeStats();
        stats.start();
        const Type* newElem = method == 0 ? &v.emplace_back(42U) : &*v.emplace(v.begin() + pos, 42U);
        stats.end();

        EXPECT_EQ(newElem, v.data() + pos);
        EXPECT_EQ(stats._nbConstructs, 1U);
        EXPECT_EQ(stats._nbMoveConstructs, nbMovesPerElem * nbElems);
        EXPECT_EQ(stats._nbDestructs, nbMovesPerElem * nbElems);
        EXPECT_EQ(stats._nbCopyConstructs + stats._nbCopyAssignments + stats._nbMoveAssignments, 0U);
        EXPECT_TRUE(std::equal(v.begin(), v.end(), expected.begin(), expected.end()));
      }
    }
  }
}

// When the vector is full, the emplace methods construct the new element once, like std::vector: directly in the new
// storage when the allocator cannot reallocate it in place, the elements being relocated around it afterwards. They
// neither relocate a temporary element (a move and a destruction), nor shift the next elements (move assignments).
TEST(VectorTest, EmplaceGrowthOperations) {
  using NonTrivRelocType = ComplexNonTriviallyRelocatableType;
  using TrivRelocType = ComplexTriviallyRelocatableType;
  CheckEmplaceGrowthOperations<vector<NonTrivRelocType>>();
  // From the inline storage, then from a dynamic storage
  CheckEmplaceGrowthOperations<SmallVector<NonTrivRelocType, 2>>();
  CheckEmplaceGrowthOperations<vector<TrivRelocType, std::allocator<TrivRelocType>>>();
  // With 'reallocate': temporary storage, relocated with memmove
  CheckEmplaceGrowthOperations<vector<TrivRelocType>>();
  CheckEmplaceGrowthOperations<SmallVector<TrivRelocType, 2>>();
}

/// The emplace methods, and the insertions of several elements, of a full vector throw when constructing the new
/// element or when relocating an element. Once enough moves succeed, the same insertion succeeds.
template <class VectorType>
void CheckEmplaceGrowthThrowsKeepsElements() {
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  const Type values[]{7, 8, 9};
  for (int method = 0; method < 4; ++method) {
    for (uint32_t nbElems : {0U, 2U, 5U}) {
      for (uint32_t pos = method == 0 ? nbElems : 0U; pos <= nbElems; ++pos) {
        // The new element is move constructed first (the insertions of several elements copy them), then the elements
        // are moved: the move after the 'nbMoves' first ones throws, none if they are all the moves
        const int nbMovesTotal = static_cast<int>(nbElems) + (method < 2 ? 1 : 0);
        for (int nbMoves = 0; nbMoves <= nbMovesTotal; ++nbMoves) {
          VectorType v;
          for (uint32_t i = 0; i < nbElems; ++i) {
            v.emplace_back(static_cast<int32_t>(i + 1U));
          }
          v.shrink_to_fit();
          if (static_cast<uint32_t>(v.capacity()) != nbElems) {
            continue;  // room left in the inline storage
          }
          const VectorType expected = v;
          const Type* data = v.data();
          Type value(42);
          const int nbLive = Type::NbLive();
          const int64_t nbLiveAllocations = CountingAllocator::NbLiveAllocations();

          const auto insert = [&]() {
            if (method == 0) {
              v.emplace_back(std::move(value));
            } else if (method == 1) {
              v.emplace(v.begin() + pos, std::move(value));
            } else if (method == 2) {
              v.insert(v.begin() + pos, SzType{2}, value);
            } else {
              v.insert(v.begin() + pos, std::begin(values), std::end(values));
            }
          };
          Type::NbMovesBeforeThrow() = nbMoves;
          if (nbMoves == nbMovesTotal) {
            insert();
            Type::NbMovesBeforeThrow() = -1;
            std::vector<int32_t> expectedValues(expected.begin(), expected.end());
            const auto at = expectedValues.begin() + static_cast<std::ptrdiff_t>(pos);
            if (method < 2) {
              expectedValues.insert(at, 42);
            } else if (method == 2) {
              expectedValues.insert(at, 2, 42);
            } else {
              expectedValues.insert(at, std::begin(values), std::end(values));
            }
            EXPECT_TRUE(std::equal(v.begin(), v.end(), expectedValues.begin(), expectedValues.end()));
            continue;
          }
          EXPECT_THROW(insert(), MoveForbiddenException);
          Type::NbMovesBeforeThrow() = -1;

          EXPECT_EQ(v, expected);  // ThrowingMoveType copies its value when moved
          EXPECT_EQ(v.data(), data);
          EXPECT_EQ(static_cast<uint32_t>(v.capacity()), nbElems);
          EXPECT_EQ(Type::NbLive(), nbLive);
          EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations);
        }
      }
    }
  }
}

// When constructing the new element or relocating an element into the new storage throws, the vector keeps its
// elements and its storage, without any leak.
TEST(VectorTest, EmplaceGrowthThrowsKeepsElements) {
  using Type = ThrowingMoveType;
  using Alloc = BasicAllocatorWrapper<Type, CountingAllocator>;
  const int nbLive = Type::NbLive();
  const int64_t nbLiveAllocations = CountingAllocator::NbLiveAllocations();
  CheckEmplaceGrowthThrowsKeepsElements<vector<Type, Alloc>>();
  // From the inline storage, then from a dynamic storage
  CheckEmplaceGrowthThrowsKeepsElements<SmallVector<Type, 2, Alloc>>();
  EXPECT_EQ(Type::NbLive(), nbLive);
  EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations);
}

// When copying the inserted element throws, the elements shifted to make room for it are shifted back: the vector keeps
// its elements, without any leak. A full vector copies it before growing (like emplace): it also keeps its storage.
template <class VectorType>
void CheckInsertCopyThrowsKeepsElements() {
  using Type = typename VectorType::value_type;
  const Type value(5);
  TypeStats& stats = TypeStats::_stats;
  for (bool inplace : {true, false}) {
    for (int pos = 0; pos <= 4; ++pos) {
      VectorType v{1, 2, 3, 4};
      if (inplace) {
        v.reserve(5U);  // no reallocation: the elements are shifted in place
      }
      const auto capacity = v.capacity();
      const Type* data = v.data();
      stats = TypeStats();
      stats.start();
      stats._nbCopiesBeforeThrow = 0;
      EXPECT_THROW(v.insert(v.begin() + pos, value), CopyException);
      stats._nbCopiesBeforeThrow = 0;
      EXPECT_THROW(v.insert(v.begin() + pos, v[3]), CopyException);  // source among the shifted elements
      stats._nbCopiesBeforeThrow = -1;
      stats.end();
      EXPECT_EQ(v, VectorType({1, 2, 3, 4}));
      EXPECT_EQ(v.capacity(), capacity);
      EXPECT_EQ(v.data(), data);
      EXPECT_EQ(stats._nbConstructs + stats._nbCopyConstructs + stats._nbMoveConstructs, stats._nbDestructs);
    }
  }
}

// Like std::vector, inserting several elements into a vector without room for them, which cannot extend its storage
// with 'reallocate' (it has no 'reallocate', or it is a SmallVector storing its elements inline), constructs them in a
// new storage and then relocates each element once around them, instead of relocating the elements to a grown storage
// and then shifting them in it. As the new elements are constructed before anything is relocated, a throwing copy
// leaves the vector unchanged, storage and capacity included.
template <class VectorType>
void CheckInsertSeveralIntoFullVector() {
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  const Type value(5);
  const std::vector<Type> src{6, 7, 8};
  TypeStats& stats = TypeStats::_stats;
  for (int method = 0; method < 3; ++method) {
    for (int pos = 0; pos <= 4; ++pos) {
      for (int nbCopiesBeforeThrow : {-1, 0, 2}) {
        VectorType v{1, 2, 3, 4};
        ASSERT_EQ(v.capacity(), v.size());
        const auto capacity = v.capacity();
        const Type* data = v.data();
        const std::vector<Type> inserted = method == 2 ? src : std::vector<Type>(3, method == 0 ? value : v[3]);
        std::vector<Type> expected(v.begin(), v.end());
        expected.insert(expected.begin() + pos, inserted.begin(), inserted.end());
        stats = TypeStats();
        stats.start();
        stats._nbCopiesBeforeThrow = nbCopiesBeforeThrow;
        const auto insert = [&]() {
          if (method == 0) {
            return v.insert(v.begin() + pos, SzType{3}, value);
          }
          if (method == 1) {
            return v.insert(v.begin() + pos, SzType{3}, v[3]);  // source among the elements to relocate
          }
          return v.insert(v.begin() + pos, src.begin(), src.end());
        };
        if (nbCopiesBeforeThrow < 0) {
          const auto it = insert();
          EXPECT_EQ(it, v.begin() + pos);
          EXPECT_TRUE(std::equal(v.begin(), v.end(), expected.begin(), expected.end()));
          // each element is relocated once, with a move for the non trivially relocatable ones
          EXPECT_EQ(stats._nbMoveConstructs, amc::is_trivially_relocatable<Type>::value ? 0U : 4U);
          EXPECT_EQ(stats._nbMoveAssignments, 0U);
        } else {
          EXPECT_THROW(insert(), CopyException);
          EXPECT_EQ(v, VectorType({1, 2, 3, 4}));
          EXPECT_EQ(v.capacity(), capacity);
          EXPECT_EQ(v.data(), data);
          EXPECT_EQ(stats._nbConstructs + stats._nbCopyConstructs + stats._nbMoveConstructs, stats._nbDestructs);
        }
        stats._nbCopiesBeforeThrow = -1;
        stats.end();
      }
    }
  }
}

TEST(VectorTest, InsertSeveralIntoFullVector) {
  CheckInsertSeveralIntoFullVector<vector<ComplexNonTriviallyRelocatableType>>();  // no 'reallocate' for this type
  CheckInsertSeveralIntoFullVector<
      vector<ComplexTriviallyRelocatableType, std::allocator<ComplexTriviallyRelocatableType>>>();
  CheckInsertSeveralIntoFullVector<SmallVector<ComplexNonTriviallyRelocatableType, 4>>();  // from the inline storage
  CheckInsertSeveralIntoFullVector<
      SmallVector<ComplexTriviallyRelocatableType, 4, std::allocator<ComplexTriviallyRelocatableType>>>();
  // grows with 'realloc' once on the heap, not from the inline storage
  CheckInsertSeveralIntoFullVector<SmallVector<ComplexTriviallyRelocatableType, 4>>();
}

TEST(VectorTest, InsertCopyThrowsKeepsElements) {
  CheckInsertCopyThrowsKeepsElements<vector<ComplexTriviallyRelocatableType>>();
  CheckInsertCopyThrowsKeepsElements<vector<ComplexNonTriviallyRelocatableType>>();
  CheckInsertCopyThrowsKeepsElements<SmallVector<ComplexTriviallyRelocatableType, 2>>();
  CheckInsertCopyThrowsKeepsElements<SmallVector<ComplexNonTriviallyRelocatableType, 8>>();
  CheckInsertCopyThrowsKeepsElements<FixedCapacityVector<ComplexTriviallyRelocatableType, 5>>();
  CheckInsertCopyThrowsKeepsElements<FixedCapacityVector<ComplexNonTriviallyRelocatableType, 5>>();
}

// A full vector copies the argument of push_back before growing: if the copy throws, the vector is unchanged, capacity
// included, and its storage is not reallocated. The argument may be one of its elements.
template <class VectorType>
void CheckPushBackCopyThrowsKeepsVector() {
  using Type = typename VectorType::value_type;
  const Type value(5);
  TypeStats& stats = TypeStats::_stats;
  for (bool full : {false, true}) {
    VectorType v{1, 2, 3, 4};
    if (full) {
      v.shrink_to_fit();
      if (v.capacity() != v.size()) {
        continue;  // room left in the inline storage
      }
    } else {
      v.reserve(5U);
    }
    const auto capacity = v.capacity();
    const Type* data = v.data();
    stats = TypeStats();
    stats.start();
    stats._nbCopiesBeforeThrow = 0;
    EXPECT_THROW(v.push_back(value), CopyException);
    stats._nbCopiesBeforeThrow = 0;
    EXPECT_THROW(v.push_back(v[1]), CopyException);
    stats._nbCopiesBeforeThrow = -1;
    stats.end();
    EXPECT_EQ(v, VectorType({1, 2, 3, 4}));
    EXPECT_EQ(v.capacity(), capacity);
    EXPECT_EQ(v.data(), data);
    EXPECT_EQ(stats._nbConstructs + stats._nbCopyConstructs + stats._nbMoveConstructs, stats._nbDestructs);
  }
}

TEST(VectorTest, PushBackCopyThrowsKeepsVector) {
  CheckPushBackCopyThrowsKeepsVector<vector<ComplexTriviallyRelocatableType>>();          // grows with 'reallocate'
  CheckPushBackCopyThrowsKeepsVector<vector<ComplexNonTriviallyRelocatableType>>();       // relocates to a new storage
  CheckPushBackCopyThrowsKeepsVector<SmallVector<ComplexTriviallyRelocatableType, 4>>();  // from the inline storage
  CheckPushBackCopyThrowsKeepsVector<SmallVector<ComplexNonTriviallyRelocatableType, 2>>();
  CheckPushBackCopyThrowsKeepsVector<FixedCapacityVector<ComplexTriviallyRelocatableType, 5>>();
}

// When assigning the inserted element throws, the shifted elements are moved back. If one of these moves throws too,
// the element constructed past the end of the vector by the shift is destroyed all the same (no leak): the vector keeps
// its size, with valid elements of unspecified values.
template <class VectorType>
void CheckInsertUndoShiftThrowsDoesNotLeak() {
  using Type = typename VectorType::value_type;
  int& nbAssignmentsBeforeThrow = Type::NbAssignmentsBeforeThrow();
  int& nbAssignmentsBeforeNextThrow = Type::NbAssignmentsBeforeNextThrow();
  const int nbLive = Type::NbLive();
  // The vector has room for the new element (growing, the insertions relocate the elements around it, without shifting)
  for (int method = 0; method < 3; ++method) {
    for (int pos = 0; pos < 4; ++pos) {  // inserting at the end shifts nothing
      const int nbShifted = 4 - pos;
      // Undoing the shift move assigns the 'nbShifted' elements back: the 'nbUndoMoves' first ones succeed, the next
      // one throws (none if all of them succeed)
      for (int nbUndoMoves = 0; nbUndoMoves <= nbShifted; ++nbUndoMoves) {
        {
          VectorType v{1, 2, 3, 4};
          v.reserve(5U);
          const Type value(5);
          Type::NbThrows() = 0;
          // the shift move constructs the last element past the end, then move assigns the 'nbShifted - 1' other
          // ones: the next assignment, of the inserted element, throws
          nbAssignmentsBeforeThrow = nbShifted - 1;
          nbAssignmentsBeforeNextThrow = nbUndoMoves;
          if (method == 0) {
            EXPECT_THROW(v.insert(v.begin() + pos, value), AssignmentException);
          } else if (method == 1) {
            EXPECT_THROW(v.insert(v.begin() + pos, Type(5)), AssignmentException);
          } else {
            EXPECT_THROW(v.emplace(v.begin() + pos, 5), AssignmentException);
          }
          nbAssignmentsBeforeThrow = -1;
          nbAssignmentsBeforeNextThrow = -1;

          const bool undoThrows = nbUndoMoves < nbShifted;
          EXPECT_EQ(Type::NbThrows(), undoThrows ? 2 : 1);
          EXPECT_EQ(v.size(), 4U);
          EXPECT_EQ(Type::NbLive(), nbLive + 5);  // the elements of 'v' and 'value', none past the end of 'v'
          if (undoThrows) {
            for (const Type& elem : v) {
              const int32_t i = elem;
              EXPECT_TRUE(i == -1 || (1 <= i && i <= 4));  // moved from, or one of the initial values
            }
          } else {
            EXPECT_EQ(v, VectorType({1, 2, 3, 4}));
          }
          v.push_back(value);  // still usable
          EXPECT_EQ(static_cast<int32_t>(v.back()), 5);
        }
        EXPECT_EQ(Type::NbLive(), nbLive);
      }
    }
  }
}

TEST(VectorTest, InsertUndoShiftThrowsDoesNotLeak) {
  using Type = ThrowingAssignmentType;
  CheckInsertUndoShiftThrowsDoesNotLeak<vector<Type>>();
  CheckInsertUndoShiftThrowsDoesNotLeak<SmallVector<Type, 4>>();  // grows from the inline storage
  CheckInsertUndoShiftThrowsDoesNotLeak<SmallVector<Type, 8>>();  // stays in the inline storage
  CheckInsertUndoShiftThrowsDoesNotLeak<FixedCapacityVector<Type, 5>>();
}

// When the allocation needed to grow fails (out of memory), std::bad_alloc is thrown and the vector keeps its elements
// and its capacity.
template <class VectorType>
void CheckGrowAllocationFailureKeepsElements() {
  using Type = typename VectorType::value_type;
  // 300 elements take more than SimpleAllocator::kMaxCopiedSize bytes: reallocated with 'realloc' rather than a copy
  for (int nbElems : {0, 2, 3, 8, 300}) {
    VectorType v;
    for (int i = 0; i < nbElems; ++i) {
      v.push_back(Type(i));
    }
    v.shrink_to_fit();
    if (v.size() != v.capacity()) {
      continue;  // inline storage not full: inserting an element does not allocate
    }
    const VectorType expected = v;
    const auto capacity = v.capacity();
    const Type value(42);
    EXPECT_THROW(CallWithFailingMalloc([&] { v.push_back(value); }), std::bad_alloc);
    EXPECT_THROW(CallWithFailingMalloc([&] { v.emplace_back(42); }), std::bad_alloc);
    EXPECT_THROW(CallWithFailingMalloc([&] { v.emplace(v.begin(), 42); }), std::bad_alloc);
    EXPECT_THROW(CallWithFailingMalloc([&] { v.insert(v.begin(), 3U, value); }), std::bad_alloc);
    // an rvalue is only moved from once the vector has grown: it keeps its value (if moving 'Type' loses it)
    const auto expectRvalueKept = [](const char* method, auto insertRvalue) {
      Type rvalue(42);
      EXPECT_THROW(CallWithFailingMalloc([&] { insertRvalue(rvalue); }), std::bad_alloc) << method;
      EXPECT_EQ(static_cast<int32_t>(rvalue), 42) << method;
    };
    expectRvalueKept("push_back", [&](Type& r) { v.push_back(std::move(r)); });
    expectRvalueKept("emplace_back", [&](Type& r) { v.emplace_back(std::move(r)); });
    expectRvalueKept("emplace", [&](Type& r) { v.emplace(v.begin(), std::move(r)); });
    expectRvalueKept("insert at begin", [&](Type& r) { v.insert(v.begin(), std::move(r)); });
    expectRvalueKept("insert at end", [&](Type& r) { v.insert(v.end(), std::move(r)); });
    EXPECT_THROW(CallWithFailingMalloc([&] { v.reserve(capacity + 10U); }), std::bad_alloc);
    // assignments beyond the capacity allocate their new storage before destroying the elements
    const VectorType larger(capacity + 1U, value);
    EXPECT_THROW(CallWithFailingMalloc([&] { v.assign(capacity + 1U, value); }), std::bad_alloc);
    EXPECT_THROW(CallWithFailingMalloc([&] { v.assign(larger.begin(), larger.end()); }), std::bad_alloc);
    EXPECT_THROW(CallWithFailingMalloc([&] { v = larger; }), std::bad_alloc);
    EXPECT_EQ(v, expected);
    EXPECT_EQ(v.capacity(), capacity);
  }
}

TEST(VectorTest, GrowAllocationFailureKeepsElements) {
  if (!kMallocFailureInjection) {
    GTEST_SKIP() << "allocation failures cannot be injected in this build (needs glibc, without sanitizers)";
  }
  // Growth with 'realloc' for trivially relocatable types, with 'malloc' and relocation of the elements otherwise
  CheckGrowAllocationFailureKeepsElements<vector<int>>();
  CheckGrowAllocationFailureKeepsElements<vector<SimpleNonTriviallyCopyableType>>();
  // Types losing their value when moved from, for both ways of growing
  CheckGrowAllocationFailureKeepsElements<vector<ComplexTriviallyRelocatableType>>();
  CheckGrowAllocationFailureKeepsElements<vector<ComplexNonTriviallyRelocatableType>>();
  // Including the transition from the inline storage to the dynamic one
  CheckGrowAllocationFailureKeepsElements<SmallVector<int, 2>>();
  CheckGrowAllocationFailureKeepsElements<SmallVector<SimpleNonTriviallyCopyableType, 2>>();
  CheckGrowAllocationFailureKeepsElements<SmallVector<ComplexTriviallyRelocatableType, 2>>();
  // operator new
  CheckGrowAllocationFailureKeepsElements<vector<int, std::allocator<int>>>();
}

// When the allocation needed to shrink fails (out of memory), std::bad_alloc is propagated (the process is not
// terminated) and the vector keeps its elements and its capacity.
template <class VectorType>
void CheckShrinkAllocationFailureKeepsElements() {
  using Type = typename VectorType::value_type;
  // 300 elements take more than SimpleAllocator::kMaxCopiedSize bytes: reallocated with 'realloc' rather than a copy
  for (int nbElems : {3, 8, 300}) {
    VectorType v;
    v.reserve(static_cast<typename VectorType::size_type>(2 * nbElems));
    for (int i = 0; i < nbElems; ++i) {
      v.push_back(Type(i));
    }
    const VectorType expected = v;
    const auto capacity = v.capacity();
    EXPECT_THROW(CallWithFailingMalloc([&] { v.shrink_to_fit(); }), std::bad_alloc);
    EXPECT_EQ(v, expected);
    EXPECT_EQ(v.capacity(), capacity);

    v.shrink_to_fit();
    EXPECT_EQ(v, expected);
    EXPECT_EQ(v.capacity(), v.size());
  }
}

TEST(VectorTest, ShrinkAllocationFailureKeepsElements) {
  if (!kMallocFailureInjection) {
    GTEST_SKIP() << "allocation failures cannot be injected in this build (needs glibc, without sanitizers)";
  }
  // Shrink with 'realloc' for trivially relocatable types, with 'malloc' and relocation of the elements otherwise
  CheckShrinkAllocationFailureKeepsElements<vector<int>>();
  CheckShrinkAllocationFailureKeepsElements<vector<SimpleNonTriviallyCopyableType>>();
  // Dynamic storage too large to come back to the inline one
  CheckShrinkAllocationFailureKeepsElements<SmallVector<int, 2>>();
  CheckShrinkAllocationFailureKeepsElements<SmallVector<SimpleNonTriviallyCopyableType, 2>>();
  // operator new
  CheckShrinkAllocationFailureKeepsElements<vector<int, std::allocator<int>>>();
}

// When copying one of several inserted elements throws, the elements constructed past the end of the vector are
// destroyed (no leak) and its size is unchanged. Trivially relocatable elements are even shifted back: the vector keeps
// its elements. Same for the assignments of more elements than the size of the vector, which even keep the elements
// beyond the capacity: the new ones are constructed in a new storage before the elements are destroyed.
template <class VectorType>
void CheckInsertSeveralCopiesThrowsDoesNotLeak() {
  using Type = typename VectorType::value_type;
  const Type value(5);
  const std::vector<Type> values{5, 6, 7, 8, 9, 10};
  TypeStats& stats = TypeStats::_stats;
  for (int method = 0; method < 4; ++method) {
    for (int pos = 0; pos <= 4; ++pos) {
      for (int count : {1, 3, 6}) {  // fewer or more inserted elements than shifted ones
        for (int nbCopies = 0; nbCopies < count; ++nbCopies) {
          stats = TypeStats();
          stats.start();
          {
            VectorType v{1, 2, 3, 4};
            const bool assignReallocates = method >= 2 && static_cast<int>(v.capacity()) < count;
            stats._nbCopiesBeforeThrow = nbCopies;
            if (method == 0) {
              EXPECT_THROW(v.insert(v.begin() + pos, static_cast<typename VectorType::size_type>(count), value),
                           CopyException);
            } else if (method == 1) {
              EXPECT_THROW(v.insert(v.begin() + pos, values.begin(), values.begin() + count), CopyException);
            } else if (count <= 4) {
              stats._nbCopiesBeforeThrow = -1;
              continue;
            } else if (method == 2) {
              EXPECT_THROW(v.assign(static_cast<typename VectorType::size_type>(count), value), CopyException);
            } else {
              EXPECT_THROW(v.assign(values.begin(), values.begin() + count), CopyException);
            }
            stats._nbCopiesBeforeThrow = -1;
            EXPECT_EQ(v.size(), 4U);
            if ((method < 2 && is_trivially_relocatable<Type>::value) || assignReallocates) {
              EXPECT_EQ(v, VectorType({1, 2, 3, 4}));
            }
          }
          stats.end();
          EXPECT_EQ(stats._nbConstructs + stats._nbCopyConstructs + stats._nbMoveConstructs, stats._nbDestructs);
        }
      }
    }
  }
}

TEST(VectorTest, InsertSeveralCopiesThrowsDoesNotLeak) {
  CheckInsertSeveralCopiesThrowsDoesNotLeak<vector<ComplexTriviallyRelocatableType>>();
  CheckInsertSeveralCopiesThrowsDoesNotLeak<vector<ComplexNonTriviallyRelocatableType>>();
  CheckInsertSeveralCopiesThrowsDoesNotLeak<SmallVector<ComplexTriviallyRelocatableType, 2>>();
  CheckInsertSeveralCopiesThrowsDoesNotLeak<SmallVector<ComplexNonTriviallyRelocatableType, 8>>();
  CheckInsertSeveralCopiesThrowsDoesNotLeak<FixedCapacityVector<ComplexTriviallyRelocatableType, 10>>();
  CheckInsertSeveralCopiesThrowsDoesNotLeak<FixedCapacityVector<ComplexNonTriviallyRelocatableType, 10>>();
}

// When moving an element throws, the vector keeps its elements and its memory without any leak, whatever the operation
// relocating them: growth from the inline storage, reallocation, shrink to the inline storage, swap of a large and a
// small SmallVector (the inline storage shares its first bytes with the pointer to the dynamic storage), shift.
TEST(VectorTest, ThrowingMoveDoesNotLeak) {
  using Type = ThrowingMoveType;
  using SV = SmallVector<Type, 2, BasicAllocatorWrapper<Type, CountingAllocator>>;
  static_assert(SV::kInlineCapacity == 2U, "the first inline element shares its storage with the pointer");
  int& nbMovesBeforeThrow = Type::NbMovesBeforeThrow();
  const int nbLive = Type::NbLive();
  const int64_t nbLiveAllocations = CountingAllocator::NbLiveAllocations();
  {
    SV v{1, 2};
    nbMovesBeforeThrow = 0;
    EXPECT_THROW(v.push_back(3), MoveForbiddenException);  // growth from the inline storage around the new element
    nbMovesBeforeThrow = 1;
    EXPECT_THROW(v.reserve(3U), MoveForbiddenException);  // growth from the inline storage
    nbMovesBeforeThrow = -1;
    EXPECT_EQ(v, SV({1, 2}));
    EXPECT_EQ(v.capacity(), 2U);
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations);

    v.reserve(4U);
    v.push_back(3);
    v.push_back(4);
    nbMovesBeforeThrow = 1;
    EXPECT_THROW(v.push_back(5), MoveForbiddenException);  // reallocation around the new element
    nbMovesBeforeThrow = 1;
    EXPECT_THROW(v.reserve(5U), MoveForbiddenException);  // reallocation
    nbMovesBeforeThrow = -1;
    EXPECT_EQ(v, SV({1, 2, 3, 4}));
    EXPECT_EQ(v.capacity(), 4U);
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations + 1);

    v.resize(2U);
    nbMovesBeforeThrow = 1;
    EXPECT_THROW(v.shrink_to_fit(), MoveForbiddenException);  // relocation to the inline storage
    nbMovesBeforeThrow = -1;
    EXPECT_EQ(v, SV({1, 2}));
    EXPECT_EQ(v.capacity(), 4U);

    SV smallVec{Type(7)};
    nbMovesBeforeThrow = 0;
    EXPECT_THROW(v.swap(smallVec), MoveForbiddenException);  // relocation of 'smallVec' to the inline storage of 'v'
    nbMovesBeforeThrow = -1;
    EXPECT_EQ(v, SV({1, 2}));
    EXPECT_EQ(smallVec, SV{Type(7)});
  }
  {
    // reallocation by the allocator itself, of elements which are not trivially relocatable
    BasicAllocatorWrapper<Type, CountingAllocator> alloc;
    Type* p = alloc.allocate(2U);
    amc::construct_at(p, 1);
    amc::construct_at(p + 1, 2);
    nbMovesBeforeThrow = 1;
    EXPECT_THROW(p = alloc.reallocate(p, 2U, 4U, 2U), MoveForbiddenException);
    nbMovesBeforeThrow = -1;
    EXPECT_EQ(static_cast<int32_t>(p[0]), 1);
    EXPECT_EQ(static_cast<int32_t>(p[1]), 2);
    amc::destroy_n(p, 2);
    alloc.deallocate(p, 2U);
  }
  {
    vector<Type> v{1, 2, 3};
    v.reserve(10U);
    nbMovesBeforeThrow = 3;  // the shift succeeds, then moving the new element into place throws: the shift is undone
    EXPECT_THROW(v.emplace(v.begin(), 0), MoveForbiddenException);
    EXPECT_EQ(v, vector<Type>({1, 2, 3}));
    nbMovesBeforeThrow = 1;  // move construction past the end succeeds, then a move assignment throws
    EXPECT_THROW(v.insert(v.begin(), Type(0)), MoveForbiddenException);
    EXPECT_EQ(v.size(), 3U);
    nbMovesBeforeThrow = 2;
    EXPECT_THROW(v.insert(v.begin(), 2U, Type(0)), MoveForbiddenException);
    nbMovesBeforeThrow = -1;
    EXPECT_EQ(v.size(), 3U);
  }
  EXPECT_EQ(Type::NbLive(), nbLive);
  EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations);
}

// Elements whose moves cannot throw are relocated in a single pass, each one being destroyed right after its move: at
// most one extra element is alive at a time. Otherwise, all the elements are moved before any of them is destroyed: if
// a move throws, the source keeps all of them (ThrowingMoveType copies its value when moved). A single element is
// relocated by a move then a destruction: if the move throws, the element stays alive.
TEST(VectorTest, UninitializedRelocateNonTriviallyRelocatable) {
  constexpr std::size_t kNbElems = 3;
  {
    using Type = NothrowMoveType;
    const int nbLive = Type::NbLive();
    std::allocator<Type> alloc;
    Type* src = alloc.allocate(2U * kNbElems);
    Type* dst = src + kNbElems;
    for (std::size_t i = 0; i < kNbElems; ++i) {
      amc::construct_at(src + i, static_cast<int32_t>(i + 1U));
    }
    Type::MaxNbLive() = Type::NbLive();
    EXPECT_EQ(amc::uninitialized_relocate_n(src, kNbElems, dst), std::make_pair(src + kNbElems, dst + kNbElems));
    EXPECT_EQ(Type::MaxNbLive(), nbLive + static_cast<int>(kNbElems) + 1);
    EXPECT_EQ(Type::NbLive(), nbLive + static_cast<int>(kNbElems));
    for (std::size_t i = 0; i < kNbElems; ++i) {
      EXPECT_EQ(static_cast<int32_t>(dst[i]), static_cast<int32_t>(i + 1U));
    }

    Type::MaxNbLive() = Type::NbLive();
    EXPECT_EQ(amc::uninitialized_relocate(dst, dst + kNbElems, src), src + kNbElems);
    EXPECT_EQ(Type::MaxNbLive(), nbLive + static_cast<int>(kNbElems) + 1);
    EXPECT_EQ(Type::NbLive(), nbLive + static_cast<int>(kNbElems));
    for (std::size_t i = 0; i < kNbElems; ++i) {
      EXPECT_EQ(static_cast<int32_t>(src[i]), static_cast<int32_t>(i + 1U));
    }

    EXPECT_EQ(amc::relocate_at(src + 1, dst), dst);
    EXPECT_EQ(Type::NbLive(), nbLive + static_cast<int>(kNbElems));
    EXPECT_EQ(static_cast<int32_t>(*dst), 2);
    EXPECT_EQ(amc::relocate_at(dst, src + 1), src + 1);
    EXPECT_EQ(static_cast<int32_t>(src[1]), 2);
    amc::destroy_n(src, kNbElems);
    alloc.deallocate(src, 2U * kNbElems);
    EXPECT_EQ(Type::NbLive(), nbLive);
  }
  {
    using Type = ThrowingMoveType;
    const int nbLive = Type::NbLive();
    std::allocator<Type> alloc;
    Type* src = alloc.allocate(2U * kNbElems);
    Type* dst = src + kNbElems;
    for (std::size_t i = 0; i < kNbElems; ++i) {
      amc::construct_at(src + i, static_cast<int32_t>(i + 1U));
    }
    Type::NbMovesBeforeThrow() = 1;
    EXPECT_THROW(amc::uninitialized_relocate_n(src, kNbElems, dst), MoveForbiddenException);
    Type::NbMovesBeforeThrow() = 1;
    EXPECT_THROW(amc::uninitialized_relocate(src, src + kNbElems, dst), MoveForbiddenException);
    Type::NbMovesBeforeThrow() = 0;
    EXPECT_THROW(amc::relocate_at(src, dst), MoveForbiddenException);
    Type::NbMovesBeforeThrow() = -1;
    EXPECT_EQ(Type::NbLive(), nbLive + static_cast<int>(kNbElems));
    for (std::size_t i = 0; i < kNbElems; ++i) {
      EXPECT_EQ(static_cast<int32_t>(src[i]), static_cast<int32_t>(i + 1U));
    }

    EXPECT_EQ(amc::uninitialized_relocate_n(src, kNbElems, dst), std::make_pair(src + kNbElems, dst + kNbElems));
    EXPECT_EQ(Type::NbLive(), nbLive + static_cast<int>(kNbElems));
    for (std::size_t i = 0; i < kNbElems; ++i) {
      EXPECT_EQ(static_cast<int32_t>(dst[i]), static_cast<int32_t>(i + 1U));
    }
    amc::destroy_n(dst, kNbElems);
    alloc.deallocate(src, 2U * kNbElems);
    EXPECT_EQ(Type::NbLive(), nbLive);
  }
}

// Same for the rvalue overload when moving the inserted element throws (elements are shifted with memmove here)
TEST(VectorTest, InsertMoveThrowsKeepsElements) {
  using VectorType = vector<MoveForbidden<true>>;
  VectorType v(3);
  v.reserve(4U);
  const MoveForbidden<true>* data = v.data();
  EXPECT_THROW(v.insert(v.begin() + 1, MoveForbidden<true>()), MoveForbiddenException);
  EXPECT_EQ(v.size(), 3U);
  EXPECT_EQ(v.data(), data);
}

// Exact reproduction of the first scenario reported in GitHub issue #63.
TEST(VectorTest, InsertSelfReferenceString) {
  for (bool inplace : {true, false}) {
    vector<std::string> vec;
    const std::string str("very long string much longer than SSO");
    vec.resize(6, str);
    vec[3] = "a";
    vec[5] = "b";
    ASSERT_EQ(vec[4], str);
    if (inplace) {
      vec.reserve(vec.size() + 1U);
    }
    vector<std::string>::iterator p = vec.insert(vec.begin() + 3, vec[4]);
    EXPECT_EQ(*p, str);
    EXPECT_EQ(vec[3], str);
    EXPECT_EQ(vec[4], "a");
    EXPECT_EQ(vec[5], str);
    EXPECT_EQ(vec[6], "b");
  }
}

// Exact reproduction of the second scenario reported in GitHub issue #63: the rvalue overload of push_back
// must handle an argument that aliases the vector, even when a reallocation is required to grow the container.
TEST(VectorTest, PushBackRvalueSelfReference) {
  vector<std::unique_ptr<int>> vec;
  vec.reserve(5);
  for (int i = 0; i < 5; ++i) {
    vec.push_back(std::make_unique<int>(i));
  }
  ASSERT_EQ(vec.capacity(), vec.size());  // the next push_back must reallocate
  int* d = vec.front().get();
  vec.push_back(std::move(vec.front()));
  EXPECT_EQ(vec.back().get(), d);  // the moved-from pointer landed at the back untouched
  EXPECT_FALSE(vec.front());       // the source element has been moved from
  EXPECT_NO_THROW(vec.clear());
}

template <class VectorType>
void PushBackRvalueSelfReferenceGrowImpl() {
  using Type = typename VectorType::value_type;
  VectorType vec;
  vec.reserve(5);
  for (uint32_t i = 1; i <= 5; ++i) {
    vec.push_back(Type(i));  // {1, 2, 3, 4, 5}
  }
  ASSERT_EQ(static_cast<uint32_t>(vec.capacity()), static_cast<uint32_t>(vec.size()));  // force a reallocation
  const Type frontValue = vec.front();                                                  // == Type(1)
  vec.push_back(std::move(vec.front()));
  EXPECT_EQ(static_cast<uint32_t>(vec.size()), 6U);
  EXPECT_EQ(vec.back(), frontValue);  // the front's value is preserved at the back despite the reallocation
  const Type kMiddle[]{Type(2), Type(3), Type(4), Type(5)};
  EXPECT_TRUE(std::equal(vec.begin() + 1, vec.end() - 1, kMiddle));
}

// Same as above but forcing a reallocation for both the trivially and non trivially relocatable code paths.
TEST(VectorTest, PushBackRvalueSelfReferenceGrow) {
  PushBackRvalueSelfReferenceGrowImpl<vector<ComplexNonTriviallyRelocatableType>>();
  PushBackRvalueSelfReferenceGrowImpl<vector<ComplexTriviallyRelocatableType>>();
  PushBackRvalueSelfReferenceGrowImpl<SmallVector<ComplexNonTriviallyRelocatableType, 2>>();
  PushBackRvalueSelfReferenceGrowImpl<SmallVector<ComplexTriviallyRelocatableType, 2>>();
}

// Growing beyond max_size throws ExceptionType, whatever the method adding elements, without modifying the vector.
// With 8 bits size types, the size would overflow.
template <class IntVector, class ExceptionType>
void CheckGrowBeyondMaxSizeThrows() {
  using SizeType = typename IntVector::size_type;
  const SizeType maxSize = IntVector().max_size();
  IntVector v(static_cast<SizeType>(maxSize - 5U));
  const int kTab[]{1, 2, 3, 4, 5, 6};
  EXPECT_THROW(v.insert(v.begin() + 1, kTab, kTab + 6), ExceptionType);
  EXPECT_EQ(v.size(), static_cast<SizeType>(maxSize - 5U));
  // an assignment beyond the capacity throws before destroying the elements
  const std::vector<int> tooMany(static_cast<std::size_t>(maxSize) + 1U, 7);
  EXPECT_THROW(v.assign(tooMany.begin(), tooMany.end()), ExceptionType);
  EXPECT_EQ(v, IntVector(static_cast<SizeType>(maxSize - 5U)));
  v.resize(maxSize);
#ifdef AMC_NONSTD_FEATURES
  EXPECT_THROW(v.append(1U, 0), ExceptionType);
#endif
  const int i = 4;
  EXPECT_THROW(v.push_back(0), ExceptionType);
  EXPECT_THROW(v.push_back(i), ExceptionType);
  EXPECT_THROW(v.emplace_back(0), ExceptionType);
  EXPECT_THROW(v.insert(v.begin(), 0), ExceptionType);
  EXPECT_EQ(v.size(), maxSize);
}

TEST(VectorTest, GrowBeyondMaxSizeThrows) {
  static_assert(sizeof(FixedCapacityVector<int, 255U>::size_type) == 1U, "");
  CheckGrowBeyondMaxSizeThrows<FixedCapacityVector<int, 255U>, std::out_of_range>();
  CheckGrowBeyondMaxSizeThrows<SmallVector<int, 32, std::allocator<int>, uint8_t>, std::overflow_error>();
  CheckGrowBeyondMaxSizeThrows<inplace_vector<int, 10>, std::bad_alloc>();
}

// A count which makes the new size wrap around in the widest integer type is not taken for a small one: it exceeds the
// capacity and throws, without modifying the vector.
template <class IntVector, class ExceptionType>
void CheckHugeCountThrows() {
  using SizeType = typename IntVector::size_type;
  const SizeType maxCount = std::numeric_limits<SizeType>::max();
  const IntVector expected{1, 2};
  for (SizeType count : {maxCount, static_cast<SizeType>(maxCount - 1U)}) {  // with 64 bits, the sum wraps to 1, then 0
    IntVector v(expected);
    EXPECT_THROW(v.insert(v.begin(), count, 7), ExceptionType);
#ifdef AMC_NONSTD_FEATURES
    EXPECT_THROW(v.append(count), ExceptionType);
    EXPECT_THROW(v.append(count, 7), ExceptionType);
#endif
    EXPECT_EQ(v, expected);
  }
}

TEST(VectorTest, HugeCountThrows) {
  CheckHugeCountThrows<inplace_vector<int, 4>, std::bad_alloc>();
  CheckHugeCountThrows<FixedCapacityVector<int, 4, vec::ExceptionGrowingPolicy, uint64_t>, std::out_of_range>();
  CheckHugeCountThrows<vector<int, std::allocator<int>, uint64_t>, std::overflow_error>();
  CheckHugeCountThrows<SmallVector<int, 4, amc::allocator<int>, uint64_t>, std::overflow_error>();
}

// The default size type of a FixedCapacityVector is the smallest one holding its capacity
static_assert(std::is_same<vec::SmallestSizeType<0>::type, uint8_t>::value, "");
static_assert(std::is_same<vec::SmallestSizeType<255>::type, uint8_t>::value, "");
static_assert(std::is_same<vec::SmallestSizeType<256>::type, uint16_t>::value, "");
static_assert(std::is_same<vec::SmallestSizeType<65535>::type, uint16_t>::value, "");
static_assert(std::is_same<vec::SmallestSizeType<65536>::type, uint32_t>::value, "");
static_assert(std::is_same<vec::SmallestSizeType<4294967295U>::type, uint32_t>::value, "");
static_assert(std::is_same<vec::SmallestSizeType<4294967296U>::type, uint64_t>::value, "");

// IsInRange tells whether a pointer designates one of the elements of a range, its end excluded
TEST(VectorTest, IsInRange) {
  const int tab[]{0, 1, 2, 3, 4};
  const int other = 5;
  EXPECT_FALSE(vec::IsInRange(tab, tab + 1, 3U));
  EXPECT_TRUE(vec::IsInRange(tab + 1, tab + 1, 3U));
  EXPECT_TRUE(vec::IsInRange(tab + 3, tab + 1, 3U));
  EXPECT_FALSE(vec::IsInRange(tab + 4, tab + 1, 3U));
  EXPECT_FALSE(vec::IsInRange(tab + 1, tab + 1, 0U));
  EXPECT_FALSE(vec::IsInRange(&other, tab, 5U));
  EXPECT_TRUE(vec::IsInRange(tab + 4, tab, static_cast<signed char>(5)));
}

/// Capacities taken by a vector while 'nbElems' elements are pushed back, starting from its initial one.
template <class VectorType>
std::vector<std::size_t> GrowthCapacities(int nbElems) {
  VectorType v;
  std::vector<std::size_t> capacities{static_cast<std::size_t>(v.capacity())};
  for (int i = 0; i < nbElems; ++i) {
    v.emplace_back();
    if (static_cast<std::size_t>(v.capacity()) != capacities.back()) {
      capacities.push_back(static_cast<std::size_t>(v.capacity()));
    }
  }
  return capacities;
}

// The capacity of a growing vector doubles while it takes fewer bytes than vec::kMaxDoublingBytes (reallocating a small
// block costs more than the memory left unused), then grows by a factor of 1.5 to save memory.
TEST(VectorTest, GrowthFactor) {
  using Sizes = std::vector<std::size_t>;
  using SmallIntVector = SmallVector<int32_t, 4>;
  using Elem1500 = std::array<char, 1500>;
  using Elem5000 = std::array<char, 5000>;
  using Elem5000StdVector = vector<Elem5000, std::allocator<Elem5000>>;
  static_assert(vec::kMaxDoublingBytes == 4096U, "the expected capacities depend on it");
  EXPECT_EQ(GrowthCapacities<vector<int32_t>>(2500),
            Sizes({0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 1536, 2304, 3456}));
  // From the inline storage to the dynamic one, then within the dynamic one
  EXPECT_EQ(GrowthCapacities<SmallIntVector>(40), Sizes({4, 8, 16, 32, 64}));
  // 2 elements take fewer than 4096 bytes, 4 elements more
  EXPECT_EQ(GrowthCapacities<vector<Elem1500>>(10), Sizes({0, 1, 2, 4, 6, 9, 14}));
  // Without 'reallocate' in the allocator
  EXPECT_EQ(GrowthCapacities<Elem5000StdVector>(5), Sizes({0, 1, 2, 3, 5}));
}

// An assignment beyond the capacity allocates exactly the assigned number of elements, like std::vector. As they would
// all be overwritten, the elements are destroyed, neither relocated to the new storage nor assigned. The assigned
// value is not copied either when it is one of the elements: the copies are constructed before they are destroyed.
template <class VectorType>
void CheckAssignBeyondCapacity() {
  using Type = typename VectorType::value_type;
  using SzType = typename VectorType::size_type;
  std::vector<Type> values;
  for (int i = 0; i < 20; ++i) {
    values.emplace_back(static_cast<uint32_t>(i + 10));
  }
  TypeStats& stats = TypeStats::_stats;
  for (int method = 0; method < 3; ++method) {
    for (int nbElems : {0, 1, 3, 6}) {  // from the inline storage of a SmallVector, then from a dynamic one
      VectorType v;
      for (int i = 0; i < nbElems; ++i) {
        v.emplace_back(static_cast<uint32_t>(i + 1));
      }
      const SzType count = static_cast<SzType>(v.capacity() + 1U);
      const auto last = values.begin() + static_cast<std::ptrdiff_t>(count);
      const Type& value = v.empty() ? values[0] : v.back();
      const VectorType expected = method == 0 ? VectorType(count, value) : VectorType(values.begin(), last);
      stats = TypeStats();
      stats.start();
      if (method == 0) {
        v.assign(count, value);
      } else if (method == 1) {
        v.assign(values.begin(), last);
      } else {
        v = expected;
      }
      stats.end();
      EXPECT_EQ(v, expected);
      EXPECT_EQ(v.capacity(), count);
      EXPECT_EQ(stats._nbCopyConstructs, static_cast<std::size_t>(count));
      EXPECT_EQ(stats._nbMoveConstructs + stats._nbMoveAssignments + stats._nbCopyAssignments, 0U);
    }
  }
}

TEST(VectorTest, AssignBeyondCapacity) {
  using NonTrivRelocType = ComplexNonTriviallyRelocatableType;
  using TrivRelocType = ComplexTriviallyRelocatableType;
  CheckAssignBeyondCapacity<vector<NonTrivRelocType>>();
  CheckAssignBeyondCapacity<SmallVector<NonTrivRelocType, 2>>();
  // Not reallocated, even with 'reallocate'
  CheckAssignBeyondCapacity<vector<TrivRelocType>>();
  CheckAssignBeyondCapacity<SmallVector<TrivRelocType, 2>>();
  CheckAssignBeyondCapacity<vector<TrivRelocType, std::allocator<TrivRelocType>>>();
}

// The basic allocator of amc::allocator reallocates small blocks by a copy and larger ones with 'realloc': both keep
// the bytes fitting in the new block, when growing as well as when shrinking. A null pointer is allocated.
TEST(VectorTest, SimpleAllocatorReallocate) {
  constexpr std::size_t kMaxCopiedSize = SimpleAllocator::kMaxCopiedSize;
  const unsigned char kBytes[]{1, 2, 3, 4, 5, 6, 7, 8};
  SimpleAllocator alloc;
  std::size_t size = sizeof(kBytes);
  auto* p = static_cast<unsigned char*>(alloc.reallocate(nullptr, 0, size));
  std::copy(std::begin(kBytes), std::end(kBytes), p);
  // copy, 'realloc' growing, 'realloc' shrinking, copy shrinking
  for (std::size_t newSize : {kMaxCopiedSize, 2U * kMaxCopiedSize, kMaxCopiedSize + 1U, std::size_t{4}}) {
    p = static_cast<unsigned char*>(alloc.reallocate(p, size, newSize));
    size = newSize;
    EXPECT_TRUE(std::equal(p, p + std::min(size, sizeof(kBytes)), kBytes));
  }
  alloc.deallocate(p, size);
}

TEST(VectorTest, RelocatabilityAvoidsMoveOperations) {
  // Allocates its storage: TestReallocateAllocator does not reallocate a null pointer
  vector<MoveForbidden<true>, BasicAllocatorWrapper<MoveForbidden<true>, TestReallocateAllocator>> v(10);
  EXPECT_EQ(v.capacity(), v.size());
  // Should use TestAllocator::reallocate: no forbidden move / new allocate operation
  EXPECT_NO_THROW(v.emplace_back());

  vector<MoveForbidden<false>, BasicAllocatorWrapper<MoveForbidden<false>, TestReallocateAllocator>> v2(10);
  EXPECT_EQ(v2.capacity(), v2.size());
  // Cannot use reallocate as type is not trivially relocatable: attempt to use bigger allocate should fail
  EXPECT_THROW(v2.emplace_back(), BiggerAllocateException);

  vector<MoveForbidden<false>, BasicAllocatorWrapper<MoveForbidden<false>, TestAllocator>> v3(10);
  EXPECT_EQ(v3.capacity(), v3.size());
  // Cannot use reallocate as type is not trivially relocatable: attempt to use forbidden move operations
  EXPECT_THROW(v3.emplace_back(), MoveForbiddenException);
}

// Vectors of vectors whose allocator knows its own address move these vectors when they relocate them (grow, insert,
// erase, shrink), instead of copying their bytes: the allocators are then never used at a stale address.
template <class OuterVector>
void CheckNestedVectorsRelocateAllocators() {
  using InnerVector = typename OuterVector::value_type;
  static_assert(!is_trivially_relocatable<InnerVector>::value, "");
  const int64_t nbStaleAddresses = SelfAddressCheck::NbStaleAddresses();
  {
    OuterVector v;
    for (int i = 0; i < 20; ++i) {
      v.emplace_back(3U, i);
    }
    v.insert(v.begin(), InnerVector(3U, -1));
    v.erase(v.begin() + 1);
    v.shrink_to_fit();
    for (InnerVector& inner : v) {
      inner.push_back(42);
    }
    ASSERT_EQ(v.size(), 20U);
    EXPECT_EQ(v.front(), InnerVector({-1, -1, -1, 42}));
    EXPECT_EQ(v[1], InnerVector({1, 1, 1, 42}));
    EXPECT_EQ(v.back(), InnerVector({19, 19, 19, 42}));
  }
  EXPECT_EQ(SelfAddressCheck::NbStaleAddresses(), nbStaleAddresses);
}

TEST(VectorTest, NestedVectorsRelocateAllocators) {
  using InnerVector = vector<int, SelfAddressAllocator<int>>;
  using InnerSmallVector = SmallVector<int, 2, BasicAllocatorWrapper<int, SelfAddressBasicAllocator>>;
  CheckNestedVectorsRelocateAllocators<vector<InnerVector>>();
  CheckNestedVectorsRelocateAllocators<vector<InnerVector, std::allocator<InnerVector>>>();
  CheckNestedVectorsRelocateAllocators<SmallVector<InnerVector, 4>>();
  CheckNestedVectorsRelocateAllocators<vector<InnerSmallVector>>();
  CheckNestedVectorsRelocateAllocators<SmallVector<InnerSmallVector, 4, std::allocator<InnerSmallVector>>>();
}

TEST(VectorTest, BasicAllocatorWrapperOfStatelessAllocatorsAreEqual) {
  using IntAlloc = BasicAllocatorWrapper<int, SimpleAllocator>;
  using CharAlloc = BasicAllocatorWrapper<char, SimpleAllocator>;
  EXPECT_TRUE(IntAlloc() == CharAlloc());
  EXPECT_FALSE(IntAlloc() != CharAlloc());
}

// BasicSingletonAllocatorAdaptor is a basic allocator calling the singleton 'instance()' of a class: the vectors grow
// with its 'reallocate' for trivially relocatable elements, with 'allocate' and 'deallocate' otherwise.
TEST(VectorTest, BasicSingletonAllocatorAdaptor) {
  using BasicAlloc = BasicSingletonAllocatorAdaptor<SingletonCountingAllocator>;
  using Type = ComplexNonTriviallyRelocatableType;
  static_assert(is_trivially_relocatable<BasicAllocatorWrapper<int, BasicAlloc>>::value, "");
  EXPECT_TRUE((BasicAllocatorWrapper<int, BasicAlloc>() == BasicAllocatorWrapper<char, BasicAlloc>()));
  const int64_t nbLiveAllocations = CountingAllocator::NbLiveAllocations();
  {
    vector<int, BasicAllocatorWrapper<int, BasicAlloc>> v;
    SmallVector<Type, 2, BasicAllocatorWrapper<Type, BasicAlloc>> sv;
    for (int i = 0; i < 100; ++i) {
      v.push_back(i);
      sv.emplace_back(static_cast<uint32_t>(i));
    }
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations + 2);
    v.erase(v.begin() + 1, v.end());
    sv.erase(sv.begin() + 1, sv.end());
    v.shrink_to_fit();
    sv.shrink_to_fit();  // back to the inline storage
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations + 1);
    EXPECT_EQ(v, (vector<int, BasicAllocatorWrapper<int, BasicAlloc>>{0}));
    ASSERT_EQ(sv.size(), 1U);
    EXPECT_EQ(sv.front(), Type(0U));
  }
  EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations);
}

// Wrappers of basic allocators with a state compare them: an allocator is equal to itself and to its copies.
TEST(VectorTest, BasicAllocatorWrapperOfStatefulAllocators) {
  const ArenaAllocatorOf<int> alloc;
  EXPECT_TRUE(alloc == alloc);
  EXPECT_TRUE(alloc == ArenaAllocatorOf<int>(alloc));
  EXPECT_TRUE(alloc == ArenaAllocatorOf<char>(alloc));
  EXPECT_FALSE(alloc != ArenaAllocatorOf<char>(alloc));
  EXPECT_FALSE(alloc == ArenaAllocatorOf<int>(ArenaAllocator(1)));
  EXPECT_TRUE(alloc != ArenaAllocatorOf<char>(ArenaAllocator(1)));
}

// The number of bytes to allocate cannot wrap around: allocators throw beyond their max_size(), which also limits the
// max_size() of the vectors, whose size type may count more elements than size_t can count bytes.
TEST(VectorTest, AllocationSizeOverflow) {
  amc::allocator<int> alloc;
  EXPECT_THROW(alloc.allocate(alloc.max_size() + 1U), std::bad_alloc);
  amc::allocator<OverAlignedType> overAlignedAlloc;
  EXPECT_THROW(overAlignedAlloc.allocate(overAlignedAlloc.max_size() + 1U), std::bad_alloc);

  using VectorType = vector<int, amc::allocator<int>, uint64_t>;
  VectorType v{1, 2};
  EXPECT_EQ(v.max_size(), alloc.max_size());
  EXPECT_THROW(v.reserve(alloc.max_size() + 1U), std::overflow_error);
  EXPECT_EQ(v, VectorType({1, 2}));
}

// Like 'free', amc::allocator deallocates a null pointer, including for over-aligned types (whose allocated blocks
// start before their elements).
TEST(VectorTest, AllocatorDeallocatesNullPointer) {
  amc::allocator<int>().deallocate(nullptr, 0U);
  amc::allocator<OverAlignedType>().deallocate(nullptr, 0U);
}

// Allocators with a state are handled like in the standard containers: memory is only deallocated by an allocator
// equal to the one that allocated it, and allocators propagate according to their traits.
template <class VectorType>
void CheckStatefulAllocator() {
  using Alloc = typename VectorType::allocator_type;
  constexpr bool kPropagate = std::allocator_traits<Alloc>::propagate_on_container_move_assignment::value;
  const Alloc alloc1(ArenaAllocator(1));
  const Alloc alloc2(ArenaAllocator(2));
  const int64_t nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  const int64_t nbArenaMismatches = ArenaAllocator::NbArenaMismatches();
  const std::vector<int> smallValues{1};
  const std::vector<int> largeValues{1, 2, 3, 4, 5};
  for (const std::vector<int>* values : {&smallValues, &largeValues}) {
    const VectorType v(values->begin(), values->end(), alloc1);

    VectorType copy(v);
    EXPECT_EQ(copy.get_allocator(), alloc1);  // select_on_container_copy_construction: a copy by default
    VectorType moved(std::move(copy));
    EXPECT_EQ(moved.get_allocator(), alloc1);
    EXPECT_EQ(moved, v);
    VectorType movedWithAlloc(std::move(moved), alloc2);  // elements moved one by one to the memory of 'alloc2'
    EXPECT_EQ(movedWithAlloc.get_allocator(), alloc2);
    EXPECT_EQ(movedWithAlloc, v);
    const int* data = movedWithAlloc.data();
    VectorType movedWithEqualAlloc(std::move(movedWithAlloc), alloc2);  // equal allocators: memory is stolen
    EXPECT_EQ(movedWithEqualAlloc, v);
    if (values == &largeValues) {
      EXPECT_EQ(movedWithEqualAlloc.data(), data);
    }

    for (const std::vector<int>* lhsValues : {&smallValues, &largeValues}) {
      VectorType copyAssigned(lhsValues->begin(), lhsValues->end(), alloc2);
      copyAssigned = v;
      EXPECT_EQ(copyAssigned, v);
      EXPECT_EQ(copyAssigned.get_allocator(), kPropagate ? alloc1 : alloc2);

      VectorType copyAssignedEqualAlloc(lhsValues->begin(), lhsValues->end(), alloc1);
      const int* lhsData = copyAssignedEqualAlloc.data();
      copyAssignedEqualAlloc = v;  // equal allocators: memory is kept if it is large enough
      EXPECT_EQ(copyAssignedEqualAlloc, v);
      EXPECT_EQ(copyAssignedEqualAlloc.get_allocator(), alloc1);
      if (values->size() <= lhsValues->size()) {
        EXPECT_EQ(copyAssignedEqualAlloc.data(), lhsData);
      }

      VectorType moveAssigned(lhsValues->begin(), lhsValues->end(), alloc2);
      VectorType rhs(v);
      moveAssigned = std::move(rhs);
      EXPECT_EQ(moveAssigned, v);
      EXPECT_EQ(moveAssigned.get_allocator(), kPropagate ? alloc1 : alloc2);

      VectorType moveAssignedEqualAlloc(lhsValues->begin(), lhsValues->end(), alloc1);
      VectorType rhsEqualAlloc(v);
      const int* rhsData = rhsEqualAlloc.data();
      moveAssignedEqualAlloc = std::move(rhsEqualAlloc);  // equal allocators: memory is stolen
      EXPECT_EQ(moveAssignedEqualAlloc, v);
      if (values == &largeValues) {
        EXPECT_EQ(moveAssignedEqualAlloc.data(), rhsData);
      }

      // swapping containers of unequal allocators which do not propagate is undefined behavior
      const Alloc& lhsAlloc = kPropagate ? alloc2 : alloc1;
      VectorType lhs(lhsValues->begin(), lhsValues->end(), lhsAlloc);
      VectorType other(v);
      lhs.swap(other);
      EXPECT_EQ(lhs, v);
      EXPECT_EQ(lhs.get_allocator(), alloc1);
      EXPECT_EQ(other, VectorType(lhsValues->begin(), lhsValues->end()));
      EXPECT_EQ(other.get_allocator(), lhsAlloc);
    }
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbArenaMismatches);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
}

TEST(VectorTest, StatefulAllocator) {
  CheckStatefulAllocator<vector<int, ArenaAllocatorOf<int>>>();
  CheckStatefulAllocator<vector<int, PropagatingArenaAllocator<int>>>();
  CheckStatefulAllocator<SmallVector<int, 2, ArenaAllocatorOf<int>>>();
  CheckStatefulAllocator<SmallVector<int, 2, PropagatingArenaAllocator<int>>>();
}

// Vectors only exchange their dynamic storages if their allocators are equal.
TEST(VectorTest, StatefulAllocatorDynamicStorageExchange) {
  using Alloc = ArenaAllocatorOf<int>;
  const Alloc alloc1(ArenaAllocator(1));
  const int64_t nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  const int64_t nbArenaMismatches = ArenaAllocator::NbArenaMismatches();
  {
    // SmallVector stealing the dynamic storage of a vector takes its allocator
    vector<int, Alloc> v({1, 2, 3}, alloc1);
    SmallVector<int, 2, Alloc> sv(std::move(v));
    EXPECT_EQ(sv.get_allocator(), alloc1);
    EXPECT_EQ(sv, (SmallVector<int, 2, Alloc>{1, 2, 3}));
#ifdef AMC_NONSTD_FEATURES
    // deep swaps, between all the flavors of vectors with a dynamic storage
    vector<int, Alloc> other({4, 5, 6, 7}, Alloc(ArenaAllocator(2)));
    other.swap2(sv);
    EXPECT_EQ(other, (vector<int, Alloc>{1, 2, 3}));
    EXPECT_EQ(sv, (SmallVector<int, 2, Alloc>{4, 5, 6, 7}));
    EXPECT_EQ(sv.get_allocator(), alloc1);
    sv.swap2(other);
    EXPECT_EQ(other, (vector<int, Alloc>{4, 5, 6, 7}));
    EXPECT_EQ(sv, (SmallVector<int, 2, Alloc>{1, 2, 3}));
    SmallVector<int, 3, Alloc> otherSmallVector({8, 9, 10, 11}, Alloc(ArenaAllocator(2)));
    sv.swap2(otherSmallVector);
    EXPECT_EQ(otherSmallVector, (SmallVector<int, 3, Alloc>{1, 2, 3}));
    EXPECT_EQ(sv, (SmallVector<int, 2, Alloc>{8, 9, 10, 11}));
    EXPECT_EQ(sv.get_allocator(), alloc1);
#endif
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbArenaMismatches);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
}

/// Deleter of a std::unique_ptr which is not trivially relocatable (not trivially copyable).
struct NonTriviallyRelocatableDeleter {
  NonTriviallyRelocatableDeleter() = default;
  NonTriviallyRelocatableDeleter(const NonTriviallyRelocatableDeleter&) {}
  void operator()(int* p) const { delete p; }
};

// Expected trait of the standard library types declared trivially relocatable by amc, with the same conditions as
// type_traits.hpp: all of them unless AMC_NO_STD_TRIVIALLY_RELOCATABLE is defined, std::vector not in the debug modes
// of the standard libraries, std::optional not with AddressSanitizer in the MSVC STL, and std::string and std::deque
// on request, for the implementations in which they are (std::string not with AddressSanitizer, std::deque not in the
// debug modes).
#if defined(__SANITIZE_ADDRESS__)
#define AMC_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define AMC_TEST_ASAN 1
#endif
#endif

#ifdef AMC_NO_STD_TRIVIALLY_RELOCATABLE
constexpr bool kStdTriviallyRelocatable = false;
#else
constexpr bool kStdTriviallyRelocatable = true;
#endif

#if defined(_GLIBCXX_DEBUG) || defined(_LIBCPP_ENABLE_DEBUG_MODE) || defined(_LIBCPP_DEBUG) || \
    (defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0)
constexpr bool kStdVectorTriviallyRelocatable = false;
constexpr bool kStdDequeTriviallyRelocatable = false;
#else
constexpr bool kStdVectorTriviallyRelocatable = kStdTriviallyRelocatable;
#if defined(AMC_STD_DEQUE_TRIVIALLY_RELOCATABLE) && (defined(__GLIBCXX__) || defined(_LIBCPP_VERSION))
constexpr bool kStdDequeTriviallyRelocatable = true;
#else
constexpr bool kStdDequeTriviallyRelocatable = false;  // the MSVC STL allocates a proxy pointing back to the deque
#endif
#endif

#if defined(_MSVC_STL_VERSION) && defined(AMC_TEST_ASAN)
constexpr bool kStdOptionalTriviallyRelocatable = false;
#else
constexpr bool kStdOptionalTriviallyRelocatable = kStdTriviallyRelocatable;
#endif

#if defined(AMC_STD_STRING_TRIVIALLY_RELOCATABLE) && !defined(AMC_TEST_ASAN) &&                      \
    ((defined(_LIBCPP_VERSION) && !defined(_LIBCPP_ENABLE_DEBUG_MODE) && !defined(_LIBCPP_DEBUG)) || \
     (defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0) ||                                   \
     (defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI == 0))
constexpr bool kStdStringTriviallyRelocatable = true;
#else
constexpr bool kStdStringTriviallyRelocatable = false;
#endif

// The standard library types which hold no pointer to themselves in the major implementations are trivially
// relocatable if what they store is: vectors of them grow with 'realloc', and shift them with 'memmove', which keeps
// their ownership. std::pair and std::allocator always are, as in the previous versions of amc.
TEST(VectorTest, StandardTypesTriviallyRelocatable) {
  static_assert(is_trivially_relocatable<std::unique_ptr<int>>::value == kStdTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::unique_ptr<int[]>>::value == kStdTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::unique_ptr<int, NonTriviallyRelocatableDeleter>>::value, "");
  static_assert(is_trivially_relocatable<std::shared_ptr<int>>::value == kStdTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::weak_ptr<int>>::value == kStdTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::exception_ptr>::value == kStdTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::tuple<>>::value, "");  // trivially copyable
  static_assert(is_trivially_relocatable<std::tuple<int, std::unique_ptr<int>>>::value == kStdTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::tuple<int, ComplexNonTriviallyRelocatableType>>::value, "");
  static_assert(is_trivially_relocatable<std::pair<int, std::allocator<int>>>::value, "");
  static_assert(is_trivially_relocatable<std::pair<int, std::shared_ptr<int>>>::value == kStdTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::pair<int, ComplexNonTriviallyRelocatableType>>::value, "");
  static_assert(is_trivially_relocatable<std::array<std::unique_ptr<int>, 2>>::value == kStdTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::array<ComplexNonTriviallyRelocatableType, 2>>::value, "");
  static_assert(is_trivially_relocatable<std::vector<int>>::value == kStdVectorTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::vector<bool>>::value == kStdVectorTriviallyRelocatable, "");
  // the elements of a std::vector are on the heap, its allocator is in the object
  static_assert(is_trivially_relocatable<std::vector<ComplexNonTriviallyRelocatableType>>::value ==
                    kStdVectorTriviallyRelocatable,
                "");
  static_assert(!is_trivially_relocatable<std::vector<int, SelfAddressAllocator<int>>>::value, "");
  static_assert(
      is_trivially_relocatable<std::optional<std::unique_ptr<int>>>::value == kStdOptionalTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::optional<ComplexNonTriviallyRelocatableType>>::value, "");
  static_assert(is_trivially_relocatable<std::variant<int, std::shared_ptr<int>>>::value == kStdTriviallyRelocatable,
                "");
  static_assert(!is_trivially_relocatable<std::variant<int, ComplexNonTriviallyRelocatableType>>::value, "");
#ifdef __cpp_lib_expected
  static_assert(is_trivially_relocatable<std::expected<std::unique_ptr<int>, std::exception_ptr>>::value ==
                    kStdTriviallyRelocatable,
                "");
  static_assert(
      is_trivially_relocatable<std::expected<const void, std::unique_ptr<int>>>::value == kStdTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::expected<int, ComplexNonTriviallyRelocatableType>>::value, "");
#endif
  static_assert(is_trivially_relocatable<std::string>::value == kStdStringTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::wstring>::value == kStdStringTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::pair<std::string, int>>::value == kStdStringTriviallyRelocatable, "");
  static_assert(vec::CanReallocate<allocator<std::unique_ptr<int>>>::value == kStdTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::forward_list<int>>::value == kStdVectorTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<std::deque<int>>::value == kStdDequeTriviallyRelocatable, "");
  static_assert(
      is_trivially_relocatable<std::deque<ComplexNonTriviallyRelocatableType>>::value == kStdDequeTriviallyRelocatable,
      "");
  // cv-qualified types are relocatable as their unqualified type: the values of map-like vectors grow with 'realloc'
  static_assert(is_trivially_relocatable<const std::unique_ptr<int>>::value == kStdTriviallyRelocatable, "");
  static_assert(is_trivially_relocatable<const volatile std::shared_ptr<int>>::value == kStdTriviallyRelocatable, "");
  static_assert(
      vec::CanReallocate<allocator<std::pair<const std::unique_ptr<int>, int>>>::value == kStdTriviallyRelocatable, "");
  static_assert(!is_trivially_relocatable<std::pair<const ComplexNonTriviallyRelocatableType, int>>::value, "");
  static_assert(is_trivially_relocatable<const ComplexTriviallyRelocatableType>::value, "");  // member type

  vector<std::unique_ptr<int>> uniquePtrs;
  SmallVector<std::shared_ptr<int>, 2> sharedPtrs;
  const std::shared_ptr<int> shared = std::make_shared<int>(-1);
  for (int i = 0; i < 100; ++i) {
    uniquePtrs.push_back(std::unique_ptr<int>(new int(i)));
    sharedPtrs.push_back(shared);
  }
  uniquePtrs.insert(uniquePtrs.begin(), std::unique_ptr<int>(new int(100)));
  uniquePtrs.erase(uniquePtrs.begin() + 1, uniquePtrs.begin() + 51);
  sharedPtrs.erase(sharedPtrs.begin(), sharedPtrs.begin() + 10);
  sharedPtrs.insert(sharedPtrs.begin(), 5, std::make_shared<int>(-2));
  ASSERT_EQ(uniquePtrs.size(), 51U);
  EXPECT_EQ(*uniquePtrs[0], 100);
  for (int i = 1; i < 51; ++i) {
    EXPECT_EQ(*uniquePtrs[static_cast<uint32_t>(i)], 49 + i);
  }
  EXPECT_EQ(shared.use_count(), 91);  // 'shared' and its 90 copies in the vector
  EXPECT_EQ(sharedPtrs.front().use_count(), 5);
  sharedPtrs.clear();
  EXPECT_EQ(shared.use_count(), 1);

  // containers of standard containers, optionals and variants owning memory
  vector<std::vector<int>> vectors;
  SmallVector<std::optional<std::unique_ptr<int>>, 3> optionals;
  vector<std::variant<int, std::shared_ptr<int>, std::array<std::unique_ptr<int>, 2>>> variants;
  for (int i = 0; i < 100; ++i) {
    vectors.emplace_back(static_cast<std::size_t>(i % 7), i);
    if (i % 3 == 0) {
      optionals.emplace_back();
    } else {
      optionals.emplace_back(std::unique_ptr<int>(new int(i)));
    }
    if (i % 3 == 0) {
      variants.emplace_back(i);
    } else if (i % 3 == 1) {
      variants.emplace_back(shared);
    } else {
      variants.emplace_back(std::array<std::unique_ptr<int>, 2>{std::unique_ptr<int>(new int(i)), nullptr});
    }
  }
  vectors.insert(vectors.begin() + 1, std::vector<int>(3, -1));
  vectors.erase(vectors.begin() + 2, vectors.begin() + 52);
  optionals.erase(optionals.begin(), optionals.begin() + 50);
  optionals.insert(optionals.begin() + 2, std::unique_ptr<int>(new int(-1)));
  variants.erase(variants.begin(), variants.begin() + 30);
  variants.shrink_to_fit();
  ASSERT_EQ(vectors.size(), 51U);
  EXPECT_EQ(vectors[0], std::vector<int>{});
  EXPECT_EQ(vectors[1], std::vector<int>(3, -1));
  for (int i = 51; i < 100; ++i) {
    EXPECT_EQ(vectors[static_cast<uint32_t>(i - 49)], std::vector<int>(static_cast<std::size_t>(i % 7), i));
  }
  ASSERT_EQ(optionals.size(), 51U);
  EXPECT_EQ(**optionals[2], -1);
  for (int i = 50; i < 100; ++i) {
    const auto& optional = optionals[static_cast<uint32_t>(i - 50 + (i >= 52 ? 1 : 0))];
    EXPECT_EQ(optional.has_value(), i % 3 != 0);
    if (optional.has_value()) {
      EXPECT_EQ(**optional, i);
    }
  }
  ASSERT_EQ(variants.size(), 70U);
  EXPECT_EQ(shared.use_count(), 1 + 23);  // the variants of i = 31, 34... 97 kept
  for (int i = 30; i < 100; ++i) {
    const auto& variant = variants[static_cast<uint32_t>(i - 30)];
    ASSERT_EQ(variant.index(), static_cast<std::size_t>(i % 3));
    if (i % 3 == 0) {
      EXPECT_EQ(std::get<0>(variant), i);
    } else if (i % 3 == 2) {
      EXPECT_EQ(*std::get<2>(variant)[0], i);
      EXPECT_EQ(std::get<2>(variant)[1], nullptr);
    }
  }
  variants.clear();
  EXPECT_EQ(shared.use_count(), 1);

  std::forward_list<int> list{1, 2, 3};
  vector<std::forward_list<int>> lists(3, list);
  lists.insert(lists.begin() + 1, std::forward_list<int>{4});
  lists.erase(lists.begin());
  lists.shrink_to_fit();
  ASSERT_EQ(lists.size(), 3U);
  EXPECT_EQ(lists[0], std::forward_list<int>{4});
  EXPECT_EQ(lists[1], list);
  EXPECT_EQ(lists[2], list);

  // deques of several blocks, starting inside one: their iterators and their maps follow them when they are relocated
  std::deque<int> deque(1000, -1);
  for (int i = 0; i < 1000; ++i) {
    deque.push_front(i);
  }
  vector<std::deque<int>> deques(3, deque);
  deques.insert(deques.begin() + 1, std::deque<int>{4});
  deques.erase(deques.begin());
  deques.shrink_to_fit();
  ASSERT_EQ(deques.size(), 3U);
  EXPECT_EQ(deques[0], std::deque<int>{4});
  EXPECT_EQ(deques[1], deque);
  deques[2].pop_back();
  deques[2].push_front(-2);
  ASSERT_EQ(deques[2].size(), deque.size());
  EXPECT_EQ(deques[2].front(), -2);
  EXPECT_TRUE(std::equal(deques[2].begin() + 1, deques[2].end(), deque.begin()));
}

// Inserting and erasing in the middle of a std::vector move assigns the shifted elements: a container whose allocator
// does not propagate on move assignment (std::pmr::polymorphic_allocator, ArenaAllocatorOf) keeps its allocator, each
// slot keeps its own. Such containers are not trivially relocatable, as a relocation would move their allocators along
// with their elements. The allocators of containers propagating on move assignment move along in both cases.
template <class VectorType>
void CheckShiftedElementsAllocators() {
  using Elem = typename VectorType::value_type;
  using Alloc = typename Elem::allocator_type;
  const int64_t nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  const int64_t nbArenaMismatches = ArenaAllocator::NbArenaMismatches();
  {
    // the same capacity in both vectors, so that none of them reallocates (moving all the elements)
    std::vector<Elem> ref;
    VectorType v;
    ref.reserve(16U);
    v.reserve(16U);
    for (int arena = 1; arena <= 6; ++arena) {
      ref.emplace_back(2U, arena, Alloc(ArenaAllocator(arena)));
      v.emplace_back(2U, arena, Alloc(ArenaAllocator(arena)));
    }
    // The allocators of the elements in [firstUnspecified, lastUnspecified) are not compared (see "insert range")
    const auto check = [&ref, &v](const char* operation, std::size_t firstUnspecified = 0,
                                  std::size_t lastUnspecified = 0) {
      ASSERT_EQ(v.size(), ref.size()) << operation;
      for (std::size_t pos = 0; pos < ref.size(); ++pos) {
        const Elem& elem = v[static_cast<typename VectorType::size_type>(pos)];
        EXPECT_EQ(elem, ref[pos]) << operation;
        if (pos < firstUnspecified || lastUnspecified <= pos) {
          EXPECT_EQ(elem.get_allocator(), ref[pos].get_allocator()) << operation << " at " << pos;
        }
      }
    };
    ref.erase(ref.begin());
    v.erase(v.begin());
    check("erase");
    ref.erase(ref.begin() + 1, ref.begin() + 3);
    v.erase(v.begin() + 1, v.begin() + 3);
    check("erase range");
    const Elem value(3U, -1, Alloc(ArenaAllocator(10)));
    ref.insert(ref.begin() + 1, value);
    v.insert(v.begin() + 1, value);
    check("insert");
    ref.insert(ref.begin(), 2U, value);
    v.insert(v.begin(), 2U, value);
    check("insert count");
    ref.emplace(ref.begin() + 2, 1U, -2, Alloc(ArenaAllocator(11)));
    v.emplace(v.begin() + 2, 1U, -2, Alloc(ArenaAllocator(11)));
    check("emplace");
    const std::array<Elem, 3> values{Elem(1U, -3, Alloc(ArenaAllocator(12))), Elem(1U, -4, Alloc(ArenaAllocator(13))),
                                     Elem(1U, -5, Alloc(ArenaAllocator(14)))};
    ref.insert(ref.begin() + 5, values.begin(), values.end());
    v.insert(v.begin() + 5, values.begin(), values.end());
    // The standard does not specify whether the new elements replacing shifted ones are assigned or constructed: the
    // MSVC STL destroys the shifted elements and copy constructs the new ones (they get the allocators of their
    // sources), libstdc++, libc++ and amc assign them (they keep the allocators of the slots)
    check("insert range", 5U, 5U + values.size());
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbArenaMismatches);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
}

TEST(VectorTest, StandardContainersOfNonPropagatingAllocators) {
  static_assert(!is_trivially_relocatable<std::vector<int, ArenaAllocatorOf<int>>>::value, "");
  static_assert(!is_trivially_relocatable<std::forward_list<int, ArenaAllocatorOf<int>>>::value, "");
  static_assert(!is_trivially_relocatable<std::deque<int, ArenaAllocatorOf<int>>>::value, "");
  using ArenaString = std::basic_string<char, std::char_traits<char>, ArenaAllocatorOf<char>>;
  static_assert(!is_trivially_relocatable<ArenaString>::value, "");
  static_assert(is_trivially_relocatable<std::vector<int, PropagatingArenaAllocator<int>>>::value ==
                    kStdVectorTriviallyRelocatable,
                "");
  static_assert(
      is_trivially_relocatable<std::deque<int, PropagatingArenaAllocator<int>>>::value == kStdDequeTriviallyRelocatable,
      "");
#ifdef __cpp_lib_memory_resource
  static_assert(!is_trivially_relocatable<std::pmr::vector<int>>::value, "");
#endif

  CheckShiftedElementsAllocators<vector<std::vector<int, ArenaAllocatorOf<int>>>>();
  CheckShiftedElementsAllocators<SmallVector<std::vector<int, ArenaAllocatorOf<int>>, 16>>();
  CheckShiftedElementsAllocators<vector<std::forward_list<int, ArenaAllocatorOf<int>>>>();
  CheckShiftedElementsAllocators<vector<std::vector<int, PropagatingArenaAllocator<int>>>>();
  CheckShiftedElementsAllocators<vector<std::deque<int, PropagatingArenaAllocator<int>>>>();
}

TEST(VectorTest, RelocatabilityAgainstRefVector) {
  using Vec1 = vector<SmallVector<int, 3>>;
  using Vec2 = vector<FixedCapacityVector<int, 8>>;
  using VecRef = std::vector<std::vector<int>>;

  int s = 0;
  Vec1 v1;
  Vec2 v2;
  VecRef vRef;
  for (int i = 0; i < 1000; ++i) {
    if (i % 8 == 0) {
      v1.emplace_back();
      v2.emplace_back();
      vRef.emplace_back();
    } else {
      int h = static_cast<int>(HashValue64(++s));
      v1.back().push_back(h);
      v2.back().push_back(h);
      vRef.back().push_back(h);
    }
    EXPECT_EQ(v1.size(), v2.size());
    EXPECT_EQ(v2.size(), vRef.size());
    int sz = v1.size();
    for (int vPos = 0; vPos < sz; ++vPos) {
      EXPECT_EQ(v1[vPos].size(), v2[vPos].size());
      EXPECT_EQ(v2[vPos].size(), vRef[vPos].size());
      EXPECT_TRUE(std::equal(v1[vPos].begin(), v1[vPos].end(), v2[vPos].begin()));
      EXPECT_TRUE(std::equal(v2[vPos].begin(), v2[vPos].end(), vRef[vPos].begin()));
    }
  }
}

TEST(VectorTest, SmallVectorSizeOptimization) {
  constexpr auto kPtrNbBytes = sizeof(char*);
  static_assert(sizeof(SmallVector<char, kPtrNbBytes>) == sizeof(SmallVector<char, 1>),
                "SmallVector size should be optimized");
  static_assert(kPtrNbBytes != 4 || sizeof(SmallVector<int16_t, 2>) == sizeof(SmallVector<int16_t, 1>),
                "SmallVector size should be optimized");
  static_assert(kPtrNbBytes != 8 || sizeof(SmallVector<int16_t, 4>) == sizeof(SmallVector<int16_t, 1>),
                "SmallVector size should be optimized");
  static_assert(
      kPtrNbBytes != 8 || sizeof(SmallVector<std::array<char, 3>, 2>) == sizeof(SmallVector<std::array<char, 3>, 1>),
      "SmallVector size should be optimized");
}

/// Tells whether SmallVector<T, N> has the largest inline capacity of a SmallVector of its size, and at least N: it is
/// as large as a SmallVector of its inline capacity, and one more inline element would make it larger.
template <class T, std::uintmax_t N>
constexpr bool HasLargestInlineCapacity() {
  constexpr std::uintmax_t kInlineCapacity = SmallVector<T, N>::kInlineCapacity;
  return N <= kInlineCapacity && sizeof(SmallVector<T, kInlineCapacity>) == sizeof(SmallVector<T, N>) &&
         sizeof(SmallVector<T, N>) < sizeof(SmallVector<T, kInlineCapacity + 1U>);
}

// A SmallVector stores elements in all the bytes that its inline storage takes anyway: in the pointer to its dynamic
// storage after the first elements, and in the padding after its last inline elements, up to the alignment of this
// pointer. Its inline capacity is at least N, without making it larger. The capacity of a FixedCapacityVector stays N.
TEST(VectorTest, SmallVectorInlineCapacityUsesFreeBytes) {
  // whatever the sizes and alignments of the platform
  static_assert(HasLargestInlineCapacity<char, 1>(), "");
  static_assert(HasLargestInlineCapacity<char, 3>(), "");
  static_assert(HasLargestInlineCapacity<char, 9>(), "");
  static_assert(HasLargestInlineCapacity<uint16_t, 5>(), "");
  static_assert(HasLargestInlineCapacity<int32_t, 1>(), "");
  static_assert(HasLargestInlineCapacity<int32_t, 3>(), "");
  static_assert(HasLargestInlineCapacity<UnalignedToPtr<3>, 4>(), "");
  static_assert(HasLargestInlineCapacity<ComplexTriviallyRelocatableType, 1>(), "");

  constexpr auto kPtrNbBytes = sizeof(char*);
  // in the bytes of the pointer
  static_assert(SmallVector<char, 1>::kInlineCapacity == kPtrNbBytes, "");
  static_assert(SmallVector<char, 3>::kInlineCapacity == kPtrNbBytes, "");
  static_assert(SmallVector<int32_t, 1>::kInlineCapacity == kPtrNbBytes / sizeof(int32_t), "");
  static_assert(SmallVector<ComplexTriviallyRelocatableType, 1>::kInlineCapacity == 1U, "no free byte");
  // in the padding up to the alignment of the pointer, of 8 bytes on 64-bit platforms, 4 on 32-bit ones
  static_assert(kPtrNbBytes != 8 || SmallVector<int32_t, 3>::kInlineCapacity == 4U, "");
  static_assert(kPtrNbBytes != 8 || SmallVector<char, 9>::kInlineCapacity == 16U, "");
  static_assert(kPtrNbBytes != 4 || SmallVector<int32_t, 3>::kInlineCapacity == 3U, "no padding");
  static_assert(kPtrNbBytes != 4 || SmallVector<char, 9>::kInlineCapacity == 12U, "");
  // Bounded by the maximum of the size type minus one (a SmallVector of the maximum could not grow)
  static_assert(kPtrNbBytes != 8 || SmallVector<char, 123, allocator<char>, int8_t>::kInlineCapacity == 126, "");
  static_assert(FixedCapacityVector<char, 3>::kInlineCapacity == 3U, "");
  EXPECT_EQ((FixedCapacityVector<char, 3>().capacity()), 3U);

  // All the inline capacity is used before allocating, and shrink_to_fit comes back to it
  SmallVector<char, 3> chars;
  EXPECT_EQ(chars.capacity(), kPtrNbBytes);
  const char* inlineData = chars.data();
  const char* object = reinterpret_cast<const char*>(&chars);
  EXPECT_TRUE(object <= inlineData && inlineData + kPtrNbBytes <= object + sizeof(chars));
  std::string expected;
  for (char c = 'a'; chars.size() < chars.capacity(); ++c) {
    chars.push_back(c);
    expected.push_back(c);
  }
  EXPECT_EQ(chars.data(), inlineData);
  chars.push_back('z');
  expected.push_back('z');
  EXPECT_NE(chars.data(), inlineData);
  EXPECT_EQ(std::string(chars.begin(), chars.end()), expected);
  chars.pop_back();
  expected.pop_back();
  chars.shrink_to_fit();
  EXPECT_EQ(chars.data(), inlineData);
  EXPECT_EQ(chars.capacity(), kPtrNbBytes);
  EXPECT_EQ(std::string(chars.begin(), chars.end()), expected);
}

TEST(VectorTest, SmallVectorOptimizedSizeBool) {
  using SmallBoolSmallVector = SmallVector<bool, 8>;
  SmallBoolSmallVector bools(5, false);
  bools.push_back(true);
  EXPECT_EQ(bools.size(), 6U);
  bools.insert(bools.begin(), 2, true);
  EXPECT_EQ(bools, SmallBoolSmallVector({true, true, false, false, false, false, false, true}));
  bools.push_back(false);
  EXPECT_EQ(bools, SmallBoolSmallVector({true, true, false, false, false, false, false, true, false}));
}

TEST(VectorTest, SmallVectorOptimizedSizeInt) {
  using SmallInt16SmallVector = SmallVector<int16_t, 5, amc::allocator<int16_t>, uint32_t>;
  SmallInt16SmallVector ints(3, 42);
  ints.push_back(37);
  EXPECT_EQ(ints.size(), 4U);
  EXPECT_EQ(ints, SmallInt16SmallVector({42, 42, 42, 37}));
  ints.insert(ints.begin() + 1, 2, -56);
  EXPECT_EQ(ints, SmallInt16SmallVector({42, -56, -56, 42, 42, 37}));
  ints.push_back(7567);
  EXPECT_EQ(ints, SmallInt16SmallVector({42, -56, -56, 42, 42, 37, 7567}));
}

TEST(VectorTest, SmallVectorMoveConstructFromVector) {
  using SV = SmallVector<ComplexNonTriviallyRelocatableType, 5>;
  using V = vector<ComplexNonTriviallyRelocatableType>;
  V v;
  EXPECT_EQ(SV(std::move(v)).capacity(), 5U);
  EXPECT_EQ(v.capacity(), 0U);
  v = {1, 2, 3, 4};
  EXPECT_EQ(SV(std::move(v)).capacity(), 5U);  // vector capacity not larger than N: its elements are relocated inline
  EXPECT_EQ(v.capacity(), 0U);
  v = {1, 2, 3, 4, 5, 6};
  EXPECT_EQ(SV(std::move(v)).capacity(), 6U);
  EXPECT_EQ(v.capacity(), 0U);
  v = {1, 2, 3, 4, 5, 6, 7, 8};
  EXPECT_EQ(SV(std::move(v)).capacity(), 8U);
  EXPECT_EQ(v.capacity(), 0U);
}

TEST(VectorTest, SmallVectorMoveAssignFromVector) {
  using SV = SmallVector<ComplexNonTriviallyRelocatableType, 5>;
  using V = vector<ComplexNonTriviallyRelocatableType>;
  V v;
  SV sv;
  sv = std::move(v);
  EXPECT_EQ(sv.capacity(), 5U);
  EXPECT_EQ(v.capacity(), 0U);
  v = {1, 2, 3, 4};
  sv = std::move(v);
  EXPECT_EQ(sv.capacity(), 5U);  // vector capacity not larger than N: its elements are relocated inline
  EXPECT_EQ(v.capacity(), 0U);
  v = {1, 2, 3, 4, 5, 6};
  sv = std::move(v);
  EXPECT_EQ(sv.capacity(), 6U);
  EXPECT_EQ(v.capacity(), 0U);
  v = {1, 2, 3, 4, 5, 6, 7, 8};
  sv = std::move(v);
  EXPECT_EQ(sv.capacity(), 8U);
  EXPECT_EQ(v.capacity(), 0U);
}

TEST(VectorTest, SmallVectorMoveAssignFromLargeDoesNotLeak) {
  using SV = SmallVector<int, 2, BasicAllocatorWrapper<int, CountingAllocator>>;
  // Move assign a large SmallVector to large ones of all sizes, including the empty one
  for (int size = 0; size < 4; ++size) {
    const int64_t nbLiveAllocations = CountingAllocator::NbLiveAllocations();
    {
      SV sv;
      sv.reserve(10);
      for (int i = 0; i < size; ++i) {
        sv.push_back(i);
      }
      EXPECT_EQ(sv.capacity(), 10U);
      SV o{5, 6, 7, 8};
      sv = std::move(o);
      EXPECT_EQ(sv, SV({5, 6, 7, 8}));
    }
    EXPECT_EQ(CountingAllocator::NbLiveAllocations(), nbLiveAllocations);
  }
}

// Move assigning a small SmallVector should keep the capacity of both SmallVectors, whatever their sizes and states.
template <class SV>
void CheckSmallVectorMoveAssignFromSmall() {
  static_assert(SV::kInlineCapacity == 4U, "values below are designed for 4 inline elements");
  using Values = std::vector<typename SV::value_type>;
  const std::vector<Values> smallValues{{}, {1}, {1, 2, 3}, {1, 2, 3, 4}};
  std::vector<Values> lhsValuesList = smallValues;
  lhsValuesList.push_back({1, 2, 3, 4, 5});  // large state
  for (const Values& lhsValues : lhsValuesList) {
    for (const Values& rhsValues : smallValues) {
      SV lhs(lhsValues.begin(), lhsValues.end());
      SV rhs(rhsValues.begin(), rhsValues.end());
      const auto lhsCapacity = lhs.capacity();
      lhs = std::move(rhs);
      EXPECT_EQ(lhs, SV(rhsValues.begin(), rhsValues.end()));
      EXPECT_EQ(lhs.capacity(), lhsCapacity);
      EXPECT_TRUE(rhs.empty());
      EXPECT_EQ(rhs.capacity(), 4U);
      // Filling the remaining capacity should not grow
      while (lhs.size() < lhsCapacity) {
        lhs.push_back(0);
      }
      EXPECT_EQ(lhs.capacity(), lhsCapacity);
    }
  }
}

TEST(VectorTest, SmallVectorMoveAssignFromSmall) {
  CheckSmallVectorMoveAssignFromSmall<SmallVector<int, 4>>();
  CheckSmallVectorMoveAssignFromSmall<SmallVector<ComplexTriviallyRelocatableType, 4>>();
  CheckSmallVectorMoveAssignFromSmall<SmallVector<ComplexNonTriviallyRelocatableType, 4>>();
}

// A small SmallVector encodes its state with its size and capacity members (see SmallVectorBase), its size member
// holding the inline capacity plus one, the maximum of the size type for the largest inline capacity. Its size,
// capacity and storage are checked through the transitions between its inline and dynamic storages, notably the ones
// to and from a full inline storage, against a std::vector.
template <class SV>
void CheckSmallVectorStates() {
  using T = typename SV::value_type;
  using SzType = typename SV::size_type;
  const SzType n = SV::kInlineCapacity;
  const auto count = [](int c) { return static_cast<SzType>(c); };
  const auto value = [](int i) { return T(static_cast<uint32_t>(i % 100)); };
  std::vector<T> expected;
  SV v;
  const auto check = [&v, &expected](bool isInline) {
    ASSERT_EQ(static_cast<std::size_t>(v.size()), expected.size());
    EXPECT_TRUE(std::equal(v.begin(), v.end(), expected.begin()));
    EXPECT_EQ(UsesInlineStorage(v), isInline);
    ExpectInlineCapacityInvariant(v);
  };
  check(true);

  // Up to a full inline storage
  for (int i = 0; i < static_cast<int>(n); ++i) {
    if (i % 2 == 0) {
      v.push_back(value(i));
    } else {
      v.emplace_back(value(i));
    }
    expected.push_back(value(i));
    check(true);
  }
  v.pop_back();
  expected.pop_back();
  check(true);
  v.emplace_back(value(1));
  expected.push_back(value(1));
  check(true);

  // One more element moves them to the dynamic storage, which is kept until shrink_to_fit, whatever the modifier
  v.emplace_back(value(2));
  expected.push_back(value(2));
  check(false);
  v.pop_back();
  expected.pop_back();
  check(false);
  v.shrink_to_fit();
  check(true);
  v.push_back(value(12));
  expected.push_back(value(12));
  check(false);
  v.erase(v.begin());
  expected.erase(expected.begin());
  check(false);
  v.shrink_to_fit();
  check(true);
  v.emplace(v.begin(), value(13));
  expected.insert(expected.begin(), value(13));
  check(false);
  v.erase(v.end() - 1);
  expected.erase(expected.end() - 1);
  v.shrink_to_fit();
  check(true);
  v.insert(v.begin() + 1, value(14));
  expected.insert(expected.begin() + 1, value(14));
  check(false);
  v.pop_back();
  expected.pop_back();
  check(false);
  v.shrink_to_fit();
  check(true);

  // Size changes from and to a full inline storage
  v.erase(v.begin());
  expected.erase(expected.begin());
  check(true);
  v.insert(v.begin(), value(3));
  expected.insert(expected.begin(), value(3));
  check(true);
  v.clear();
  expected.clear();
  check(true);
  v.resize(n, value(4));
  expected.resize(n, value(4));
  check(true);
  v.resize(count(n - 1));
  expected.resize(n - 1U);
  check(true);
  v.insert(v.end(), 1, value(5));
  expected.insert(expected.end(), 1, value(5));
  check(true);
  v.insert(v.begin(), 1, value(6));
  expected.insert(expected.begin(), 1, value(6));
  check(false);
  v.erase(v.begin(), v.begin() + 1);
  expected.erase(expected.begin(), expected.begin() + 1);
  check(false);
  v.shrink_to_fit();
  check(true);

  // Assignments
  v.assign(count(n - 1), value(7));
  expected.assign(n - 1U, value(7));
  check(true);
  v.assign(n, value(8));
  expected.assign(n, value(8));
  check(true);
  v.assign(count(n + 1), value(9));
  expected.assign(n + 1U, value(9));
  check(false);

  // A dynamic storage whose elements fit inline without filling it
  v.resize(count(n - 1));
  expected.resize(n - 1U);
  check(false);
  v.shrink_to_fit();
  check(true);

  // Copy, move and swap of a full inline storage
  v.resize(n, value(10));
  expected.resize(n, value(10));
  check(true);
  SV copy(v);
  EXPECT_EQ(copy, v);
  EXPECT_TRUE(UsesInlineStorage(copy));
  ExpectInlineCapacityInvariant(copy);
  SV moved(std::move(copy));
  EXPECT_EQ(moved, v);
  ExpectInlineCapacityInvariant(moved);
  EXPECT_TRUE(copy.empty());
  EXPECT_EQ(copy.capacity(), n);
  SV large(count(n + 1), value(11));
  large.swap(moved);
  EXPECT_EQ(large, v);
  EXPECT_TRUE(UsesInlineStorage(large));
  ExpectInlineCapacityInvariant(large);
  EXPECT_EQ(moved, SV(count(n + 1), value(11)));
  EXPECT_FALSE(UsesInlineStorage(moved));
  moved = std::move(large);
  EXPECT_EQ(moved, v);
  EXPECT_FALSE(UsesInlineStorage(moved));
  ExpectInlineCapacityInvariant(moved);
  EXPECT_TRUE(large.empty());
  ExpectInlineCapacityInvariant(large);
}

TEST(VectorTest, SmallVectorStates) {
  CheckSmallVectorStates<SmallVector<uint32_t, 1>>();
  CheckSmallVectorStates<SmallVector<int, 4>>();
  CheckSmallVectorStates<SmallVector<ComplexNonTriviallyRelocatableType, 3>>();
  // Largest inline capacities of their size types
  CheckSmallVectorStates<SmallVector<char, 254, amc::allocator<char>, uint8_t>>();
  CheckSmallVectorStates<SmallVector<int16_t, 126, std::allocator<int16_t>, int8_t>>();
}

template <typename T>
class VectorTestUnalignedStorage : public ::testing::Test {
 public:
  using List = typename std::list<T>;
};

typedef ::testing::Types<SmallVector<UnalignedToPtr<3>, 5>, SmallVector<UnalignedToPtr<7>, 4>,
                         SmallVector<UnalignedToPtr<5>, 3>, SmallVector<UnalignedToPtr2<3, uint16_t>, 4>,
                         SmallVector<UnalignedToPtr2<7, uint16_t>, 3>, SmallVector<UnalignedToPtr2<5, uint16_t>, 2>,
                         SmallVector<UnalignedToPtr2<3, uint32_t>, 3>, SmallVector<UnalignedToPtr2<7, uint32_t>, 2>,
                         SmallVector<UnalignedToPtr2<5, uint32_t>, 1>>
    UnalignedStorageTypes;
TYPED_TEST_SUITE(VectorTestUnalignedStorage, UnalignedStorageTypes, );

TYPED_TEST(VectorTestUnalignedStorage, SmallVectorUnalignedInlineStorage) {
  using SmallVectorUnalignedType = TypeParam;
  using VecOfVec = vector<SmallVectorUnalignedType>;
  SmallVectorUnalignedType v;
  VecOfVec vecOfVec;
  std::vector<unsigned int> expectedValues;
  for (unsigned int i = 0; i < 10U; ++i) {
    v.push_back(i);
    expectedValues.push_back(i);
    vecOfVec.push_back(v);
    EXPECT_EQ(v.size(), i + 1U);
    EXPECT_GE(v.capacity(), v.size());
    EXPECT_EQ(v, SmallVectorUnalignedType(expectedValues.begin(), expectedValues.end()));
  }
}

#if defined(AMC_CXX20) || (!defined(_MSC_VER) && defined(AMC_CXX17))
// Some earlier compilers may not be able to compile this
// Indeed, it is only specified from C++17 that std::vector may compile with incomplete types
// More information here: https://en.cppreference.com/w/cpp/container/vector
// For some reason, MSVC 2017 is not able to compile this, even with CXX17 enabled. Activate only in CXX20 for MSVC

/// Empty base class whose move constructor is potentially throwing unless 'NothrowMove', like the implicit one of its
/// derived classes then.
template <bool NothrowMove>
struct MoveConstructorBase {
  MoveConstructorBase() = default;
  MoveConstructorBase(const MoveConstructorBase&) = default;
  MoveConstructorBase(MoveConstructorBase&&) noexcept(NothrowMove) {}
  MoveConstructorBase& operator=(const MoveConstructorBase&) = default;
  MoveConstructorBase& operator=(MoveConstructorBase&&) = default;
};

/// Node of a tree, holding a vector of its children: the element type of the vector is incomplete where the vector is
/// declared, like in 'struct Node { std::vector<Node> children; };'. The exception specifications of the implicit move
/// operations of the node depend on the ones of the vector, which thus must not depend on the node.
/// 'Alloc' is the allocator of the children, 'TriviallyRelocatable' whether the node declares itself trivially
/// relocatable (then relocated with memcpy, and grown by 'reallocate' with amc::allocator), 'NothrowMove' whether its
/// move constructor is noexcept.
template <template <class> class Alloc, bool TriviallyRelocatable, bool NothrowMove>
struct TreeNode : MoveConstructorBase<NothrowMove> {
  using trivially_relocatable = std::integral_constant<bool, TriviallyRelocatable>;
  using Children = vector<TreeNode, Alloc<TreeNode>>;

  static constexpr bool kNothrowMove = NothrowMove;

  TreeNode() = default;
  explicit TreeNode(int v) : value(v) {}
  TreeNode(int v, std::initializer_list<TreeNode> c) : value(v), children(c) {}

  bool operator==(const TreeNode& o) const { return value == o.value && children == o.children; }
  bool operator!=(const TreeNode& o) const { return !(*this == o); }
  bool operator<(const TreeNode& o) const { return value != o.value ? value < o.value : children < o.children; }

  int value = 0;
  Children children;
};

template <typename T>
class VectorIncompleteTypeTest : public ::testing::Test {};

using RecursiveTypes = ::testing::Types<TreeNode<allocator, false, true>, TreeNode<allocator, true, true>,
                                        TreeNode<allocator, false, false>, TreeNode<std::allocator, false, true>>;
TYPED_TEST_SUITE(VectorIncompleteTypeTest, RecursiveTypes, );

TYPED_TEST(VectorIncompleteTypeTest, RecursiveType) {
  using Node = TypeParam;
  using Children = typename Node::Children;
  // Like std::vector, a vector without inline elements is moved and swapped without throwing whatever its elements
  static_assert(std::is_nothrow_move_constructible<Children>::value, "");
  static_assert(std::is_nothrow_move_assignable<Children>::value, "");
  static_assert(noexcept(std::declval<Children&>().swap(std::declval<Children&>())), "");
  static_assert(is_trivially_relocatable<Children>::value, "");
  // hence only the base class of the node makes its implicit move constructor potentially throwing
  static_assert(std::is_nothrow_move_constructible<Node>::value == Node::kNothrowMove, "");
  static_assert(std::is_nothrow_move_assignable<Node>::value, "");
  static_assert(is_trivially_relocatable<Node>::value == Node::trivially_relocatable::value, "");

  const Node expected(1, {Node(0), Node(2, {Node(3), Node(4)}), Node(5), Node(6), Node(7, {Node(8)}), Node(9)});
  Node root(1, {Node(2, {Node(3), Node(4)}), Node(5)});
  Children& c = root.children;
  const Node leaf(6);
  c.push_back(leaf);
  c.push_back(Node(7, {Node(8)}));
  c.emplace_back(9);
  c.insert(c.begin(), Node(0));
  c.insert(c.begin() + 1, 2U, leaf);
  c.emplace(c.begin() + 2, 10);
  EXPECT_EQ(c, Children({Node(0), Node(6), Node(10), Node(6), Node(2, {Node(3), Node(4)}), Node(5), Node(6),
                         Node(7, {Node(8)}), Node(9)}));
  c.erase(c.begin() + 1);
  c.erase(c.begin() + 1, c.begin() + 3);
  EXPECT_EQ(root, expected);

  // the elements and their children are relocated when the vector grows, even from one of its own elements
  for (int i = 0; i < 20; ++i) {
    c.push_back(c[1]);
  }
  EXPECT_EQ(std::count(c.begin(), c.end(), expected.children[1]), 21);
  c.erase(c.begin() + 6, c.end());
  c.reserve(100);
  EXPECT_GE(c.capacity(), 100U);
  c.shrink_to_fit();
  EXPECT_EQ(c.capacity(), c.size());
  c.resize(8);
  EXPECT_EQ(c.back(), Node());
  c[6].children.resize(2, leaf);
  c.resize(6);
  EXPECT_EQ(root, expected);

  Node copy(root);
  EXPECT_EQ(copy, expected);
  Node moved(std::move(copy));
  EXPECT_EQ(moved, expected);
  EXPECT_TRUE(copy.children.empty());
  Node assigned(42);
  assigned = moved;
  EXPECT_EQ(assigned, expected);
  assigned.children[1].children.push_back(leaf);
  EXPECT_NE(assigned, expected);
  EXPECT_LT(expected, assigned);
  EXPECT_LT(expected.children, assigned.children);
  assigned = std::move(moved);
  EXPECT_EQ(assigned, expected);

  Node other(3, {Node(4)});
  swap(assigned.children, other.children);
  EXPECT_EQ(other.children, expected.children);
  EXPECT_EQ(assigned.children, Children{Node(4)});
  assigned.children.swap(other.children);
  EXPECT_EQ(assigned, expected);
  std::swap(assigned, other);
  EXPECT_EQ(other, expected);
  EXPECT_EQ(assigned, Node(3, {Node(4)}));

  const auto alloc = other.children.get_allocator();
  Children stolen(std::move(other.children), alloc);
  EXPECT_EQ(stolen, expected.children);
  stolen.pop_back();
  stolen.clear();
  EXPECT_TRUE(stolen.empty());
}

// Collapsing a tree by moving the children of a node into its parent: the elements replaced by the assignment own the
// vector which is moved from. libstdc++ supports it, as its std::vector destroys the old elements last.
TYPED_TEST(VectorIncompleteTypeTest, MoveAssignFromVectorOwnedByElement) {
  using Node = TypeParam;

  // the source is owned by the first element, the first one to be destroyed, or by the last one
  const Node source(2, {Node(3, {Node(4)}), Node(5)});
  for (uint32_t pos : {0U, 2U}) {
    Node root(1, {Node(6), Node(7), Node(8)});
    root.children[pos] = source;
    const Node* data = root.children[pos].children.data();
    root.children = std::move(root.children[pos].children);
    EXPECT_EQ(root, Node(1, {Node(3, {Node(4)}), Node(5)}));
    EXPECT_EQ(root.children.data(), data);  // constant time: the storage is stolen
  }

  // by a deeper descendant, whose ancestors are destroyed as well
  Node deep(1, {Node(2, {Node(3, {Node(4), Node(5)})}), Node(6)});
  deep.children = std::move(deep.children[0].children[0].children);
  EXPECT_EQ(deep, Node(1, {Node(4), Node(5)}));

  // an empty source has no storage to steal, but needs to be read as well
  Node emptySource(1, {Node(2), Node(3)});
  emptySource.children = std::move(emptySource.children[0].children);
  EXPECT_EQ(emptySource, Node(1));

  // the implicit move assignment of the node ends up in the same assignment of its children
  Node wholeNode(1, {Node(2, {Node(3), Node(4)}), Node(5)});
  wholeNode = std::move(wholeNode.children[0]);
  EXPECT_EQ(wholeNode, Node(2, {Node(3), Node(4)}));
}

/// Node of a tree owning its children through pointers, as a node cannot hold a SmallVector of nodes: the inline
/// storage needs complete elements. 'TriviallyRelocatable' tells whether the pointers declare themselves trivially
/// relocatable, 'Alloc' is the allocator of the children.
template <bool TriviallyRelocatable, template <class> class Alloc = allocator>
struct PointerTreeNode {
  struct Child : std::unique_ptr<PointerTreeNode> {
    using trivially_relocatable = std::integral_constant<bool, TriviallyRelocatable>;

    explicit Child(uint32_t v) : std::unique_ptr<PointerTreeNode>(new PointerTreeNode(v)) {}
  };
  using Children = SmallVector<Child, 2, Alloc<Child>>;

  static constexpr bool kTriviallyRelocatable = TriviallyRelocatable;

  explicit PointerTreeNode(uint32_t v = 0) : value(v) {}

  uint32_t value;
  Children children;
};

template <typename T>
class SmallVectorPointerTreeTest : public ::testing::Test {};

using PointerTreeTypes = ::testing::Types<PointerTreeNode<false>, PointerTreeNode<true>>;
TYPED_TEST_SUITE(SmallVectorPointerTreeTest, PointerTreeTypes, );

// Same as MoveAssignFromVectorOwnedByElement, for a SmallVector taking the dynamic storage of the vector it is moved
// from, the replaced elements being stored inline or not.
TYPED_TEST(SmallVectorPointerTreeTest, MoveAssignFromDynamicVectorOwnedByElement) {
  using Node = TypeParam;

  const uint32_t kNbSourceChildren = 3;  // more than the inline capacity: stored in a dynamic storage
  for (uint32_t nbChildren : {1U, 2U, 3U, 6U}) {
    for (uint32_t pos : {0U, nbChildren - 1U}) {
      Node root;
      for (uint32_t child = 0; child < nbChildren; ++child) {
        root.children.emplace_back(child);
      }
      auto& source = root.children[pos]->children;
      for (uint32_t child = 0; child < kNbSourceChildren; ++child) {
        source.emplace_back(100U + child);
      }
      const auto* data = source.data();

      root.children = std::move(source);

      EXPECT_EQ(root.children.data(), data);  // constant time: the storage is stolen
      ASSERT_EQ(root.children.size(), kNbSourceChildren);
      for (uint32_t child = 0; child < kNbSourceChildren; ++child) {
        EXPECT_EQ(root.children[child]->value, 100U + child);
      }
    }
  }
}

// Same as MoveAssignFromDynamicVectorOwnedByElement, with unequal allocators which propagate: our storage is released
// with our previous allocator before the source is stolen, the source being moved to a temporary first. The source may
// then be stored inline as well.
TYPED_TEST(SmallVectorPointerTreeTest, MoveAssignFromVectorOwnedByElementPropagatingAllocator) {
  using Node = PointerTreeNode<TypeParam::kTriviallyRelocatable, PropagatingArenaAllocator>;
  using Children = typename Node::Children;
  using Alloc = typename Children::allocator_type;

  const Alloc alloc1{ArenaAllocator(1)};
  const Alloc alloc2{ArenaAllocator(2)};
  const int64_t nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  const int64_t nbArenaMismatches = ArenaAllocator::NbArenaMismatches();
  // the vector assigned to and its source are small (up to 2 elements) or large
  for (uint32_t nbChildren : {1U, 3U}) {
    for (uint32_t nbSourceChildren : {1U, 3U}) {
      Children children(alloc1);
      for (uint32_t child = 0; child < nbChildren; ++child) {
        children.emplace_back(child);
      }
      Children& source = children[0]->children;
      source = Children(alloc2);
      for (uint32_t child = 0; child < nbSourceChildren; ++child) {
        source.emplace_back(100U + child);
      }
      const auto* data = source.data();

      children = std::move(source);

      ASSERT_EQ(children.size(), nbSourceChildren);
      for (uint32_t child = 0; child < nbSourceChildren; ++child) {
        EXPECT_EQ(children[child]->value, 100U + child);
      }
      EXPECT_EQ(children.get_allocator(), alloc2);
      if (nbSourceChildren > 2U) {
        EXPECT_EQ(children.data(), data);  // constant time: the storage is stolen
      }
    }
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbArenaMismatches);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
}

// Same as MoveAssignFromVectorOwnedByElement, with unequal allocators which propagate: our storage has to be released
// with our previous allocator, and the source is still needed to get its allocator and its storage.
TEST(VectorTest, MoveAssignFromVectorOwnedByElementPropagatingAllocator) {
  using Node = TreeNode<PropagatingArenaAllocator, false, true>;
  using Children = Node::Children;
  using Alloc = Children::allocator_type;

  const Alloc alloc1{ArenaAllocator(1)};
  const Alloc alloc2{ArenaAllocator(2)};
  const int64_t nbLiveAllocations = ArenaAllocator::NbLiveAllocations();
  const int64_t nbArenaMismatches = ArenaAllocator::NbArenaMismatches();
  {
    Children children({Node(1), Node(2)}, alloc1);
    children[0].children = Children({Node(3), Node(4)}, alloc2);
    const Node* data = children[0].children.data();

    children = std::move(children[0].children);

    EXPECT_EQ(children, Children({Node(3), Node(4)}));
    EXPECT_EQ(children.data(), data);  // constant time: the storage is stolen
    EXPECT_EQ(children.get_allocator(), alloc2);
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), nbArenaMismatches);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLiveAllocations);
}

TEST(VectorTest, IncompleteType) {
  struct Foo {
    amc::vector<Foo> v;
  };

  Foo f;
  EXPECT_TRUE(f.v.empty());
}

#endif

// AddressSanitizer annotations (see vec::PoisonSlots). Without them, the checks of the annotations hold, and the tests
// still compare the operations with a model.

namespace annotations_test {

/// Value of an element of the tests, all of them converting to an integer.
template <class T>
long long ValueOf(const T& elem) {
  return static_cast<long long>(elem);
}

/// Whether 'v' holds the values of 'model', with the annotations of its state.
template <class V>
bool MatchesModel(const V& v, const std::vector<int>& model) {
  if (static_cast<std::size_t>(v.size()) != model.size()) {
    std::fprintf(stderr, "size %zu instead of %zu\n", static_cast<std::size_t>(v.size()), model.size());
    return false;
  }
  for (std::size_t i = 0; i < model.size(); ++i) {
    if (ValueOf(v[static_cast<typename V::size_type>(i)]) != model[i]) {
      std::fprintf(stderr, "element %zu differs\n", i);
      return false;
    }
  }
  return VectorAnnotationsMatch(v);
}

/// The values 'vals' as a stream, read through input iterators (single pass, of unknown size): the vectors construct
/// their elements one by one.
inline std::istringstream ValuesStream(const std::vector<int>& vals) {
  std::ostringstream os;
  for (int x : vals) {
    os << x << ' ';
  }
  return std::istringstream(os.str());
}

/// Appends the elements of [first, last) to 'v' (with 'append', a non-standard extension, if available).
template <class V, class It>
void Append(V& v, It first, It last) {
#ifdef AMC_NONSTD_FEATURES
  v.append(first, last);
#else
  v.insert(v.end(), first, last);
#endif
}

}  // namespace annotations_test

template <typename V>
class VectorAnnotationsTest : public ::testing::Test {};

// The flavors of vectors, with elements trivially copyable or not, trivially relocatable or not, smaller than the
// pointer of a SmallVector (sharing its bytes), unaligned to the granules of AddressSanitizer, over-aligned, and
// allocators with and without 'reallocate'.
using AnnotatedVectorTypes = ::testing::Types<
    FixedCapacityVector<int, 9>, FixedCapacityVector<char, 13>,
    FixedCapacityVector<ComplexNonTriviallyRelocatableType, 7>, FixedCapacityVector<ComplexTriviallyRelocatableType, 8>,
    SmallVector<int, 4>, SmallVector<char, 5>, SmallVector<UnalignedToPtr<3>, 4>,
    SmallVector<ComplexTriviallyRelocatableType, 3>,
    SmallVector<ComplexNonTriviallyRelocatableType, 3, std::allocator<ComplexNonTriviallyRelocatableType>>,
    SmallVector<int, 4, std::allocator<int>>, SmallVector<OverAlignedType, 2>, vector<int>,
    vector<int, std::allocator<int>>, vector<ComplexTriviallyRelocatableType>,
    vector<ComplexNonTriviallyRelocatableType>>;
TYPED_TEST_SUITE(VectorAnnotationsTest, AnnotatedVectorTypes, );

/// Random operations, compared with a model, checking the annotations of the vectors after each of them.
TYPED_TEST(VectorAnnotationsTest, RandomOperations) {
  using V = TypeParam;
  using T = typename V::value_type;
  using annotations_test::MatchesModel;
  constexpr bool kFixed = std::is_same<typename V::allocator_type, vec::EmptyAlloc>::value;
  const std::size_t maxSize = kFixed ? static_cast<std::size_t>(V().capacity()) : 40U;

  std::mt19937 rng(7);
  const auto rnd = [&rng](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n)(rng); };
  const auto values = [&rnd](std::size_t n, int x) {
    std::vector<int> r;
    for (std::size_t i = 0; i < n; ++i) {
      r.push_back(x + static_cast<int>(rnd(9)));
    }
    return r;
  };
  const auto elems = [](const std::vector<int>& vals) {
    std::vector<T> r;
    for (int x : vals) {
      r.emplace_back(x);
    }
    return r;
  };

  V v;
  std::vector<int> model;
  for (int op = 0; op < 3000; ++op) {
    const int x = static_cast<int>(rnd(99));
    const std::size_t size = model.size();
    const std::size_t room = maxSize - size;
    const std::size_t pos = rnd(size);
    const auto it = v.begin() + static_cast<std::ptrdiff_t>(pos);
    const auto modelIt = model.begin() + static_cast<std::ptrdiff_t>(pos);
    switch (rnd(22)) {
      case 0:
        if (room != 0) {
          v.push_back(T(x));
          model.push_back(x);
        }
        break;
      case 1:
        if (room != 0) {
          v.emplace_back(x);
          model.push_back(x);
        }
        break;
      case 2:
        if (room != 0) {
          v.insert(it, T(x));
          model.insert(modelIt, x);
        }
        break;
      case 3: {
        const std::size_t count = rnd(std::min<std::size_t>(room, 5U));
        v.insert(it, static_cast<typename V::size_type>(count), T(x));
        model.insert(modelIt, count, x);
        break;
      }
      case 4: {
        const std::vector<int> vals = values(rnd(std::min<std::size_t>(room, 6U)), x);
        if (x % 2 == 0) {
          const std::vector<T> src = elems(vals);
          v.insert(it, src.begin(), src.end());
        } else {
          std::istringstream in = annotations_test::ValuesStream(vals);
          v.insert(it, std::istream_iterator<int>(in), std::istream_iterator<int>());
        }
        model.insert(modelIt, vals.begin(), vals.end());
        break;
      }
      case 5:
        if (room != 0 && size != 0) {
          // an element of the vector, possibly shifted by the insertion
          const std::size_t i = rnd(size - 1U);
          v.insert(it, v[static_cast<typename V::size_type>(i)]);
          model.insert(modelIt, model[i]);
        }
        break;
      case 6:
        if (room != 0) {
          v.emplace(it, x);
          model.insert(modelIt, x);
        }
        break;
      case 7:
        if (size != 0) {
          const std::size_t i = rnd(size - 1U);
          v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
          model.erase(model.begin() + static_cast<std::ptrdiff_t>(i));
        }
        break;
      case 8: {
        const std::size_t last = pos + rnd(size - pos);
        v.erase(it, v.begin() + static_cast<std::ptrdiff_t>(last));
        model.erase(modelIt, model.begin() + static_cast<std::ptrdiff_t>(last));
        break;
      }
      case 9:
        if (size != 0) {
          v.pop_back();
          model.pop_back();
        }
        break;
      case 10:
        if (rnd(4) == 0) {
          v.clear();
          model.clear();
        }
        break;
      case 11: {
        const std::size_t n = rnd(maxSize);
        if constexpr (std::is_default_constructible<T>::value) {
          v.resize(static_cast<typename V::size_type>(n));
          model.resize(n, static_cast<int>(annotations_test::ValueOf(T())));
        } else {
          v.resize(static_cast<typename V::size_type>(n), T(x));
          model.resize(n, x);
        }
        break;
      }
      case 12: {
        const std::size_t n = rnd(maxSize);
        v.resize(static_cast<typename V::size_type>(n), T(x));
        model.resize(n, x);
        break;
      }
      case 13: {
        const std::size_t n = rnd(maxSize);
        v.assign(static_cast<typename V::size_type>(n), T(x));
        model.assign(n, x);
        break;
      }
      case 14: {
        const std::vector<int> vals = values(rnd(maxSize), x);
        if (x % 2 == 0) {
          const std::vector<T> src = elems(vals);
          v.assign(src.begin(), src.end());
        } else {
          std::istringstream in = annotations_test::ValuesStream(vals);
          v.assign(std::istream_iterator<int>(in), std::istream_iterator<int>());
        }
        model = vals;
        break;
      }
      case 15:
        v.reserve(static_cast<typename V::size_type>(rnd(maxSize)));
        break;
      case 16:
        v.shrink_to_fit();
        break;
      case 17: {
        V copy(v);
        ASSERT_TRUE(MatchesModel(copy, model));
        V moved(std::move(copy));
        ASSERT_TRUE(MatchesModel(moved, model));
        ASSERT_TRUE(annotations_test::VectorAnnotationsMatch(copy));  // NOLINT(bugprone-use-after-move)
        V assigned;
        assigned = moved;
        ASSERT_TRUE(MatchesModel(assigned, model));
        v = std::move(assigned);
        ASSERT_TRUE(annotations_test::VectorAnnotationsMatch(assigned));  // NOLINT(bugprone-use-after-move)
        break;
      }
      case 18: {
        const std::vector<int> vals = values(rnd(maxSize), x);
        const std::vector<T> src = elems(vals);
        V other(src.begin(), src.end());
        std::vector<int> otherModel = vals;
        v.swap(other);
        model.swap(otherModel);
        ASSERT_TRUE(MatchesModel(other, otherModel));
        break;
      }
      case 19: {
        // move assignment from a smaller or larger vector, inline or not
        const std::vector<int> vals = values(rnd(maxSize), x);
        const std::vector<T> src = elems(vals);
        V other(src.begin(), src.end());
        v = std::move(other);
        model = vals;
        ASSERT_TRUE(annotations_test::VectorAnnotationsMatch(other));  // NOLINT(bugprone-use-after-move)
        break;
      }
      case 20: {
        const std::size_t count = rnd(std::min<std::size_t>(room, 5U));
#ifdef AMC_NONSTD_FEATURES
        v.append(static_cast<typename V::size_type>(count), T(x));
#else
        v.insert(v.end(), static_cast<typename V::size_type>(count), T(x));
#endif
        model.insert(model.end(), count, x);
        break;
      }
      default: {
        const std::vector<int> vals = values(rnd(std::min<std::size_t>(room, 6U)), x);
        if (x % 2 == 0) {
          const std::vector<T> src = elems(vals);
          annotations_test::Append(v, src.begin(), src.end());
        } else {
          std::istringstream in = annotations_test::ValuesStream(vals);
          annotations_test::Append(v, std::istream_iterator<int>(in), std::istream_iterator<int>());
        }
        model.insert(model.end(), vals.begin(), vals.end());
        break;
      }
    }
    ASSERT_TRUE(MatchesModel(v, model)) << "after operation " << op;
  }
}

/// Operations whose copies or moves of elements throw: the annotations stay the ones of the state of the vector. The
/// vector is on the heap: at each throw, AddressSanitizer unpoisons the whole stack of the thread, except the frames on
/// its fake stack (detect_stack_use_after_return, off by default before GCC 13 and LLVM 15).
template <class V>
void CheckAnnotationsAfterExceptions() {
  std::mt19937 rng(11);
  const auto rnd = [&rng](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n)(rng); };
  constexpr bool kFixed = std::is_same<typename V::allocator_type, vec::EmptyAlloc>::value;
  const std::size_t maxSize = kFixed ? static_cast<std::size_t>(V().capacity()) : 30U;
  const std::unique_ptr<V> holder = std::make_unique<V>();
  V& v = *holder;
  int nbExceptions = 0;
  for (int op = 0; op < 2000; ++op) {
    const std::size_t size = static_cast<std::size_t>(v.size());
    const std::size_t room = maxSize - size;
    const auto it = v.begin() + static_cast<std::ptrdiff_t>(rnd(size));
    const ThrowingMoveType elem(static_cast<int32_t>(rnd(99)));
    ThrowingMoveType::NbCopiesBeforeThrow() = static_cast<int>(rnd(4));
    ThrowingMoveType::NbMovesBeforeThrow() = static_cast<int>(rnd(12));
    try {
      switch (rnd(8)) {
        case 0:
          if (room != 0) {
            v.push_back(elem);
          }
          break;
        case 1:
          if (room != 0) {
            v.insert(it, elem);
          }
          break;
        case 2:
          v.insert(it, static_cast<typename V::size_type>(rnd(std::min<std::size_t>(room, 4U))), elem);
          break;
        case 3:
          v.resize(static_cast<typename V::size_type>(rnd(maxSize)), elem);
          break;
        case 4:
          v.assign(static_cast<typename V::size_type>(rnd(maxSize)), elem);
          break;
        case 5: {
          const V copy(v);
          V other;
          other = copy;
          v.swap(other);
          break;
        }
        case 6:
          // a large SmallVector small enough moves its elements back to its inline storage
          v.shrink_to_fit();
          break;
        default:
          if (size != 0) {
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(rnd(size - 1U)));
          }
          break;
      }
    } catch (const CopyException&) {
      ++nbExceptions;
    } catch (const MoveForbiddenException&) {
      ++nbExceptions;
    }
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    ThrowingMoveType::NbMovesBeforeThrow() = -1;
    ASSERT_TRUE(annotations_test::VectorAnnotationsMatch(v)) << "after operation " << op;
    for (const ThrowingMoveType& e : v) {
      annotations_test::ReadBytes(e);
    }
  }
  EXPECT_GT(nbExceptions, 100);
}

TEST(VectorAnnotationsTest, Exceptions) {
  CheckAnnotationsAfterExceptions<FixedCapacityVector<ThrowingMoveType, 9>>();
  CheckAnnotationsAfterExceptions<SmallVector<ThrowingMoveType, 4>>();
  CheckAnnotationsAfterExceptions<vector<ThrowingMoveType>>();
  CheckAnnotationsAfterExceptions<vector<ThrowingMoveType, std::allocator<ThrowingMoveType>>>();
}

/// Random operations on a vector of vectors 'V', whose elements are relocated with their poisoned bytes (see
/// RelocateBytes), compared with a model, checking the annotations of the vectors and of their elements.
template <class V>
void CheckNestedAnnotations() {
  using Inner = typename V::value_type;
  constexpr bool kFixed = std::is_same<typename V::allocator_type, vec::EmptyAlloc>::value;
  constexpr bool kInnerFixed = std::is_same<typename Inner::allocator_type, vec::EmptyAlloc>::value;
  const std::size_t maxSize = kFixed ? static_cast<std::size_t>(V().capacity()) : 30U;
  const std::size_t maxInnerSize = kInnerFixed ? static_cast<std::size_t>(Inner().capacity()) : 6U;

  std::mt19937 rng(3);
  const auto rnd = [&rng](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n)(rng); };
  const auto make = [&](std::vector<int>& model) {
    Inner inner;
    for (std::size_t i = rnd(maxInnerSize); i > 0; --i) {
      const int x = static_cast<int>(rnd(99));
      inner.emplace_back(x);
      model.push_back(x);
    }
    return inner;
  };
  const auto matches = [](const V& v, const std::vector<std::vector<int>>& model) {
    if (static_cast<std::size_t>(v.size()) != model.size() || !annotations_test::VectorAnnotationsMatch(v)) {
      return false;
    }
    for (std::size_t i = 0; i < model.size(); ++i) {
      if (!annotations_test::MatchesModel(v[static_cast<typename V::size_type>(i)], model[i])) {
        return false;
      }
    }
    return true;
  };

  V v;
  std::vector<std::vector<int>> model;
  for (int op = 0; op < 2000; ++op) {
    const std::size_t size = model.size();
    const std::size_t pos = rnd(size);
    switch (rnd(9)) {
      case 0:
      case 1:
        if (size < maxSize) {
          std::vector<int> m;
          v.push_back(make(m));
          model.push_back(m);
        }
        break;
      case 2:
        if (size < maxSize) {
          // shifts the next elements with their poisoned bytes
          std::vector<int> m;
          v.insert(v.begin() + static_cast<std::ptrdiff_t>(pos), make(m));
          model.insert(model.begin() + static_cast<std::ptrdiff_t>(pos), m);
        }
        break;
      case 3:
        if (size != 0) {
          const std::size_t i = rnd(size - 1U);
          v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
          model.erase(model.begin() + static_cast<std::ptrdiff_t>(i));
        }
        break;
      case 4:
        if (size != 0) {
          // an element grows or shrinks
          Inner& inner = v[static_cast<typename V::size_type>(rnd(size - 1U))];
          std::vector<int>& m = model[static_cast<std::size_t>(&inner - v.data())];
          if (m.size() < maxInnerSize && rnd(1) == 0) {
            inner.push_back(static_cast<typename Inner::value_type>(m.size()));
            m.push_back(static_cast<int>(m.size()));
          } else if (!m.empty()) {
            inner.pop_back();
            m.pop_back();
          }
        }
        break;
      case 5:
        v.reserve(static_cast<typename V::size_type>(rnd(maxSize)));
        break;
      case 6:
        v.shrink_to_fit();
        break;
      case 7: {
        V copy(v);
        V moved(std::move(copy));
        v.swap(moved);
        break;
      }
      default:
        if (rnd(5) == 0) {
          v.clear();
          model.clear();
        }
        break;
    }
    ASSERT_TRUE(matches(v, model)) << "after operation " << op;
  }
}

TEST(VectorAnnotationsTest, NestedVectors) {
  CheckNestedAnnotations<vector<SmallVector<int, 2>>>();
  CheckNestedAnnotations<vector<SmallVector<int, 2>, std::allocator<SmallVector<int, 2>>>>();
  CheckNestedAnnotations<vector<FixedCapacityVector<int, 3>>>();
  CheckNestedAnnotations<SmallVector<FixedCapacityVector<int, 2>, 3>>();
  CheckNestedAnnotations<SmallVector<SmallVector<char, 3>, 2>>();
  CheckNestedAnnotations<FixedCapacityVector<SmallVector<int, 2>, 6>>();
}

TEST(VectorAnnotationsTest, StandardContainersOfVectors) {
  // they move their elements one by one
  std::vector<FixedCapacityVector<int, 3>> fixedVectors;
  std::vector<SmallVector<int, 2>> smallVectors;
  for (int i = 0; i < 100; ++i) {
    fixedVectors.emplace(fixedVectors.begin(), static_cast<FixedCapacityVector<int, 3>::size_type>(i % 3), i);
    smallVectors.emplace(smallVectors.begin(), static_cast<SmallVector<int, 2>::size_type>(i % 5), i);
  }
  for (std::size_t i = 0; i < fixedVectors.size(); ++i) {
    EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(fixedVectors[i]));
    EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(smallVectors[i]));
  }
}

#ifdef AMC_NONSTD_FEATURES
TEST(VectorAnnotationsTest, Swap2) {
  SmallVector<int, 4> smallVec{1, 2};
  vector<int> vec{3, 4, 5, 6, 7};
  FixedCapacityVector<int, 10> fixedVec{8};
  SmallVector<int, 8> otherSmallVec{9, 10, 11};
  for (int i = 0; i < 20; ++i) {
    smallVec.swap2(vec);
    vec.swap2(fixedVec);
    fixedVec.swap2(otherSmallVec);
    otherSmallVec.swap2(smallVec);
    if (i % 4 == 0 && vec.size() < 7 && smallVec.size() < 7) {
      // at most 10 elements in each vector
      vec.push_back(i);
      smallVec.insert(smallVec.begin(), 2, i);
    }
    EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(smallVec));
    EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(vec));
    EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(fixedVec));
    EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(otherSmallVec));
  }
}
#endif

/// The destruction unpoisons the inline storage, as the memory of the vector may then hold other objects.
template <class V>
void CheckMemoryReusableAfterDestruction(std::size_t n) {
  alignas(V) unsigned char buffer[sizeof(V)];
  V* const v = ::new (static_cast<void*>(buffer)) V(static_cast<typename V::size_type>(n), 1);
  v->pop_back();
  v->~V();
  EXPECT_TRUE(annotations_test::NoBytePoisoned(buffer, sizeof(buffer), "destroyed vector"));
}

TEST(VectorAnnotationsTest, MemoryReusableAfterDestruction) {
  CheckMemoryReusableAfterDestruction<FixedCapacityVector<int, 8>>(3);
  CheckMemoryReusableAfterDestruction<FixedCapacityVector<int, 1>>(1);
  CheckMemoryReusableAfterDestruction<FixedCapacityVector<ComplexNonTriviallyRelocatableType, 8>>(3);
  CheckMemoryReusableAfterDestruction<SmallVector<int, 8>>(3);    // small
  CheckMemoryReusableAfterDestruction<SmallVector<int, 8>>(1);    // small, no element in the bytes of the pointer
  CheckMemoryReusableAfterDestruction<SmallVector<int, 8>>(30);   // large
  CheckMemoryReusableAfterDestruction<SmallVector<char, 3>>(30);  // inline elements in the bytes of the pointer only
  CheckMemoryReusableAfterDestruction<SmallVector<long double, 3>>(30);  // large, the first element after the pointer
  CheckMemoryReusableAfterDestruction<vector<int>>(3);

  // like a std::variant changing of alternative, whose destructor would otherwise leave poisoned bytes
  std::variant<FixedCapacityVector<int, 8>, std::array<int, 8>> variant;
  std::get<0>(variant).push_back(1);
  variant = std::array<int, 8>{1, 2, 3, 4, 5, 6, 7, 8};
  EXPECT_EQ(std::get<1>(variant)[7], 8);
}

/// Element holding a vector, declared trivially relocatable: the amc vectors relocate it with the poisoned bytes of the
/// inline storage of its member (see memory_details::RelocateBytes), without re-annotating it (only the amc containers
/// are, see memory_details::AsanReannotate). Aligned on the granules of AddressSanitizer (8 bytes), it keeps its
/// position in them when relocated, and its member its poisoning (on 32-bit targets, 'std::uint64_t' members are only
/// aligned on 4 bytes).
struct alignas(8) InlineVectorHolder {
  explicit InlineVectorHolder(int x)
      : values(static_cast<FixedCapacityVector<std::uint64_t, 3>::size_type>(x % 4), static_cast<std::uint64_t>(x)),
        key(x) {}

  using trivially_relocatable = std::true_type;

  FixedCapacityVector<std::uint64_t, 3> values;
  std::int64_t key;
};

namespace annotations_test {

template <>
struct HoldsAnnotations<InlineVectorHolder> : std::true_type {};

/// Whether the annotations of the vector 'v', and of the vectors it holds at any depth, are the ones of their states.
template <class V>
bool DeepAnnotationsMatch(const V& v);

inline bool DeepAnnotationsMatch(const InlineVectorHolder& holder) { return DeepAnnotationsMatch(holder.values); }

template <class V>
bool DeepAnnotationsMatch(const V& v) {
  if (!VectorAnnotationsMatch(v)) {
    return false;
  }
  if constexpr (HoldsAnnotations<typename V::value_type>::value) {
    for (const auto& elem : v) {
      if (!DeepAnnotationsMatch(elem)) {
        return false;
      }
    }
  }
  return true;
}

}  // namespace annotations_test

/// Random insertions and erasures in a vector of type V, which shift its elements: it relocates them with the poisoned
/// bytes of the vectors they hold. 'make(x)' makes an element. The annotations of all the vectors are checked.
template <class V, class Make>
void CheckRelocatedNestedVectors(Make make) {
  std::mt19937 rng(5);
  const auto rnd = [&rng](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n)(rng); };
  V v;
  for (int op = 0; op < 500; ++op) {
    const std::size_t size = static_cast<std::size_t>(v.size());
    if (rnd(2) != 0) {
      if (size < 20U) {
        v.insert(v.begin() + static_cast<std::ptrdiff_t>(rnd(size)), make(static_cast<int>(rnd(99))));
      }
    } else if (size != 0) {
      v.erase(v.begin() + static_cast<std::ptrdiff_t>(rnd(size - 1U)));
    }
    ASSERT_TRUE(annotations_test::DeepAnnotationsMatch(v)) << "after operation " << op;
  }
}

TEST(VectorAnnotationsTest, RelocatedNestedVectors) {
  // vectors of 4 ints in vectors of 2 of them (20 and 44 bytes with sizes of 4 bytes): shifted, they change of position
  // in the granules of AddressSanitizer, which loses a part of their poisoning, re-established at each depth (see
  // memory_details::AsanReannotate)
  using Inner = FixedCapacityVector<int, 4>;
  using Middle = FixedCapacityVector<Inner, 2>;
  const auto makeMiddle = [](int x) {
    Middle middle;
    for (int i = 0; i < x % 3; ++i) {
      middle.emplace_back(static_cast<Inner::size_type>((x + i) % 5), x);
    }
    return middle;
  };
  CheckRelocatedNestedVectors<vector<Middle>>(makeMiddle);
  CheckRelocatedNestedVectors<SmallVector<Middle, 3>>(makeMiddle);
  // SmallVectors of 68 bytes aligned on 4 bytes on 32-bit targets (72 bytes aligned on 8 on 64-bit ones), small or not
  CheckRelocatedNestedVectors<vector<SmallVector<Inner, 3>>>([](int x) {
    SmallVector<Inner, 3> smallVec;
    for (int i = 0; i < x % 5; ++i) {
      smallVec.emplace_back(static_cast<Inner::size_type>((x + i) % 5), x);
    }
    return smallVec;
  });
  CheckRelocatedNestedVectors<vector<InlineVectorHolder>>([](int x) { return InlineVectorHolder(x); });
}

#ifdef __cpp_lib_memory_resource
/// The storages deallocated by a vector of type V are unpoisoned: given back by the resource to the next allocations of
/// the same size, they are written without AddressSanitizer report. Each storage is deallocated with free slots.
template <class V>
int CheckDeallocatedStorageUnpoisoned() {
  annotations_test::RecyclingResource resource;
  const typename V::allocator_type alloc(&resource);
  for (int round = 0; round < 3; ++round) {
    V v(alloc);
    for (int i = 0; i < 40; ++i) {
      v.emplace_back();
    }
    v.resize(5);
    V other(alloc);
    other.resize(30);
    v = std::move(other);  // deallocates the storage of 40 elements or more
    v.resize(10);
    v.shrink_to_fit();  // deallocates the storage of 30 elements
    v.resize(3);
    v.shrink_to_fit();  // deallocates the storage of 10 elements (a SmallVector goes back to its inline storage)
    v.clear();
    v.shrink_to_fit();  // deallocates the storage of 3 elements (amc::vector)
    V last(alloc);
    last.reserve(50);
    last.emplace_back();  // its storage is deallocated by its destructor
  }
  return resource.nbReused();
}

TEST(VectorAnnotationsTest, DeallocatedStorageUnpoisoned) {
  EXPECT_GE((CheckDeallocatedStorageUnpoisoned<vector<int, std::pmr::polymorphic_allocator<int>>>()), 8);
  EXPECT_GE((CheckDeallocatedStorageUnpoisoned<SmallVector<int, 4, std::pmr::polymorphic_allocator<int>>>()), 6);
  using Fixed = FixedCapacityVector<int, 3>;
  EXPECT_GE((CheckDeallocatedStorageUnpoisoned<vector<Fixed, std::pmr::polymorphic_allocator<Fixed>>>()), 8);
}
#endif

#ifdef AMC_ASAN_ANNOTATIONS
constexpr bool kAsanAnnotations = true;
#else
constexpr bool kAsanAnnotations = false;
#endif

/// With the annotations, the accesses to a slot without element of a vector of type V of ints are reported: after the
/// last element, after pop_back, erase and clear (with elements of 4 bytes, each slot is the last bytes of its granule
/// or a whole granule).
template <class V>
void CheckStaleAccessesReported() {
  using annotations_test::ReadBytes;
  V v{1, 2, 3};
  v.reserve(8);
  const int* const data = v.data();
  EXPECT_DEATH(ReadBytes(data[3]), "use-after-poison");
  v.pop_back();
  EXPECT_DEATH(ReadBytes(data[2]), "use-after-poison");
  v.erase(v.begin());
  EXPECT_DEATH(ReadBytes(data[1]), "use-after-poison");
  v.clear();
  EXPECT_DEATH(ReadBytes(data[0]), "use-after-poison");
  EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(v));
}

TEST(VectorAnnotationsTest, StaleAccessesReported) {
  if (!kAsanAnnotations) {
    GTEST_SKIP() << "without the AddressSanitizer annotations";
  }
  using annotations_test::ReadBytes;
  CheckStaleAccessesReported<FixedCapacityVector<int, 8>>();
  CheckStaleAccessesReported<SmallVector<int, 8>>();
  CheckStaleAccessesReported<vector<int>>();
  CheckStaleAccessesReported<vector<int, std::allocator<int>>>();

  // a reference to an inline element kept while a SmallVector grows into a dynamic storage (but the first bytes of its
  // inline storage hold the pointer to it)
  SmallVector<int, 8> smallVec{1, 2, 3, 4, 5, 6, 7, 8};
  const int* const inlineData = smallVec.data();
  smallVec.push_back(9);
  EXPECT_DEATH(ReadBytes(inlineData[4]), "use-after-poison");
  EXPECT_DEATH(ReadBytes(smallVec.data()[9]), "use-after-poison");

  // the source of a move
  SmallVector<int, 8> source{1, 2, 3};
  const SmallVector<int, 8> moved(std::move(source));
  EXPECT_DEATH(ReadBytes(source.data()[0]), "use-after-poison");  // NOLINT(bugprone-use-after-move)

  // the elements of vectors relocated with memcpy keep their poisoned bytes, when the vector grows or shifts them
  vector<SmallVector<int, 4>> vectors(1);
  vectors[0].push_back(1);
  for (int i = 0; i < 100; ++i) {
    vectors.emplace_back(2, i);
  }
  EXPECT_DEATH(ReadBytes(vectors[0].data()[1]), "use-after-poison");
  FixedCapacityVector<FixedCapacityVector<int, 4>, 6> fixedVectors(3);
  fixedVectors[2].push_back(1);
  fixedVectors.insert(fixedVectors.begin(), FixedCapacityVector<int, 4>());
  EXPECT_DEATH(ReadBytes(fixedVectors[3].data()[1]), "use-after-poison");
  fixedVectors.erase(fixedVectors.begin(), fixedVectors.begin() + 2);
  EXPECT_DEATH(ReadBytes(fixedVectors[1].data()[1]), "use-after-poison");
  EXPECT_TRUE(annotations_test::NestedVectorAnnotationsMatch(fixedVectors));
}

}  // namespace amc
