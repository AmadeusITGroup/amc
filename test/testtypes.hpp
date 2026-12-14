#pragma once

#include <amc/allocator.hpp>
#include <amc/type_traits.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>

#ifdef AMC_CXX20
#include <compare>
#endif

namespace amc {

struct Foo {
  Foo(int32_t i = 0) : _ptr(malloc(i)), _c(0U), _i(static_cast<int16_t>(i)) {}

  Foo(const Foo& foo) : _ptr(malloc(foo._i)), _c(foo._c), _i(foo._i) {}

  Foo& operator=(const Foo& foo) {
    _ptr = realloc(_ptr, foo._i);
    _c = foo._c;
    _i = foo._i;
    return *this;
  }

  Foo(Foo&& foo) noexcept : _ptr(foo._ptr), _c(foo._c), _i(foo._i) { foo._ptr = nullptr; }

  Foo& operator=(Foo&& foo) noexcept {
    std::swap(_ptr, foo._ptr);
    std::swap(_c, foo._c);
    std::swap(_i, foo._i);
    return *this;
  }

  ~Foo() { free(_ptr); }

  operator int32_t() const { return _i; }

#ifdef AMC_CXX20
  auto operator<=>(const Foo& o) const { return _i <=> o._i; }
#endif

  void* _ptr;
  int8_t _c;
  int16_t _i;
};

struct TriviallyCopyableType {
  TriviallyCopyableType(int32_t i = 0) : _c(0U), _i(static_cast<int16_t>(i)) {}

  operator int32_t() const { return _i; }

#ifdef AMC_CXX20
  auto operator<=>(const TriviallyCopyableType& o) const { return _i <=> o._i; }
#endif

  int8_t _c;
  int16_t _i;
};

struct NonCopyableType {
  NonCopyableType(int i = 7) : _i(i) {}

  NonCopyableType(const NonCopyableType&) = delete;
  NonCopyableType& operator=(const NonCopyableType&) = delete;

  NonCopyableType(NonCopyableType&& o) noexcept : _i(o._i) {}

  NonCopyableType& operator=(NonCopyableType&& o) noexcept {
    if (this != &o) {
      _i = o._i;
    }
    return *this;
  }

  bool operator==(const NonCopyableType& o) const { return _i == o._i; }

#ifdef AMC_CXX20
  auto operator<=>(const NonCopyableType& o) const = default;
#endif

  operator int32_t() const { return _i; }

  int _i;
};

struct SimpleNonTriviallyCopyableType {
  SimpleNonTriviallyCopyableType(int i = 7) : _i(i) {}

  ~SimpleNonTriviallyCopyableType() {}

  bool operator==(const SimpleNonTriviallyCopyableType& o) const { return _i == o._i; }

  operator int32_t() const { return _i; }

#ifdef AMC_CXX20
  auto operator<=>(const SimpleNonTriviallyCopyableType& o) const = default;
#endif

  int _i;
};

struct NonTrivialType {
  NonTrivialType(uint32_t i = 0U) : _i(i) {}

  operator uint32_t() const { return _i; }

#ifdef AMC_CXX20
  auto operator<=>(const NonTrivialType& o) const = default;
#endif

  uint32_t _i;
};

/// Over-aligned type: its alignment is larger than the one guaranteed by malloc (alignof(std::max_align_t)).
struct alignas(64) OverAlignedType {
  OverAlignedType(int32_t i = 0) : _i(i) {}

  operator int32_t() const { return _i; }

#ifdef AMC_CXX20
  // Not defaulted: they would compare the padding too, and make the type trivially equality comparable, for which the
  // vectorized std::find of the MSVC STL 14.51 compiled by clang-cl asserts that the element size is 1, 2, 4 or 8.
  bool operator==(const OverAlignedType& o) const { return _i == o._i; }
  std::strong_ordering operator<=>(const OverAlignedType& o) const { return _i <=> o._i; }
#endif

  int32_t _i;
  char _padding[60]{};  // explicit padding to its alignment, as MSVC warns about implicit padding (C4324)
};

static_assert(!std::is_trivial<NonTrivialType>::value, "");
static_assert(std::is_trivially_copyable<NonTrivialType>::value, "");
static_assert(!std::is_trivially_copyable<SimpleNonTriviallyCopyableType>::value, "");
static_assert(alignof(OverAlignedType) > alignof(std::max_align_t), "");
static_assert(sizeof(OverAlignedType) == alignof(OverAlignedType), "");

/// Type whose move assignment does not preserve its value when self move assigned, which is allowed by the standard
/// (Cpp17MoveAssignable specifies the value of the assigned object only when it is not the moved-from object).
struct SelfMoveUnsafeType {
  static constexpr int32_t kMovedFromValue = -1;

  SelfMoveUnsafeType(int32_t i = 0) : _i(i) {}

  SelfMoveUnsafeType(const SelfMoveUnsafeType&) = default;
  SelfMoveUnsafeType& operator=(const SelfMoveUnsafeType&) = default;

  SelfMoveUnsafeType(SelfMoveUnsafeType&& o) noexcept : _i(o._i) { o._i = kMovedFromValue; }

  SelfMoveUnsafeType& operator=(SelfMoveUnsafeType&& o) noexcept {
    _i = o._i;
    o._i = kMovedFromValue;
    return *this;
  }

  operator int32_t() const { return _i; }

  int32_t _i;
};

static_assert(!amc::is_trivially_relocatable<SelfMoveUnsafeType>::value, "");

/// Stateful comparator of integers, comparing their remainders of the division by the modulo given at construction.
/// A default constructed one compares the integers themselves (if they are non negative).
struct ModuloCompare {
  ModuloCompare() = default;
  explicit ModuloCompare(int32_t modulo) : _modulo(modulo) {}

  bool operator()(int32_t lhs, int32_t rhs) const { return lhs % _modulo < rhs % _modulo; }

  int32_t _modulo = std::numeric_limits<int32_t>::max();
};

/// Comparator of integers with operator>, which cannot be derived from (unlike most comparators).
struct FinalGreaterCompare final {
  bool operator()(int32_t lhs, int32_t rhs) const { return lhs > rhs; }
};

/// Comparison functions of integers, for the sets whose comparator is a function pointer.
inline bool LessInt32(int32_t lhs, int32_t rhs) { return lhs < rhs; }
inline bool GreaterInt32(int32_t lhs, int32_t rhs) { return lhs > rhs; }

/// Key of the integers of a ten (from 10 * _tens to 10 * _tens + 9), for TensCompare.
struct Tens {
  int32_t _tens;
};

/// Transparent comparator of non negative integers, which also compares them with a key of their ten: a key is
/// equivalent to several elements.
struct TensCompare {
  using is_transparent = void;

  bool operator()(int32_t lhs, int32_t rhs) const { return lhs < rhs; }
  bool operator()(int32_t lhs, Tens rhs) const { return lhs / 10 < rhs._tens; }
  bool operator()(Tens lhs, int32_t rhs) const { return lhs._tens < rhs / 10; }
};

/// Comparator of integers with operator<, whose copies and moves are not noexcept (even though they never throw).
struct PotentiallyThrowingMoveCompare {
  PotentiallyThrowingMoveCompare() = default;
  PotentiallyThrowingMoveCompare(const PotentiallyThrowingMoveCompare&) noexcept(false) {}
  PotentiallyThrowingMoveCompare& operator=(const PotentiallyThrowingMoveCompare&) noexcept(false) { return *this; }

  bool operator()(int32_t lhs, int32_t rhs) const { return lhs < rhs; }
};

/// Stateful comparator of integers (see ModuloCompare) whose copies are not noexcept (even though they never throw),
/// and which has no move operations, but whose swap, found by argument dependent lookup, is noexcept: swapping it with
/// std::swap would copy it. Its swap counts its calls.
struct NothrowSwapModuloCompare : ModuloCompare {
  NothrowSwapModuloCompare() = default;
  explicit NothrowSwapModuloCompare(int32_t modulo) : ModuloCompare(modulo) {}
  NothrowSwapModuloCompare(const NothrowSwapModuloCompare& o) noexcept(false) : ModuloCompare(o) {}
  NothrowSwapModuloCompare& operator=(const NothrowSwapModuloCompare& o) noexcept(false) {
    _modulo = o._modulo;
    return *this;
  }

  friend void swap(NothrowSwapModuloCompare& lhs, NothrowSwapModuloCompare& rhs) noexcept {
    std::swap(lhs._modulo, rhs._modulo);
    ++NbSwaps();
  }

  static int& NbSwaps() noexcept {
    static int nbSwaps = 0;
    return nbSwaps;
  }
};

struct CompareException {};

/// Comparator of integers with operator<, which throws CompareException once 'NbComparisonsBeforeThrow()' comparisons
/// have been done (never if negative).
struct ThrowingCompare {
  static int& NbComparisonsBeforeThrow() {
    static int nbComparisonsBeforeThrow = -1;
    return nbComparisonsBeforeThrow;
  }

  bool operator()(int32_t lhs, int32_t rhs) const {
    int& nbComparisonsBeforeThrow = NbComparisonsBeforeThrow();
    if (nbComparisonsBeforeThrow >= 0 && nbComparisonsBeforeThrow-- == 0) {
      throw CompareException();
    }
    return lhs < rhs;
  }
};

/// Character traits of char counting the calls to 'compare', on which all the comparison operators of the strings of
/// these traits rely.
struct CountingCharTraits : std::char_traits<char> {
  static int& NbCompares() {
    static int nbCompares = 0;
    return nbCompares;
  }

  static int compare(const char* s1, const char* s2, std::size_t n) {
    ++NbCompares();
    return std::char_traits<char>::compare(s1, s2, n);
  }
};

/// String counting its comparisons (see CountingCharTraits).
using CountingString = std::basic_string<char, CountingCharTraits>;

/// Type only providing operator== and operator< (no operator<=>, no conversion to an arithmetic type): from C++20,
/// containers of this type should still be comparable, like the standard ones which use 'synth-three-way'.
struct LessComparableType {
  LessComparableType(int32_t i = 0) : _i(i) {}

  bool operator==(const LessComparableType& o) const { return _i == o._i; }
  bool operator<(const LessComparableType& o) const { return _i < o._i; }

  int32_t _i;
};

/// Type without any comparison operator (nor conversion to a comparable type), ordered by NonComparableTypeLess: from
/// C++20, like the standard ones, containers of this type are not three-way comparable (which type traits must tell).
struct NonComparableType {
  int32_t _i;
};

struct NonComparableTypeLess {
  bool operator()(const NonComparableType& lhs, const NonComparableType& rhs) const { return lhs._i < rhs._i; }
};

/// Type ordered by its key only, while operator== also compares its value: values of the same key are equivalent (for
/// std::less and operator<=>) without being equal, so the sets must not search them with operator==.
struct KeyValueType {
  KeyValueType(int32_t key = 0, int32_t value = 0) : _key(key), _value(value) {}

  bool operator==(const KeyValueType& o) const { return _key == o._key && _value == o._value; }
#ifdef AMC_CXX20
  auto operator<=>(const KeyValueType& o) const { return _key <=> o._key; }
#else
  bool operator<(const KeyValueType& o) const { return _key < o._key; }
#endif

  int32_t _key;
  int32_t _value;
};

#ifdef AMC_CXX20
/// Ordered by its tens with its own operator<, while its defaulted operator<=> compares its whole value: the sets order
/// it with operator<, which operator<=> cannot replace.
struct TensOrderedType {
  auto operator<=>(const TensOrderedType&) const = default;
  bool operator<(const TensOrderedType& o) const { return _i / 10 < o._i / 10; }

  int32_t _i;
};
#endif

struct CopyException {};

struct TypeStats {
  static TypeStats _stats;

  /// Called by each copy (construction or assignment) of a ComplexType, before it modifies anything.
  /// Throws CopyException when the number of copies set in '_nbCopiesBeforeThrow' have been done, never if negative.
  void copy() {
    if (_nbCopiesBeforeThrow >= 0 && _nbCopiesBeforeThrow-- == 0) {
      throw CopyException();
    }
  }

  void start() { _count = true; }
  void end() { _count = false; }

  void construct() {
    if (_count) {
      ++_nbConstructs;
    }
  }
  void copyConstruct() {
    if (_count) {
      ++_nbCopyConstructs;
    }
  }
  void moveConstruct() {
    if (_count) {
      ++_nbMoveConstructs;
    }
  }
  void copyAssign() {
    if (_count) {
      ++_nbCopyAssignments;
    }
  }
  void moveAssign() {
    if (_count) {
      ++_nbMoveAssignments;
    }
  }
  void destruct() {
    if (_count) {
      ++_nbDestructs;
    }
  }
  void malloc() {
    if (_count) {
      ++_nbMallocs;
    }
  }
  void realloc() {
    if (_count) {
      ++_nbReallocs;
    }
  }
  void free() {
    if (_count) {
      ++_nbFree;
    }
  }

  size_t _nbConstructs{};
  size_t _nbCopyConstructs{};
  size_t _nbMoveConstructs{};
  size_t _nbCopyAssignments{};
  size_t _nbMoveAssignments{};
  size_t _nbDestructs{};

  size_t _nbMallocs{};
  size_t _nbReallocs{};
  size_t _nbFree{};

  int _nbCopiesBeforeThrow{-1};

  bool _count{};
};

template <bool IsTriviallyRelocatable>
struct ComplexType {
  static const size_t kMaxMallocSize = 10000;

  ComplexType(uint32_t i = 0) : _ptr(malloc(i % kMaxMallocSize)), _c(0U), _i(i) {
    if (i % kMaxMallocSize != 0 && !_ptr) {
      throw std::bad_alloc();
    }
    TypeStats::_stats.construct();
    if (_ptr) {
      TypeStats::_stats.malloc();
    }
  }

  explicit ComplexType(const ComplexType* p) : _ptr(malloc(p->_i % kMaxMallocSize)), _c(0U), _i(p->_i) {
    if (p->_i % kMaxMallocSize != 0 && !_ptr) {
      throw std::bad_alloc();
    }
    TypeStats::_stats.construct();
    if (_ptr) {
      TypeStats::_stats.malloc();
    }
  }

  ComplexType(const ComplexType& o) : _ptr(MallocCopy(o)), _c(o._c), _i(o._i) {
    TypeStats::_stats.copyConstruct();
    if (_ptr) {
      TypeStats::_stats.malloc();
    }
  }

  ComplexType& operator=(const ComplexType& o) {
    if (this != &o) {
      TypeStats::_stats.copy();
      if (o._i > _i) {
        if (_ptr) {
          TypeStats::_stats.realloc();
        } else {
          TypeStats::_stats.malloc();
        }
        void* newPtr = realloc(_ptr, o._i % kMaxMallocSize);
        if (!newPtr) {
          throw std::bad_alloc();
        }
        _ptr = newPtr;
      }
      _c = o._c;
      _i = o._i;
      TypeStats::_stats.copyAssign();
    }
    return *this;
  }

  ComplexType(ComplexType&& o) noexcept : _ptr(o._ptr), _c(o._c), _i(o._i) {
    o._ptr = nullptr;
    o._i = 0;
    TypeStats::_stats.moveConstruct();
  }

  ComplexType& operator=(ComplexType&& o) noexcept {
    if (this != &o) {
      if (_ptr) {
        TypeStats::_stats.free();
      }
      free(_ptr);
      _ptr = o._ptr;
      _i = o._i;
      o._ptr = nullptr;
      o._i = 0;
      TypeStats::_stats.moveAssign();
    }
    return *this;
  }

  ~ComplexType() {
    if (_ptr) {
      TypeStats::_stats.free();
    }
    free(_ptr);
    TypeStats::_stats.destruct();
  }

  operator uint32_t() const { return _i; }

#ifdef AMC_CXX20
  auto operator<=>(const ComplexType& o) const { return _i <=> o._i; }
#else
  bool operator==(const ComplexType& o) const { return _i == o._i; }
  bool operator<(const ComplexType& o) const { return _i < o._i; }
  bool operator>(const ComplexType& o) const { return _i > o._i; }
#endif

  using trivially_relocatable =
      typename std::conditional<IsTriviallyRelocatable, std::true_type, std::false_type>::type;

  void* _ptr;
  int8_t _c;
  uint32_t _i;

 private:
  static void* MallocCopy(const ComplexType& o) {
    TypeStats::_stats.copy();
    return malloc(o._i % kMaxMallocSize);
  }
};

using ComplexNonTriviallyRelocatableType = ComplexType<false>;
using ComplexTriviallyRelocatableType = ComplexType<true>;

struct NonTriviallyRelocatableType {
  NonTriviallyRelocatableType(uint32_t i = 0) : _data(i) {}
  operator uint32_t() const { return _data._i; }
  ComplexNonTriviallyRelocatableType _data;
};

static_assert(!std::is_trivially_copyable<ComplexTriviallyRelocatableType>::value, "");
static_assert(amc::is_trivially_relocatable<ComplexTriviallyRelocatableType>::value, "");
static_assert(!amc::is_trivially_relocatable<ComplexNonTriviallyRelocatableType>::value, "");
static_assert(!amc::is_trivially_relocatable<NonTriviallyRelocatableType>::value, "");

/// Throws an 'Exception', always, but without the optimizer knowing it: in Release, MSVC would warn that the code of
/// the headers of amc following an inlined call to a function which always throws is unreachable (C4702).
template <class Exception>
void AlwaysThrow() {
  static volatile bool doThrow = true;
  if (doThrow) {
    throw Exception();
  }
}

struct MoveForbiddenException {};

template <bool IsTriviallyRelocatable>
struct MoveForbidden {
  MoveForbidden() = default;

  MoveForbidden(const MoveForbidden&) = delete;
  MoveForbidden& operator=(const MoveForbidden&) = delete;
  MoveForbidden(MoveForbidden&&) { AlwaysThrow<MoveForbiddenException>(); }
  MoveForbidden& operator=(MoveForbidden&&) {
    AlwaysThrow<MoveForbiddenException>();
    return *this;
  }

  using trivially_relocatable =
      typename std::conditional<IsTriviallyRelocatable, std::true_type, std::false_type>::type;
};

/// Non trivially relocatable type with a value, whose moves throw MoveForbiddenException once 'NbMovesBeforeThrow()'
/// moves have been done (never if negative). After a throw, 'NbMovesBeforeThrow()' is set to 'NbMovesBeforeNextThrow()'
/// (-1 by default, throwing only once): the operation undoing a failed one may throw as well. A throwing move has
/// already written its value: relocating elements to the inline storage of a SmallVector, which shares its first bytes
/// with the pointer to its dynamic storage, then overwrites this pointer. Its copy constructions throw CopyException
/// once 'NbCopiesBeforeThrow()' copies have been done (never if negative): containers copy the elements whose moves may
/// throw. Counts its live objects, to detect leaks.
struct ThrowingMoveType {
  static int& NbMovesBeforeThrow() {
    static int nbMovesBeforeThrow = -1;
    return nbMovesBeforeThrow;
  }
  static int& NbMovesBeforeNextThrow() {
    static int nbMovesBeforeNextThrow = -1;
    return nbMovesBeforeNextThrow;
  }
  static int& NbCopiesBeforeThrow() {
    static int nbCopiesBeforeThrow = -1;
    return nbCopiesBeforeThrow;
  }
  static int& NbLive() {
    static int nbLive = 0;
    return nbLive;
  }

  ThrowingMoveType(int32_t i = 0) : _i(i) { ++NbLive(); }
  ThrowingMoveType(const ThrowingMoveType& o) : _i(o._i) {
    int& nbCopiesBeforeThrow = NbCopiesBeforeThrow();
    if (nbCopiesBeforeThrow >= 0 && nbCopiesBeforeThrow-- == 0) {
      throw CopyException();
    }
    ++NbLive();
  }
  ThrowingMoveType(ThrowingMoveType&& o) : _i(o._i) {
    Move();
    ++NbLive();
  }
  ThrowingMoveType& operator=(const ThrowingMoveType& o) = default;
  ThrowingMoveType& operator=(ThrowingMoveType&& o) {
    _i = o._i;
    Move();
    return *this;
  }
  ~ThrowingMoveType() { --NbLive(); }

  operator int32_t() const { return _i; }

  static void Move() {
    int& nbMovesBeforeThrow = NbMovesBeforeThrow();
    if (nbMovesBeforeThrow >= 0 && nbMovesBeforeThrow-- == 0) {
      nbMovesBeforeThrow = NbMovesBeforeNextThrow();
      throw MoveForbiddenException();
    }
  }

  int32_t _i;
};

static_assert(!amc::is_trivially_relocatable<ThrowingMoveType>::value, "");

/// Non trivially relocatable type with a value, whose moves cannot throw (-1 for a moved from object). Counts its live
/// objects, and their maximum number since 'MaxNbLive()' was last reset.
struct NothrowMoveType {
  static int& NbLive() {
    static int nbLive = 0;
    return nbLive;
  }
  static int& MaxNbLive() {
    static int maxNbLive = 0;
    return maxNbLive;
  }

  NothrowMoveType(int32_t i = 0) noexcept : _i(i) { Construct(); }
  NothrowMoveType(NothrowMoveType&& o) noexcept : _i(o._i) {
    o._i = -1;
    Construct();
  }
  ~NothrowMoveType() { --NbLive(); }

  operator int32_t() const { return _i; }

  static void Construct() noexcept {
    const int nbLive = ++NbLive();
    if (MaxNbLive() < nbLive) {
      MaxNbLive() = nbLive;
    }
  }

  int32_t _i;
};

static_assert(!amc::is_trivially_relocatable<NothrowMoveType>::value, "");
static_assert(std::is_nothrow_move_constructible<NothrowMoveType>::value, "");

struct AssignmentException {};

/// Non trivially relocatable type owning a heap allocated value, whose copy and move assignments throw
/// AssignmentException, before modifying anything, once 'NbAssignmentsBeforeThrow()' assignments have been done (never
/// if negative). After a throw, 'NbAssignmentsBeforeThrow()' is set to 'NbAssignmentsBeforeNextThrow()' (-1 by default,
/// throwing only once): the operation undoing a failed one may throw as well. Its moves construct without throwing.
/// Counts its live objects and its throws, a leaked object also leaking its value for the sanitizers.
struct ThrowingAssignmentType {
  static int& NbAssignmentsBeforeThrow() {
    static int nbAssignmentsBeforeThrow = -1;
    return nbAssignmentsBeforeThrow;
  }
  static int& NbAssignmentsBeforeNextThrow() {
    static int nbAssignmentsBeforeNextThrow = -1;
    return nbAssignmentsBeforeNextThrow;
  }
  static int& NbThrows() {
    static int nbThrows = 0;
    return nbThrows;
  }
  static int& NbLive() {
    static int nbLive = 0;
    return nbLive;
  }

  ThrowingAssignmentType(int32_t i = 0) : _p(new int32_t(i)) { ++NbLive(); }
  ThrowingAssignmentType(const ThrowingAssignmentType& o) : _p(o._p ? new int32_t(*o._p) : nullptr) { ++NbLive(); }
  ThrowingAssignmentType(ThrowingAssignmentType&& o) noexcept : _p(o._p) {
    o._p = nullptr;
    ++NbLive();
  }
  ThrowingAssignmentType& operator=(const ThrowingAssignmentType& o) {
    Assign();
    if (this != &o) {
      int32_t* p = o._p ? new int32_t(*o._p) : nullptr;
      delete _p;
      _p = p;
    }
    return *this;
  }
  ThrowingAssignmentType& operator=(ThrowingAssignmentType&& o) {
    Assign();
    if (this != &o) {
      delete _p;
      _p = o._p;
      o._p = nullptr;
    }
    return *this;
  }
  ~ThrowingAssignmentType() {
    delete _p;
    --NbLive();
  }

  /// -1 for a moved from object
  operator int32_t() const { return _p != nullptr ? *_p : -1; }

  static void Assign() {
    int& nbAssignmentsBeforeThrow = NbAssignmentsBeforeThrow();
    if (nbAssignmentsBeforeThrow >= 0 && nbAssignmentsBeforeThrow-- == 0) {
      nbAssignmentsBeforeThrow = NbAssignmentsBeforeNextThrow();
      ++NbThrows();
      throw AssignmentException();
    }
  }

  int32_t* _p;
};

static_assert(!amc::is_trivially_relocatable<ThrowingAssignmentType>::value, "");

template <unsigned int Size>
struct UnalignedToPtr {
  static constexpr size_t kIntSize = Size < sizeof(uint32_t) ? Size : sizeof(uint32_t);

  UnalignedToPtr(uint32_t i) { std::memcpy(c, &i, kIntSize); }

  operator uint32_t() const {
    uint32_t ret{};
    std::memcpy(&ret, c, kIntSize);
    return ret;
  }

  char c[Size];
};

template <unsigned int Size, class T>
struct UnalignedToPtr2 {
  static constexpr size_t kIntSize = Size < sizeof(uint32_t) ? Size : sizeof(uint32_t);

  UnalignedToPtr2(uint32_t i) { std::memcpy(c, &i, kIntSize); }

  operator uint32_t() const {
    uint32_t ret{};
    std::memcpy(&ret, c, kIntSize);
    return ret;
  }

  T e;
  char c[Size];
};

class TestAllocator {
 public:
  void* allocate(size_t n) {
    if (n > 20) {
      throw std::bad_alloc();
    }
    return bytes;
  }

  void deallocate(void*, size_t) {}

 private:
  char bytes[20];
};

/// Basic allocator counting its live allocations, to detect memory leaks without relying on sanitizers.
class CountingAllocator {
 public:
  static int64_t& NbLiveAllocations() {
    static int64_t nbLiveAllocations = 0;
    return nbLiveAllocations;
  }

  void* allocate(size_t n) {
    void* p = malloc(n);
    if (!p) {
      throw std::bad_alloc();
    }
    ++NbLiveAllocations();
    return p;
  }

  void* reallocate(void* p, size_t, size_t newSz) {
    void* newPtr = realloc(p, newSz);
    if (!newPtr) {
      throw std::bad_alloc();
    }
    if (!p) {
      ++NbLiveAllocations();
    }
    return newPtr;
  }

  void deallocate(void* p, size_t) {
    if (p) {
      --NbLiveAllocations();
    }
    free(p);
  }
};

/// CountingAllocator as a singleton, for BasicSingletonAllocatorAdaptor (which calls the methods of its 'instance()').
class SingletonCountingAllocator : public CountingAllocator {
 public:
  static SingletonCountingAllocator& instance() {
    static SingletonCountingAllocator allocator;
    return allocator;
  }
};

/// Basic allocator with a state, its arena: allocators of the same arena are equal. Each allocated block records the
/// arena of its allocator, to count the blocks deallocated by an allocator of another arena, which must never happen.
class ArenaAllocator {
 public:
  static int64_t& NbLiveAllocations() {
    static int64_t nbLiveAllocations = 0;
    return nbLiveAllocations;
  }
  static int64_t& NbArenaMismatches() {
    static int64_t nbArenaMismatches = 0;
    return nbArenaMismatches;
  }

  explicit ArenaAllocator(int arena = 0) noexcept : _arena(arena) {}

  void* allocate(size_t n) {
    char* block = static_cast<char*>(malloc(n + kHeaderSize));
    if (!block) {
      throw std::bad_alloc();
    }
    std::memcpy(block, &_arena, sizeof(_arena));
    ++NbLiveAllocations();
    return block + kHeaderSize;
  }

  void* reallocate(void* p, size_t, size_t newSz) {
    if (!p) {
      return allocate(newSz);
    }
    char* block = checkArena(p);
    block = static_cast<char*>(realloc(block, newSz + kHeaderSize));
    if (!block) {
      throw std::bad_alloc();
    }
    return block + kHeaderSize;
  }

  void deallocate(void* p, size_t) {
    if (p) {
      free(checkArena(p));
      --NbLiveAllocations();
    }
  }

  bool operator==(const ArenaAllocator& o) const { return _arena == o._arena; }

 private:
  static constexpr size_t kHeaderSize = alignof(std::max_align_t);

  char* checkArena(void* p) const {
    char* block = static_cast<char*>(p) - kHeaderSize;
    int arena;
    std::memcpy(&arena, block, sizeof(arena));
    if (arena != _arena) {
      ++NbArenaMismatches();
    }
    return block;
  }

  int _arena;
};

/// Standard allocator of an arena, which does not propagate (default of std::allocator_traits).
template <class T>
using ArenaAllocatorOf = BasicAllocatorWrapper<T, ArenaAllocator>;

/// Standard allocator of an arena, propagating on container copy assignment, move assignment and swap.
template <class T>
class PropagatingArenaAllocator : public BasicAllocatorWrapper<T, ArenaAllocator> {
 public:
  using propagate_on_container_copy_assignment = std::true_type;
  using propagate_on_container_move_assignment = std::true_type;
  using propagate_on_container_swap = std::true_type;

  template <class U>
  struct rebind {
    using other = PropagatingArenaAllocator<U>;
  };

  PropagatingArenaAllocator() = default;

  // ::amc::ArenaAllocator, as MSVC would find the inaccessible name of the private base of BasicAllocatorWrapper
  explicit PropagatingArenaAllocator(const ::amc::ArenaAllocator& arenaAllocator)
      : BasicAllocatorWrapper<T, ::amc::ArenaAllocator>(arenaAllocator) {}

  template <class U>
  PropagatingArenaAllocator(const PropagatingArenaAllocator<U>& o)
      : BasicAllocatorWrapper<T, ::amc::ArenaAllocator>(o) {}
};

/// Standard allocator knowing its own address, like one registering itself somewhere: it is not trivially relocatable,
/// as its copies and moves update its address, but a memcpy does not. Counts its uses at a stale address.
class SelfAddressCheck {
 public:
  static int64_t& NbStaleAddresses() {
    static int64_t nbStaleAddresses = 0;
    return nbStaleAddresses;
  }

  SelfAddressCheck() noexcept : _self(this) {}
  SelfAddressCheck(const SelfAddressCheck&) noexcept : _self(this) {}
  SelfAddressCheck& operator=(const SelfAddressCheck&) noexcept { return *this; }
  ~SelfAddressCheck() { checkAddress(); }

  void checkAddress() const noexcept {
    if (_self != this) {
      ++NbStaleAddresses();
    }
  }

 private:
  const SelfAddressCheck* _self;
};

template <class T>
class SelfAddressAllocator : private SelfAddressCheck {
 public:
  using value_type = T;

  SelfAddressAllocator() noexcept = default;

  template <class U>
  SelfAddressAllocator(const SelfAddressAllocator<U>&) noexcept {}

  T* allocate(std::size_t n) {
    checkAddress();
    return std::allocator<T>().allocate(n);
  }

  void deallocate(T* p, std::size_t n) {
    checkAddress();
    std::allocator<T>().deallocate(p, n);
  }

  template <class U>
  bool operator==(const SelfAddressAllocator<U>&) const noexcept {
    return true;
  }

  template <class U>
  bool operator!=(const SelfAddressAllocator<U>&) const noexcept {
    return false;
  }
};

/// Basic allocator knowing its own address (see SelfAddressCheck): it is not trivially relocatable.
class SelfAddressBasicAllocator : private SelfAddressCheck {
 public:
  void* allocate(std::size_t n) {
    checkAddress();
    return SimpleAllocator().allocate(n);
  }

  void* reallocate(void* p, std::size_t oldSz, std::size_t newSz) {
    checkAddress();
    return SimpleAllocator().reallocate(p, oldSz, newSz);
  }

  void deallocate(void* p, std::size_t n) {
    checkAddress();
    SimpleAllocator().deallocate(p, n);
  }

  bool operator==(const SelfAddressBasicAllocator&) const noexcept { return true; }
};

/// Basic allocator which is not trivially copyable, but declared trivially relocatable.
class TriviallyRelocatableBasicAllocator : public SimpleAllocator {
 public:
  using trivially_relocatable = std::true_type;

  TriviallyRelocatableBasicAllocator() noexcept = default;
  TriviallyRelocatableBasicAllocator(const TriviallyRelocatableBasicAllocator&) noexcept {}
  TriviallyRelocatableBasicAllocator& operator=(const TriviallyRelocatableBasicAllocator&) noexcept { return *this; }
};

struct BiggerAllocateException {};
struct NullReallocateException {};

/// Its 'reallocate' throws for a null pointer: the vectors allocate their first storage rather than reallocating a null
/// pointer, which is slower with 'realloc'.
class TestReallocateAllocator {
 public:
  void* allocate(size_t n) {
    if (n > 10) {
      throw BiggerAllocateException();
    }
    return bytes;
  }

  void* reallocate(void* p, size_t, size_t newSz) {
    if (!p) {
      throw NullReallocateException();
    }
    if (newSz > 20) {
      throw std::bad_alloc();
    }
    return bytes;
  }
  void deallocate(void*, size_t) {}

 private:
  char bytes[20];
};

}  // namespace amc
