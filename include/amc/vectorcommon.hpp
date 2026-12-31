#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "config.hpp"
#include "hasreallocate.hpp"
#include "isdetected.hpp"
#include "memory.hpp"
#include "numeric.hpp"
#include "type_traits.hpp"
#include "utility.hpp"

#ifdef AMC_CXX23
#include <ranges>
#endif

#ifdef AMC_CXX20
#include "algorithm.hpp"
#endif

namespace amc {
namespace vec {
template <class T>
struct is_swap_noexcept : std::integral_constant<bool, std::is_nothrow_move_constructible<T>::value &&
                                                           amc::is_nothrow_swappable<T>::value> {};
template <class T>
struct is_shift_nothrow : std::integral_constant<bool, amc::is_trivially_relocatable<T>::value ||
                                                           (std::is_nothrow_move_constructible<T>::value &&
                                                            std::is_nothrow_move_assignable<T>::value)> {};
template <class T>
struct is_move_construct_nothrow : std::integral_constant<bool, amc::is_trivially_relocatable<T>::value ||
                                                                    std::is_nothrow_move_constructible<T>::value> {};

/// 'std::true_type' if 'Cond', 'Trait' otherwise. Unlike 'Cond || Trait::value', which instantiates 'Trait' even when
/// 'Cond' holds (the '||' only skips the evaluation of its second operand), 'Trait' is then not instantiated.
/// The exception specifications of the move operations and swap of a vector without inline elements must not
/// instantiate any trait of T: T may hold a vector of itself ('struct Node { amc::vector<Node> v; };'), the exception
/// specifications of the implicit move operations of Node then depend on the ones of the vector, and the traits of
/// Node on them in turn. GCC rejects this cycle, Clang computes wrong traits for Node or rejects it, depending on what
/// it instantiates first.
template <bool Cond, class Trait>
using LazyOr = typename std::conditional<Cond, std::true_type, Trait>::type;

/// Tells whether 'p' points to one of the 'n' elements starting at 'first'.
/// 'p' may point to an object unrelated to this range: the result of the built-in relational operators is then
/// unspecified, so the addresses are compared as integers instead, like std::less does (which would require the heavy
/// <functional> header). The offset of 'p' is compared as an unsigned value, which checks both bounds at once.
template <class T, class SizeType>
inline bool IsInRange(const T* p, const T* first, SizeType n) noexcept {
  return reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(first) <
         static_cast<std::uintptr_t>(n) * sizeof(T);
}

/// Count of elements 'n' as an unsigned value, to check it against the capacities: like with std::vector, whose
/// size_type is unsigned, a negative count of a signed 'SizeType' exceeds max_size() and makes the vector throw.
template <class SizeType>
inline std::uintmax_t ToUnsignedCount(SizeType n) noexcept {
  return static_cast<std::uintmax_t>(static_cast<typename std::make_unsigned<SizeType>::type>(n));
}

/// Number of elements after adding 'count' ones to 'size', to check against the capacities. The sum saturates: with a
/// 64 bits 'SizeType', a huge count must not wrap around to a small value which would pass the check.
template <class SizeType>
inline std::uintmax_t NeededCapacity(SizeType size, SizeType count) noexcept {
  return amc::saturating_add(static_cast<std::uintmax_t>(size), ToUnsignedCount(count));
}

/// Returns 'v' as is if it is a T, otherwise explicitly converted to a T: elements of a range of another type are
/// converted once and explicitly, instead of implicitly (MSVC warns about the narrowing ones).
template <class T, class U,
          typename std::enable_if<std::is_same<typename std::decay<U>::type, T>::value, bool>::type = true>
inline U&& AsValueType(U&& v) noexcept {
  return std::forward<U>(v);
}

template <class T, class U,
          typename std::enable_if<!std::is_same<typename std::decay<U>::type, T>::value, bool>::type = true>
inline T AsValueType(U&& v) {
  return static_cast<T>(std::forward<U>(v));
}

#ifdef AMC_ASAN_ANNOTATIONS
/// AddressSanitizer annotations of the vectors (see AMC_ASAN_ANNOTATIONS): the slots of their storages which hold no
/// element are poisoned, from their size to their capacity, as well as the bytes of the inline storage of a SmallVector
/// after the pointer to its dynamic storage. An inline storage is poisoned from its construction and unpoisoned at its
/// destruction (a FixedCapacityVector then has a destructor), a dynamic one is unpoisoned before its deallocation, as
/// an allocator may give its memory to other objects. The slots where an operation constructs elements are unpoisoned
/// first (SizeAnnotation), and the bytes of the elements only move with their poisoning (see RelocateBytes): they are
/// never unpoisoned, as they may hold poisoned bytes themselves (a vector of SmallVector). Only defined with the
/// annotations, like the members of the storages which call them: the operations call them through AMC_ASAN_ANNOTATE or
/// under AMC_ASAN_ANNOTATIONS.
template <class T>
inline void PoisonSlots(const T* first, std::uintmax_t n) noexcept {
  memory_details::PoisonBytes(first, static_cast<std::size_t>(n) * sizeof(T));
}

template <class T>
inline void UnpoisonSlots(const T* first, std::uintmax_t n) noexcept {
  memory_details::UnpoisonBytes(first, static_cast<std::size_t>(n) * sizeof(T));
}

/// Annotations of an operation changing the size of the vector 'v' in its storage. 'prepare(upper)', called once the
/// storage does not change any more, unpoisons the slots from the size up to 'upper' (at most the capacity: beyond, a
/// FixedCapacityVector of UncheckedGrowingPolicy overflows, which the sanitizer may report), where the operation
/// constructs elements. At the end of the scope, even if the operation throws, the slots from the size up to the
/// largest of 'upper' and the size at 'prepare' are poisoned: they hold no element. Without 'prepare', it does
/// nothing.
template <class T, class V>
class SizeAnnotation {
 public:
  explicit SizeAnnotation(const V& v) noexcept : _v(v) {}

  SizeAnnotation(const SizeAnnotation&) = delete;
  SizeAnnotation& operator=(const SizeAnnotation&) = delete;

  ~SizeAnnotation() {
    if (_prepared) {
      assert(_v.begin() == _first);
      const std::uintmax_t size = static_cast<std::uintmax_t>(_v.size());
      assert(size <= _end);
      PoisonSlots(_first + static_cast<std::size_t>(size), _end - size);
    }
  }

  void prepare(std::uintmax_t upper) noexcept {
    const std::uintmax_t size = static_cast<std::uintmax_t>(_v.size());
    _prepared = true;
    _first = _v.begin();
    _end = std::max(std::min(upper, static_cast<std::uintmax_t>(_v.capacity())), size);
    UnpoisonSlots(_first + static_cast<std::size_t>(size), _end - size);
  }

 private:
  const V& _v;
  bool _prepared = false;
  const T* _first = nullptr;
  std::uintmax_t _end = 0;
};

/// Annotations of a change of the dynamic storage of the vector 'v' (reallocation, or allocation if it has none), if
/// 'active': its free slots are unpoisoned for the change (the allocator may copy them), and those of its storage at
/// the end of the scope (the new one, or the old one if the change throws) are poisoned.
template <class T, class V>
class FreeSlotsAnnotation {
 public:
  FreeSlotsAnnotation(const V& v, bool active) noexcept : _v(v), _active(active) {
    if (active) {
      UnpoisonSlots(v.begin() + v.size(), static_cast<std::uintmax_t>(v.capacity() - v.size()));
    }
  }

  FreeSlotsAnnotation(const FreeSlotsAnnotation&) = delete;
  FreeSlotsAnnotation& operator=(const FreeSlotsAnnotation&) = delete;

  ~FreeSlotsAnnotation() {
    if (_active) {
      PoisonSlots(_v.begin() + _v.size(), static_cast<std::uintmax_t>(_v.capacity() - _v.size()));
    }
  }

 private:
  const V& _v;
  bool _active;
};
#endif

/// Shift 'n' elements starting at 'first' one slot to the right
/// Requirements: n != 0, with uninitialized memory starting at 'first + n'
/// Warning: no destroy is called for elements which has been moved from.
/// If a move throws, the element constructed in the uninitialized memory is destroyed.
/// (not declared noexcept(is_shift_nothrow<T>::value), as GCC warns about the rethrow when it is true)
/// With GCC, out of line, with the moves inlined into the loop (see AMC_FLATTEN_NOINLINE).
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
AMC_FLATTEN_NOINLINE void shift_right(T* first, SizeType n) {
  T* last = first + n;
  amc::construct_at(last, std::move(*(last - 1)));
  AMC_TRY {
    std::move_backward(first, last - 1, last);
  } AMC_CATCH_ALL {
    amc::destroy_at(last);
    AMC_RETHROW;
  }
}

/// Specialization for trivially relocatable types. Just use memmove here.
template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void shift_right(T* first, SizeType n) noexcept {
  (void)amc::uninitialized_relocate_n(first, n, first + 1);
}

/// Shift 'n' elements starting at 'first' 'count' slots to the right
/// Requirements: uninitialized memory starting at 'first + n'
/// Warning: no destroy is called for elements which has been moved from.
/// If a move throws, the elements constructed in the uninitialized memory are destroyed.
/// With GCC, out of line, with the moves inlined into the loops (see AMC_FLATTEN_NOINLINE).
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
AMC_FLATTEN_NOINLINE void shift_right(T* first, SizeType n, SizeType count) {
  if (count < n) {
    T* last = first + n;
    amc::uninitialized_move_n(last - count, count, last);  // move last 'count' elems to uninitialized storage
    AMC_TRY {
      std::move_backward(first, last - count, last);  // move remaining 'n - count' elems to initialized storage
    } AMC_CATCH_ALL {
      amc::destroy_n(last, count);
      AMC_RETHROW;
    }
  } else {
    // no overlap, we shift all elements to uninitialized memory
    amc::uninitialized_move_n(first, n, first + count);
  }
}

template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void shift_right(T* first, SizeType n, SizeType count) noexcept {
  (void)amc::uninitialized_relocate_n(first, n, first + count);
}

/// Undo a 'shift_right(first, n, count)' when copying the elements to insert to the 'count' slots starting at 'first'
/// throws, the copy having destroyed the elements it constructed in uninitialized memory.
/// For non trivially relocatable types, the shifted elements constructed past the old end ('first + n') are destroyed,
/// the elements before it keep valid but unspecified values (basic guarantee).
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void undo_shift_right(T* first, SizeType n, SizeType count) noexcept {
  amc::destroy_n(first + std::max(n, count), std::min(n, count));
}

/// For trivially relocatable types, the slots of the elements to insert only contain uninitialized memory: the shifted
/// elements are relocated back to their original location (strong guarantee).
template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void undo_shift_right(T* first, SizeType n, SizeType count) noexcept {
  (void)amc::uninitialized_relocate_n(first + count, n, first);
}

/// Fill 'count' 'v' values at memory starting at 'first', with first 'n' slots on initialized memory,
/// and next 'count - n' slots on uninitialized memory if there is overlap.
/// Initialized memory is filled first: if a copy throws, there is no element constructed in uninitialized memory.
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void fill_after_shift(T* first, SizeType n, SizeType count, const T& v) {
  if (n < count) {
    std::fill_n(first, n, v);
    std::uninitialized_fill_n(first + n, count - n, v);
  } else {
    std::fill_n(first, count, v);
  }
}

/// shift_right leaves only uninitialized memory for trivially relocatable type
template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void fill_after_shift(T* first, SizeType, SizeType count, const T& v) {
  std::uninitialized_fill_n(first, count, v);
}

/// Assigns the first 'd_n' of the 'count' elements starting at 'first' to the initialized memory starting at 'd_first',
/// and copies the next ones to the uninitialized memory following it. Unlike std::copy_n followed by
/// amc::uninitialized_copy_n, the input elements are iterated only once.
/// Requirements: 0 < d_n < count
template <class ForwardIt, class SizeType, class T>
inline void assign_then_construct_n(ForwardIt first, SizeType count, T* d_first, SizeType d_n) {
  *d_first++ = AsValueType<T>(*first);
  for (SizeType i = 1; i < d_n; ++i) {
    *d_first++ = AsValueType<T>(*++first);
  }
  amc::uninitialized_copy_n(++first, count - d_n, d_first);
}

/// copy from a range to available location divided in two parts: one on initialized memory, other one on raw memory
/// Requirements: d_n < count
template <class ForwardIt, class SizeType, class T,
          typename std::enable_if<!std::is_trivially_copyable<T>::value, bool>::type = true>
inline void assign_n(ForwardIt first, SizeType count, T* d_first, SizeType d_n) {
  assert(d_n < count);
  if (d_n > 0) {
    assign_then_construct_n(first, count, d_first, d_n);
  } else {
    amc::uninitialized_copy_n(first, count, d_first);
  }
}

template <class ForwardIt, class SizeType, class T,
          typename std::enable_if<std::is_trivially_copyable<T>::value, bool>::type = true>
inline void assign_n(ForwardIt first, SizeType count, T* d_first, SizeType) {
  amc::uninitialized_copy_n(first, count, d_first);
}

/// Copy 'count' elements starting at 'first' to 'pos' location
/// To be used in conjunction with 'shift_right'
/// Requirements: n > 0 ('shift_right' shifted elements)
template <class ForwardIt, class SizeType, class T,
          typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void copy_after_shift(ForwardIt first, SizeType n, SizeType count, T* pos) {
  assert(n > 0);
  if (n < count) {
    assign_then_construct_n(first, count, pos, n);
  } else {
    std::copy_n(first, count, pos);
  }
}

template <class ForwardIt, class SizeType, class T,
          typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void copy_after_shift(ForwardIt first, SizeType, SizeType count, T* pos) {
  amc::uninitialized_copy_n(first, count, pos);
}

/// Shift 'n' elements starting at 'first' one slot back to the left, and destroy the last one (moved from).
/// Requirements: n != 0 with one slot of initialized memory at first - 1
/// It undoes a 'shift_right(first - 1, n)' when inserting at 'first - 1' throws: the size of the vector does not
/// account for the last slot, so its element is destroyed even if a move throws, the other ones keeping valid but
/// unspecified values (basic guarantee).
/// (not declared noexcept(is_shift_nothrow<T>::value), as GCC warns about the rethrow when it is true)
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
void shift_left(T* first, SizeType n) {
  T* last = first + n - 1;
  AMC_TRY {
    std::move(first, last + 1, first - 1);
  } AMC_CATCH_ALL {
    amc::destroy_at(last);
    AMC_RETHROW;
  }
  amc::destroy_at(last);
}

template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
void shift_left(T* first, SizeType n) noexcept {
  (void)amc::uninitialized_relocate_n(first, n, first - 1);
}

/// Erase 'n' elements starting at 'first', shifting the next 'count' elements to memory starting at 'first'
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void erase_n(T* first, SizeType n, SizeType count) {
  amc::destroy_n(std::move(first + n, first + n + count, first), n);
}
template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void erase_n(T* first, SizeType n, SizeType count) {
  amc::destroy_n(first, n);
  (void)amc::uninitialized_relocate_n(first + n, count, first);
}

/// Assign 'v' to a memory starting at 'first', with 'n' slots on initialized memory, 'count - n'
/// slots on uninitialized memory. 'v' may be one of the 'n' elements.
/// Requirements: n < count
template <class T, class SizeType, typename std::enable_if<!std::is_trivially_copyable<T>::value, bool>::type = true>
inline void fill(T* first, SizeType n, SizeType count, const T& v) {
  // initialized memory first: if a copy throws, there is no element constructed in uninitialized memory to destroy
  std::fill_n(first, n, v);
  std::uninitialized_fill_n(first + n, count - n, v);
}

/// Trivially copyable types are filled by a single loop, as two would mispredict both lengths. Constructing an element
/// from itself is undefined: scalars are passed by value, and an element of another type stays in place.
template <class T, class SizeType, typename std::enable_if<std::is_scalar<T>::value, bool>::type = true>
inline void fill(T* first, SizeType, SizeType count, T v) {
  std::uninitialized_fill_n(first, count, v);
}

template <class T, class SizeType,
          typename std::enable_if<std::is_trivially_copyable<T>::value && !std::is_scalar<T>::value, bool>::type = true>
inline void fill(T* first, SizeType n, SizeType count, const T& v) {
  const T* pv = std::addressof(v);
  if (IsInRange(pv, first, n)) {
    const SizeType pos = static_cast<SizeType>(pv - first);
    std::uninitialized_fill_n(first, pos, v);
    first += pos + 1;
    count = static_cast<SizeType>(count - pos - 1);
  }
  std::uninitialized_fill_n(first, count, v);
}

template <class T, class SizeType1, class SizeType2>
void swap_deep(T* first1, SizeType1 count1, T* first2, SizeType2 count2) noexcept(is_swap_noexcept<T>::value) {
  // swap element by element in common (initialized) storage
  using SizeType = typename std::conditional<sizeof(SizeType1) < sizeof(SizeType2), SizeType2, SizeType1>::type;
  std::swap_ranges(first1, first1 + std::min(static_cast<SizeType>(count1), static_cast<SizeType>(count2)), first2);
  if (static_cast<SizeType>(count1) < static_cast<SizeType>(count2)) {
    // Move their next elements to our storage
    (void)amc::uninitialized_relocate_n(first2 + count1, count2 - count1, first1 + count1);
  } else {
    // Move our next elements to their storage
    (void)amc::uninitialized_relocate_n(first1 + count2, count1 - count2, first2 + count2);
  }
}

/// Tells whether two vectors of given capacities (and of potentially different size types) can exchange their dynamic
/// storages, which is possible only if each capacity (and thus size) fits in the size type of the other vector.
template <class SizeType1, class SizeType2>
inline bool CapacitiesFitEachOther(SizeType1 capacity1, SizeType2 capacity2) noexcept {
  return static_cast<std::uintmax_t>(capacity1) <= static_cast<std::uintmax_t>(std::numeric_limits<SizeType2>::max()) &&
         static_cast<std::uintmax_t>(capacity2) <= static_cast<std::uintmax_t>(std::numeric_limits<SizeType1>::max());
}

/// Swap of sizes (or capacities) of different size types, for vectors exchanging their dynamic storages.
/// Requirements: each value fits in the size type of the other one. Callers ensure it: swap2 only exchanges dynamic
/// storages whose capacities fit in the size type of each other.
template <class SizeType1, class SizeType2>
inline void swap_sizetype(SizeType1& lhs, SizeType2& rhs) noexcept {
  assert(CapacitiesFitEachOther(lhs, rhs));
  SizeType1 tmp = lhs;
  lhs = static_cast<SizeType1>(rhs);
  rhs = static_cast<SizeType2>(tmp);
}

template <class SizeType>
inline void swap_sizetype(SizeType& lhs, SizeType& rhs) noexcept {
  std::swap(lhs, rhs);
}

/// Move 'n' objects starting at 'first' to a range starting at 'd_first' containing already 'd_n' instantiated objects
template <class T, class SizeType, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void move_n(T* first, SizeType n, T* d_first, SizeType d_n) {
  std::move(first, first + std::min(n, d_n), d_first);
  if (d_n < n) {
    amc::uninitialized_move_n(first + d_n, n - d_n, d_first + d_n);
  } else {
    amc::destroy_n(d_first + n, d_n - n);
  }
  amc::destroy_n(first, n);
}

template <class T, class SizeType, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void move_n(T* first, SizeType n, T* d_first, SizeType d_n) {
  amc::destroy_n(d_first, d_n);
  (void)amc::uninitialized_relocate_n(first, n, d_first);
}

template <class T, class V, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void assign_after_shift(T* pos, V&& v) {
  *pos = std::forward<V>(v);
}
template <class T, class V, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void assign_after_shift(T* pos, V&& v) {
  amc::construct_at(pos, std::forward<V>(v));
}

/// Shifts the 'n' elements starting at 'pos' one slot to the right, then calls 'place(pos)' to put the new element in
/// the freed slot (with 'assign_after_shift' or 'relocate_after_shift'). If it throws, the elements are shifted back.
/// Requirements: n != 0
template <class T, class SizeType, class Place>
inline void shift_right_and_place(T* pos, SizeType n, Place place) {
  shift_right(pos, n);
  AMC_TRY {
    place(pos);
  } AMC_CATCH_ALL {
    shift_left(pos + 1, n);
    AMC_RETHROW;
  }
}

/// Insert an lvalue 'v' at 'pos', shifting the 'n' elements starting at 'pos' one slot to the right.
///
/// 'v' is allowed to be a reference to an element already stored in the vector: this is the case exercised by the
/// 'const_reference' overload of 'vector::insert' and the C++ Standard requires it to be well-defined, even when
/// the referenced element is located at or after 'pos' - i.e. among the elements that this function shifts.
/// Nothing in [vector.modifiers] forbids 'v' from aliasing the container for this overload, contrary to the range
/// and 'InputIt' overloads, which explicitly document that their arguments must not be iterators into '*this'.
///
/// 'shift_right' moves the elements of '[pos, pos + n)' one slot to the right, so if 'v' aliases one of them the
/// object it designates ends up one slot further, at 'std::addressof(v) + 1'. We therefore detect this situation
/// *before* shifting and bind our source reference accordingly; reading it back *after* the shift then yields the
/// intended value. Only a copy is performed, leaving the (shifted) source element untouched, exactly as mandated.
template <class T, class SizeType>
inline void insert_n(T* pos, SizeType n, const T& v) {
  if (n == 0) {
    amc::construct_at(pos, v);
  } else {
    // If 'v' aliases one of the elements about to be shifted, 'shift_right' relocates it one slot to the right.
    // Bind the source to its post-shift location so the correct value is read once the shift has been performed.
    const T* pv = std::addressof(v);
    const T& src = IsInRange(pv, pos, n) ? *(pv + 1) : v;
    shift_right_and_place(pos, n, [&src](T* p) { assign_after_shift(p, src); });
  }
}

/// Insert an rvalue 'v' at 'pos', shifting the 'n' elements starting at 'pos' one slot to the right.
///
/// This overload is selected by the 'T&&' overload of 'vector::insert'. As permitted by [res.on.arguments], an
/// rvalue argument is treated as a temporary: 'v' is assumed *not* to alias the vector, so - unlike the 'const T&'
/// overload above - no aliasing check is performed and the element is moved into place.
template <class T, class SizeType>
inline void insert_n(T* pos, SizeType n, T&& v) {
  if (n == 0) {
    amc::construct_at(pos, std::move(v));
  } else {
    shift_right_and_place(pos, n, [&v](T* p) { assign_after_shift(p, std::move(v)); });
  }
}

template <class T, typename std::enable_if<!amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void relocate_after_shift(T* e, T* dest) {
  *dest = std::move(*e);
  amc::destroy_at(e);
}
template <class T, typename std::enable_if<amc::is_trivially_relocatable<T>::value, bool>::type = true>
inline void relocate_after_shift(T* e, T* dest) {
  amc::relocate_at(e, dest);
}

template <class T>
class ElemStorage {
 public:
  T* ptr() noexcept { return reinterpret_cast<T*>(this); }

  const T* ptr() const noexcept { return reinterpret_cast<const T*>(this); }

 private:
  alignas(T) std::uint8_t _el[sizeof(T)];
};

/// Element constructed outside of the vector, to be relocated into it afterwards.
/// It is destroyed at the end of its scope, unless 'release' has been called after a successful relocation.
/// Relocation functions provide this guarantee: if they throw, the element has not been relocated (and is still alive).
template <class T>
class TemporaryElem {
 public:
  template <class... Args>
  explicit TemporaryElem(Args&&... args) {
    amc::construct_at(_storage.ptr(), std::forward<Args>(args)...);
  }

  TemporaryElem(const TemporaryElem&) = delete;
  TemporaryElem(TemporaryElem&& other) noexcept = delete;
  TemporaryElem& operator=(const TemporaryElem&) = delete;
  TemporaryElem& operator=(TemporaryElem&&) noexcept = delete;

  ~TemporaryElem() {
    if (_owned) {
      amc::destroy_at(_storage.ptr());
    }
  }

  T* ptr() noexcept { return _storage.ptr(); }

  void release() noexcept { _owned = false; }

 private:
  ElemStorage<T> _storage;
  bool _owned = true;
};

/// Relocate the element 'e', constructed outside of the vector, at 'pos', shifting the 'n' elements starting at 'pos'
/// one slot to the right.
template <class T, class SizeType>
inline void relocate_insert_n(T* pos, SizeType n, T* e) {
  if (n == 0) {
    amc::relocate_at(e, pos);
  } else {
    shift_right_and_place(pos, n, [e](T* p) { relocate_after_shift(e, p); });
  }
}

/// Construct at 'pos' the T from 'args' parameters, shifting 'n' elements starting at 'pos' to the right.
///
/// 'args' may reference, directly or indirectly, an element of the vector, including one of those about to be shifted
/// (the C++ Standard requires 'emplace' to support it, see LWG 2164). Therefore, like standard library
/// implementations, the new element is constructed in a temporary storage before shifting any element.
template <class T, class SizeType, class... Args>
inline void emplace_n(T* pos, SizeType n, Args&&... args) {
  if (n == 0) {
    amc::construct_at(pos, std::forward<Args>(args)...);
  } else {
    TemporaryElem<T> e(std::forward<Args>(args)...);
    relocate_insert_n(pos, n, e.ptr());
    e.release();
  }
}

/// Number of elements of 'ElemSize' bytes fitting in 'NbBytes' bytes, at least 1.
/// Template parameters, as GCC warns that 'sizeof(pointer) / sizeof(T)' does not compute the number of elements of an
/// array (-Wsizeof-pointer-div).
template <std::size_t NbBytes, std::size_t ElemSize>
struct NbSlots : std::integral_constant<std::size_t, (ElemSize < NbBytes ? NbBytes / ElemSize : 1U)> {};

/// This class represents a merge of a pointer and some inline storage elements.
/// Thanks to this optimization, SmallVector behaves like a string type with SSO
/// Example : for a system with pointer size of 8 bytes, sizeof(SmallVector<char, 8>) == sizeof(vector<char>) because 8
/// chars can be stored in a pointer.
template <class T>
class ElemWithPtrStorage {
 public:
  using pointer = T*;
  using const_pointer = const T*;

  static constexpr std::size_t kNbSlots = NbSlots<sizeof(pointer), sizeof(T)>::value;

  // Get a pointer to its underlying storage
  pointer ptr() noexcept { return reinterpret_cast<pointer>(this); }
  const_pointer ptr() const noexcept { return reinterpret_cast<const_pointer>(this); }

  void setDyn(pointer p) noexcept { std::memcpy(std::addressof(_el), std::addressof(p), sizeof(pointer)); }

  // Return the pointer stored in the first bytes of this object to the dynamic storage.
  pointer dyn() const noexcept {
    pointer p;
    std::memcpy(std::addressof(p), std::addressof(_el), sizeof(pointer));
    return p;
  }

 private:
  // Use aligned storage able to store at least one pointer or a T, with alignment of T as next inline elements will be
  // appended to this one.
  static constexpr auto kTAlign = std::alignment_of<T>::value;
  static constexpr auto kPtrAlign = std::alignment_of<T*>::value;

#ifdef AMC_CXX14
  // std::max is constexpr from C++14
  alignas(std::max(kTAlign, kPtrAlign)) std::uint8_t _el[std::max(sizeof(T), sizeof(T*))];
#else
  alignas(kPtrAlign < kTAlign ? kTAlign : kPtrAlign) std::uint8_t _el[sizeof(T*) < sizeof(T) ? sizeof(T) : sizeof(T*)];
#endif
};

template <class T>
void SwapDynStorage(ElemWithPtrStorage<T>& lhs, ElemWithPtrStorage<T>& rhs) {
  T* pTemp = lhs.dyn();
  lhs.setDyn(rhs.dyn());
  rhs.setDyn(pTemp);
}

template <class T>
void SwapDynStorage(ElemWithPtrStorage<T>& lhs, T*& rhs) {
  T* pTemp = lhs.dyn();
  lhs.setDyn(rhs);
  rhs = pTemp;
}
template <class T>
void SwapDynStorage(T*& lhs, ElemWithPtrStorage<T>& rhs) {
  T* pTemp = lhs;
  lhs = rhs.dyn();
  rhs.setDyn(pTemp);
}
template <class T>
void SwapDynStorage(T*& lhs, T*& rhs) {
  std::swap(lhs, rhs);
}

struct EmptyAlloc {};

#ifndef AMC_CXX17
template <class Alloc>
using alloc_is_always_equal_t = typename Alloc::is_always_equal;
#endif

/// Allocator traits used by the vectors, also defined for the EmptyAlloc of FixedCapacityVector (which never
/// allocates). Operations depending on the equality of the allocators are dispatched at compile time on
/// 'is_always_equal', so that the containers of always equal allocators (the most common ones) do not instantiate the
/// code for unequal ones.
template <class Alloc>
struct AllocTraits {
#ifdef AMC_CXX17
  using is_always_equal = typename std::allocator_traits<Alloc>::is_always_equal;
#else
  // std::allocator_traits<Alloc>::is_always_equal is only standard from C++17
  using is_always_equal = detected_or_t<typename std::is_empty<Alloc>::type, alloc_is_always_equal_t, Alloc>;
#endif
  using propagate_on_copy_assignment = typename std::allocator_traits<Alloc>::propagate_on_container_copy_assignment;
  using propagate_on_move_assignment = typename std::allocator_traits<Alloc>::propagate_on_container_move_assignment;
  using propagate_on_swap = typename std::allocator_traits<Alloc>::propagate_on_container_swap;

  static Alloc SelectOnCopy(const Alloc& alloc) {
    return std::allocator_traits<Alloc>::select_on_container_copy_construction(alloc);
  }

  /// Tells whether the memory allocated by one of the allocators can be deallocated by the other one.
  static bool Equal(const Alloc& lhs, const Alloc& rhs) noexcept { return Equal(lhs, rhs, is_always_equal()); }

 private:
  static bool Equal(const Alloc&, const Alloc&, std::true_type) noexcept { return true; }
  static bool Equal(const Alloc& lhs, const Alloc& rhs, std::false_type) noexcept { return lhs == rhs; }
};

template <>
struct AllocTraits<EmptyAlloc> {
  using is_always_equal = std::true_type;
  using propagate_on_copy_assignment = std::false_type;
  using propagate_on_move_assignment = std::false_type;
  using propagate_on_swap = std::false_type;

  static EmptyAlloc SelectOnCopy(const EmptyAlloc&) noexcept { return EmptyAlloc(); }
};

/// Tells whether two vectors may exchange their dynamic storages, as far as their allocators are concerned: they need
/// to be of the same type and equal.
template <class Alloc, class OAlloc>
inline bool AllocatorsAreEqual(const Alloc&, const OAlloc&) noexcept {
  return false;
}

template <class Alloc>
inline bool AllocatorsAreEqual(const Alloc& lhs, const Alloc& rhs) noexcept {
  return AllocTraits<Alloc>::Equal(lhs, rhs);
}

/// Maximum capacity of a vector: its size type and its allocator (whose number of bytes to allocate must fit in a
/// size_t) both limit it.
template <class SizeType, class Alloc>
inline std::uintmax_t MaxCapacity(const Alloc& alloc) noexcept {
  return std::min(static_cast<std::uintmax_t>(std::numeric_limits<SizeType>::max()),
                  static_cast<std::uintmax_t>(std::allocator_traits<Alloc>::max_size(alloc)));
}

/// The size and capacity of a FixedCapacityVector are stored as 'StoredSizeType', which may be smaller than its public
/// 'SizeType' (see StaticGrowingPolicy): they never exceed its capacity.
template <class T, class SizeType, class StoredSizeType>
class StaticVectorBase {
 public:
  using iterator = T*;
  using const_iterator = const T*;
  using allocator_type = EmptyAlloc;

  allocator_type get_allocator() const noexcept { return allocator_type(); }

  /// FixedCapacityVector is trivially relocatable if T is
  using trivially_relocatable = typename is_trivially_relocatable<T>::type;

  iterator begin() noexcept { return _firstEl.ptr(); }
  const_iterator begin() const noexcept { return _firstEl.ptr(); }
  const_iterator cbegin() const noexcept { return begin(); }

  SizeType size() const noexcept { return static_cast<SizeType>(_size); }
  SizeType capacity() const noexcept { return static_cast<SizeType>(_capa); }

 protected:
  // the inline storage holds no element (see the AddressSanitizer annotations)
  explicit StaticVectorBase(SizeType inplaceCapa) noexcept : _capa(static_cast<StoredSizeType>(inplaceCapa)), _size(0) {
    AMC_ASAN_ANNOTATE(PoisonSlots(begin(), _capa));
  }

  StaticVectorBase(SizeType inplaceCapa, const EmptyAlloc&) noexcept
      : _capa(static_cast<StoredSizeType>(inplaceCapa)), _size(0) {
    AMC_ASAN_ANNOTATE(PoisonSlots(begin(), _capa));
  }

  void swap_impl(StaticVectorBase& o) noexcept(is_swap_noexcept<T>::value) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> oAnnotation(o));
    AMC_ASAN_ANNOTATE(annotation.prepare(std::max(_size, o._size)));
    AMC_ASAN_ANNOTATE(oAnnotation.prepare(std::max(_size, o._size)));
    swap_deep(begin(), _size, o.begin(), o._size);
    std::swap(_size, o._size);
  }

  void move_construct(StaticVectorBase&& o, SizeType) noexcept(is_move_construct_nothrow<T>::value) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> oAnnotation(o));
    AMC_ASAN_ANNOTATE(annotation.prepare(o._size));
    AMC_ASAN_ANNOTATE(oAnnotation.prepare(o._size));
    amc::uninitialized_relocate_n(o.begin(), o._size, begin());
    _size = amc::exchange(o._size, StoredSizeType{0});
  }

  void move_assign(StaticVectorBase&& o, SizeType) noexcept(is_shift_nothrow<T>::value) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> oAnnotation(o));
    AMC_ASAN_ANNOTATE(annotation.prepare(o._size));
    AMC_ASAN_ANNOTATE(oAnnotation.prepare(o._size));
    move_n(o.begin(), o._size, begin(), _size);
    _size = amc::exchange(o._size, StoredSizeType{0});
  }

  void shrink_impl(SizeType) noexcept {}

  bool isFull() const noexcept { return _capa <= _size; }

  void incrSize() noexcept { ++_size; }
  void decrSize() noexcept { --_size; }
  void setSize(SizeType s) noexcept { _size = static_cast<StoredSizeType>(s); }

  /// Constructs a new element at the end from 'args' and increments the size, the vector not being full.
  /// The size is read before the construction and written after it: the compiler would otherwise reload it after the
  /// construction, as the new element may alias it (an element type of chars, or of integers of the type of SizeType).
  template <class... Args>
  T* constructBack(Args&&... args) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(_size) + 1U));
    const StoredSizeType size = _size;
    T* endIt = begin() + size;
    amc::construct_at(endIt, std::forward<Args>(args)...);
    _size = static_cast<StoredSizeType>(size + 1);
    return endIt;
  }

#ifdef AMC_ASAN_ANNOTATIONS
  /// Unpoisons the inline storage before the destruction (see the AddressSanitizer annotations).
  void unpoisonForDestruction() noexcept { UnpoisonSlots(begin(), _capa); }

  /// Re-establishes the annotations of the inline storage after a move of the bytes of the vector (see
  /// memory_details::AsanReannotate), and of its elements.
  void reannotate(SizeType) const noexcept {
    PoisonSlots(begin() + _size, _capa - _size);
    memory_details::ReannotateObjects(begin(), _size);
  }
#endif

 private:
  // Capacity is added as member of the object to decrease code generation.
  // It's usually not a concern as StoredSizeType is small for FixedCapacityVector (upper bound is known at compile
  // time).
  const StoredSizeType _capa;
  StoredSizeType _size;
  ElemStorage<T> _firstEl;  // Inplace elements will be appended to this first one, do not add fields in between
};

template <class, class, class>
class SmallVectorBase;

/// Specialization for SmallVectors without some inline elements (like std::vector)
template <class T, class Alloc, class SizeType>
class StdVectorBase : private Alloc {
 public:
  using iterator = T*;
  using const_iterator = const T*;
  using allocator_type = Alloc;

  allocator_type get_allocator() const noexcept { return *this; }

  /// vector is trivially relocatable if its allocator is (its elements are never stored inline)
  using trivially_relocatable = typename is_trivially_relocatable<Alloc>::type;

  iterator begin() noexcept { return _storage; }
  const_iterator begin() const noexcept { return _storage; }
  const_iterator cbegin() const noexcept { return _storage; }

  SizeType size() const noexcept { return _size; }
  SizeType capacity() const noexcept { return _capa; }

  ~StdVectorBase() {
    if (_storage) {
      freeStorage();
    }
  }

 protected:
  explicit StdVectorBase(SizeType) noexcept {}

  StdVectorBase(SizeType, const Alloc& alloc) noexcept : Alloc(alloc) {}

  void swap_impl(StdVectorBase& o) noexcept {
    std::swap(_storage, o._storage);
    std::swap(_capa, o._capa);
    std::swap(_size, o._size);
  }

  void move_construct(StdVectorBase&& o, SizeType) noexcept {
    _storage = amc::exchange(o._storage, nullptr);
    _capa = amc::exchange(o._capa, SizeType{0});
    _size = amc::exchange(o._size, SizeType{0});
  }

  /// 'o' is emptied before our previous elements are destroyed, as it may be owned by one of them (like in
  /// 'node.children = std::move(node.children[0].children)', which std::vector supports in libstdc++).
  void move_assign(StdVectorBase&& o, SizeType inplaceCapa) noexcept {
    T* oldStorage = _storage;
    const SizeType oldSize = _size;
    const SizeType oldCapa = _capa;

    move_construct(std::move(o), inplaceCapa);  // steals the storage of 'o' and leaves it empty

    if (oldStorage != nullptr) {
      amc::destroy_n(oldStorage, oldSize);
      AMC_ASAN_ANNOTATE(UnpoisonSlots(oldStorage, oldCapa));  // see the AddressSanitizer annotations
      this->deallocate(oldStorage, static_cast<std::size_t>(oldCapa));
    }
  }

  void grow(std::uintmax_t minSize, bool exact = false);

  template <class Construct>
  void assignInNewStorage(std::uintmax_t n, Construct construct);

  template <class Construct>
  T* growInsert(SizeType pos, std::uintmax_t newSize, Construct construct);

  void shrink_impl(SizeType) {
    if (_size != _capa) {
      shrink();
    }
  }

  void setAllocator(const Alloc& alloc) noexcept { static_cast<Alloc&>(*this) = alloc; }
  void swapAllocator(StdVectorBase& o) noexcept {
    using std::swap;
    swap(static_cast<Alloc&>(*this), static_cast<Alloc&>(o));
  }

  template <class, class, class>
  friend class SmallVectorBase;

  template <class, class, class>
  friend class StdVectorBase;

  /// Tells whether swap2 can give our dynamic storage to a vector of inline capacity 'inplaceCapa': a vector without
  /// inline elements takes any (even none), a SmallVector only one larger than its inline capacity (see
  /// SmallVectorBase::move_assign).
  bool canGiveDynStorage(std::uintmax_t inplaceCapa) const noexcept {
    return inplaceCapa == 0U || inplaceCapa < static_cast<std::uintmax_t>(_capa);
  }

  template <class VectorType>
  void swapDynStorage(VectorType& o) noexcept {
    SwapDynStorage(_storage, o._storage);
  }

  /// Same as 'size() == capacity()', but an equality lets the compiler replace the capacity by the size in 'grow':
  /// Clang then updates the next capacity at each element of a loop of 'emplace_back' (11 % slower).
  bool isFull() const noexcept { return _capa <= _size; }

  void incrSize() noexcept { ++_size; }
  void decrSize() noexcept { --_size; }
  SizeType& msize() noexcept { return _size; }
  SizeType& mcapacity() noexcept { return _capa; }
  void setSize(SizeType s) noexcept { _size = s; }

  /// Constructs a new element at the end from 'args' and increments the size, the vector not being full (see
  /// StaticVectorBase::constructBack).
  template <class... Args>
  T* constructBack(Args&&... args) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StdVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(_size) + 1U));
    const SizeType size = _size;
    T* endIt = _storage + size;
    amc::construct_at(endIt, std::forward<Args>(args)...);
    _size = static_cast<SizeType>(size + 1);
    return endIt;
  }

  iterator dynStorage() const noexcept { return _storage; }

#ifdef AMC_ASAN_ANNOTATIONS
  /// Nothing inline to unpoison before the destruction, or to annotate again after a move of the bytes of the vector
  /// (see the AddressSanitizer annotations).
  void unpoisonForDestruction() noexcept {}
  void reannotate(SizeType) const noexcept {}
#endif

 private:
  void shrink();
  void freeStorage() noexcept;

  SizeType _capa = 0;
  SizeType _size = 0;
  T* _storage = nullptr;
};

template <class T, class Alloc, class SizeType>
class SmallVectorBase : private Alloc {
 private:
  void destroyFreeStorage() noexcept {
    if (isSmall()) {
      amc::destroy_n(_storage.ptr(), _capa);
    } else {
      amc::destroy_n(_storage.dyn(), _size);
      freeStorage();
    }
  }

 public:
  using iterator = T*;
  using const_iterator = const T*;
  using allocator_type = Alloc;

  allocator_type get_allocator() const noexcept { return *this; }

  /// SmallVector is trivially relocatable if T and its allocator are
  using trivially_relocatable =
      std::integral_constant<bool, is_trivially_relocatable<T>::value && is_trivially_relocatable<Alloc>::value>;

  iterator begin() noexcept { return isSmall() ? _storage.ptr() : _storage.dyn(); }
  const_iterator begin() const noexcept { return isSmall() ? _storage.ptr() : _storage.dyn(); }
  const_iterator cbegin() const noexcept { return begin(); }

  SizeType size() const noexcept { return isSmall() ? _capa : _size; }
  SizeType capacity() const noexcept { return isSmall() ? static_cast<SizeType>(_size - 1) : _capa; }

  ~SmallVectorBase() {
    if (!isSmall()) {
      freeStorage();
    }
    AMC_ASAN_ANNOTATE(unpoisonInlineStorage());
  }

 protected:
  /// Optim: To know if the SmallVector is small, we need one additional bool.
  /// The idea here, instead of storing an additional bool is to use a normally 'invalid' configuration of the two
  /// size and capacity values for small states: the capacity member holds the size, and the size member the inline
  /// capacity plus one, which is larger than any size of a small vector (see SmallSizeMember).
  /// This way, we are able to detect if the SmallVector is small or not comparing the two, as a large vector never has
  /// a size larger than its capacity. Its size member being constant, a small vector only updates its capacity member
  /// when its size changes, even when it becomes full.
  /// The inline capacity plus one fits in SizeType: a SmallVector of the maximum inline capacity could not grow (it
  /// could be transformed into a FixedCapacityVector, or, if larger size is needed, SizeType could be upgraded to a
  /// larger type). This invalid configuration is caught in a static_assert in SmallVector class.
  /// Invariant: a large SmallVector has a capacity larger than its inline capacity. It grows from the inline capacity,
  /// shrink_to_fit comes back to the small state if the elements fit inline, and dynamic storages taken from other
  /// vectors (move construction from a vector, swap2) are larger than the inline capacity too.
  /// The inline storage holds no element (see the AddressSanitizer annotations).
  explicit SmallVectorBase(SizeType inplaceCapa) noexcept : _capa(0), _size(SmallSizeMember(inplaceCapa)) {
    AMC_ASAN_ANNOTATE(poisonInline(inplaceCapa));
  }

  SmallVectorBase(SizeType inplaceCapa, const Alloc& alloc) noexcept
      : Alloc(alloc), _capa(0), _size(SmallSizeMember(inplaceCapa)) {
    AMC_ASAN_ANNOTATE(poisonInline(inplaceCapa));
  }

  /// Size member of a small vector of inline capacity 'inplaceCapa' (see above).
  static SizeType SmallSizeMember(SizeType inplaceCapa) noexcept { return static_cast<SizeType>(inplaceCapa + 1); }

  bool isSmall() const noexcept { return _capa < _size; }

  /// swap_impl is called by public method 'swap' for same SmallVector (same number of inplace elements).
  /// No need to check / adjust capacity for small states then (no throw guaranteed).
  void swap_impl(SmallVectorBase& o) noexcept(is_swap_noexcept<T>::value) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> oAnnotation(o));
    if (isSmall()) {
      if (o.isSmall()) {
        AMC_ASAN_ANNOTATE(annotation.prepare(std::max(_capa, o._capa)));
        AMC_ASAN_ANNOTATE(oAnnotation.prepare(std::max(_capa, o._capa)));
        swap_deep(_storage.ptr(), _capa, o._storage.ptr(), o._capa);
      } else {
        SwapDynamicBuffer(o, *this);
      }
    } else {
      if (o.isSmall()) {
        SwapDynamicBuffer(*this, o);
      } else {
        SwapDynStorage(_storage, o._storage);
      }
    }
    std::swap(_capa, o._capa);
    std::swap(_size, o._size);
  }

  void move_construct(SmallVectorBase&& o, SizeType inplaceCapa) noexcept(is_move_construct_nothrow<T>::value) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> oAnnotation(o));
    if (o.isSmall()) {
      AMC_ASAN_ANNOTATE(annotation.prepare(o._capa));
      AMC_ASAN_ANNOTATE(oAnnotation.prepare(o._capa));
      amc::uninitialized_relocate_n(o._storage.ptr(), o._capa, _storage.ptr());
    } else {
      AMC_ASAN_ANNOTATE(annotateLargeInline(inplaceCapa));
      _storage.setDyn(o._storage.dyn());
      AMC_ASAN_ANNOTATE(o.poisonInline(inplaceCapa));  // 'o' becomes small and empty
    }
    _capa = amc::exchange(o._capa, SizeType{0});
    _size = amc::exchange(o._size, SmallSizeMember(inplaceCapa));
  }

  void move_construct(StdVectorBase<T, Alloc, SizeType>&& o,
                      SizeType inplaceCapa) noexcept(is_move_construct_nothrow<T>::value) {
    if (inplaceCapa < o._capa) {
      // Steal the dynamic buffer, larger than the inline storage, to make move construct faster
      AMC_ASAN_ANNOTATE(annotateLargeInline(inplaceCapa));
      _storage.setDyn(amc::exchange(o._storage, nullptr));
      _capa = amc::exchange(o._capa, SizeType{0});
      _size = amc::exchange(o._size, SizeType{0});
    } else if (o._capa != 0) {
      // A large SmallVector has a capacity larger than the inline one: relocate the elements of 'o' inline instead.
      // If a move throws, 'o' keeps all its elements (the moved ones in a moved-from state) and we stay small and
      // empty.
      AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> annotation(*this));
      AMC_ASAN_ANNOTATE(annotation.prepare(o._size));
      (void)amc::uninitialized_relocate_n(o._storage, o._size, _storage.ptr());
      setSize(o._size);
      o._size = 0;
      o.freeStorage();
      o._storage = nullptr;
      o._capa = 0;
    }
  }

  /// When 'o' is large, it is emptied before our previous elements are destroyed, as it may be owned by one of them
  /// (see StdVectorBase::move_assign). When it is small, its elements are moved one by one into ours: it must not be.
  void move_assign(SmallVectorBase&& o, SizeType inplaceCapa) noexcept(is_shift_nothrow<T>::value) {
    if (o.isSmall()) {
      // No need to check 'this' capacity. If 'this' is small, then 'this' capacity is larger than or equal to 'o's.
      // If 'this' is large, then 'this' capacity is larger by design.
      // Indeed, capacity cannot shrink, except for shrink_to_fit which resets to small state if possible.
      // Besides, if 'this' is large, let's not shrink to small size and keep our dynamic memory for now.
      // To sum-up, in this context, we do not touch our capacity, only move and relocates o's elements
      // (move construction from a vector and swap2 only take dynamic storages larger than the inline capacity too)
      assert(isSmall() || inplaceCapa < _capa);
      AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> annotation(*this));
      AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> oAnnotation(o));
      AMC_ASAN_ANNOTATE(annotation.prepare(o._capa));
      AMC_ASAN_ANNOTATE(oAnnotation.prepare(o._capa));
      move_n(o._storage.ptr(), o._capa, begin(), size());
      setSize(o._capa);
      o.setSize(0);
    } else {
      T* dynStorage = o._storage.dyn();
      const SizeType capa = amc::exchange(o._capa, SizeType{0});
      const SizeType size = amc::exchange(o._size, SmallSizeMember(inplaceCapa));
      AMC_ASAN_ANNOTATE(o.poisonInline(inplaceCapa));  // 'o' is small and empty, and may be destroyed below
      destroyFreeStorage();
      // set last: our inline elements share their first bytes with the pointer to the dynamic storage
      AMC_ASAN_ANNOTATE(annotateLargeInline(inplaceCapa));
      _storage.setDyn(dynStorage);
      _capa = capa;
      _size = size;
    }
  }

  void grow(std::uintmax_t minSize, bool exact = false);

  template <class Construct>
  void assignInNewStorage(std::uintmax_t n, Construct construct);

  template <class Construct>
  T* growInsert(SizeType pos, std::uintmax_t newSize, Construct construct);

  void shrink_impl(SizeType inplaceCapa) {
    if (!isSmall()) {
      if (_size <= inplaceCapa) {
        resetToSmall(inplaceCapa);
      } else if (_size != _capa) {
        shrink();
      }
    }
  }

  void setAllocator(const Alloc& alloc) noexcept { static_cast<Alloc&>(*this) = alloc; }
  void swapAllocator(SmallVectorBase& o) noexcept {
    using std::swap;
    swap(static_cast<Alloc&>(*this), static_cast<Alloc&>(o));
  }

  template <class, class, class>
  friend class SmallVectorBase;

  template <class, class, class>
  friend class StdVectorBase;

  /// Tells whether swap2 can give our dynamic storage to a vector of inline capacity 'inplaceCapa': we need to be
  /// large, and a SmallVector only takes a dynamic storage larger than its inline capacity (see move_assign).
  bool canGiveDynStorage(std::uintmax_t inplaceCapa) const noexcept {
    return !isSmall() && inplaceCapa < static_cast<std::uintmax_t>(_capa);
  }

  template <class VectorType>
  void swapDynStorage(VectorType& o) noexcept {
    SwapDynStorage(_storage, o._storage);
  }

  /// Same as 'size() == capacity()', written with the members for both compilers to merge its comparisons with the ones
  /// of the modifiers on the state (Clang does not simplify 'size() == capacity()').
  bool isFull() const noexcept { return isSmall() ? static_cast<SizeType>(_capa + 1) == _size : _size == _capa; }

  void incrSize() noexcept {
    if (isSmall()) {
      (void)++_capa;
    } else {
      (void)++_size;
    }
  }
  void decrSize() noexcept {
    if (isSmall()) {
      (void)--_capa;
    } else {
      (void)--_size;
    }
  }
  void setSize(SizeType s) noexcept {
    if (isSmall()) {
      _capa = s;
    } else {
      _size = s;
    }
  }

  /// Constructs a new element at the end from 'args' and increments the size, the vector not being full (see
  /// StaticVectorBase::constructBack).
  template <class... Args>
  T* constructBack(Args&&... args) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, SmallVectorBase> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(size()) + 1U));
    // The members are read as two scalars: copied together in a struct, Clang loads them as a single 64 bits value,
    // which cannot be forwarded from the two 32 bits stores of the previous call in a loop (2 to 3 times slower).
    const SizeType capa = _capa;
    const SizeType size = _size;
    const bool smallState = capa < size;
    T* endIt = smallState ? _storage.ptr() + capa : _storage.dyn() + size;
    amc::construct_at(endIt, std::forward<Args>(args)...);
    if (smallState) {
      _capa = static_cast<SizeType>(capa + 1);
    } else {
      _size = static_cast<SizeType>(size + 1);
    }
    return endIt;
  }

  /// Access to 'real' size and capacity member references. No need to check for small state here, these methods are
  /// only called for large state vectors.
  SizeType& msize() noexcept {
    assert(!isSmall());
    return _size;
  }
  SizeType& mcapacity() noexcept { return _capa; }

  iterator dynStorage() const noexcept { return _storage.dyn(); }

#ifdef AMC_ASAN_ANNOTATIONS
  /// The inline storage is unpoisoned by the destructor of SmallVectorBase (see the AddressSanitizer annotations).
  void unpoisonForDestruction() noexcept {}

  // AddressSanitizer annotations of the inline storage, of 'inplaceCapa' elements (see PoisonSlots)

  /// The small state without element: the whole inline storage is poisoned.
  void poisonInline(SizeType inplaceCapa) noexcept { PoisonSlots(_storage.ptr(), inplaceCapa); }

  /// The large state, whose inline storage holds no element: only the pointer to the dynamic storage is accessible.
  void annotateLargeInline(SizeType inplaceCapa) const noexcept {
    PoisonSlots(_storage.ptr(), inplaceCapa);
    memory_details::UnpoisonBytes(_storage.ptr(), sizeof(T*));
  }

  /// Re-establishes the annotations of the inline storage after a move of the bytes of the vector (see
  /// memory_details::AsanReannotate), and of its inline elements.
  void reannotate(SizeType inplaceCapa) const noexcept {
    if (isSmall()) {
      PoisonSlots(_storage.ptr() + _capa, inplaceCapa - _capa);
      memory_details::ReannotateObjects(_storage.ptr(), _capa);
    } else {
      annotateLargeInline(inplaceCapa);
    }
  }

  /// Before the destruction: the bytes of '_storage', the first inline elements (the next ones are unpoisoned by the
  /// destructor of VectorWithInplaceStorage).
  void unpoisonInlineStorage() noexcept { memory_details::UnpoisonBytes(std::addressof(_storage), sizeof(_storage)); }
#endif

 private:
  /// The inline elements of 'vSmall' are relocated to the inline storage of 'vDynBuf', which shares its first bytes
  /// with the pointer to its dynamic storage: if a move throws, this pointer is restored. With the annotations, the
  /// inline storage of 'vDynBuf' is unpoisoned for the relocation, and its slots without element poisoned after it,
  /// while 'vSmall' takes the inline annotations of the large state.
  /// (not declared noexcept(is_swap_noexcept<T>::value), as GCC warns about the rethrow when it is true)
  static void SwapDynamicBuffer(SmallVectorBase& vDynBuf, SmallVectorBase& vSmall) {
    T* oDynStorage = vDynBuf._storage.dyn();
    AMC_ASAN_ANNOTATE(const SizeType inplaceCapa = vSmall.capacity());
    AMC_ASAN_ANNOTATE(UnpoisonSlots(vDynBuf._storage.ptr(), inplaceCapa));
    AMC_TRY {
      (void)amc::uninitialized_relocate_n(vSmall._storage.ptr(), vSmall._capa, vDynBuf._storage.ptr());
    } AMC_CATCH_ALL {
      vDynBuf._storage.setDyn(oDynStorage);
      AMC_ASAN_ANNOTATE(vDynBuf.annotateLargeInline(inplaceCapa));
      AMC_RETHROW;
    }
    AMC_ASAN_ANNOTATE(PoisonSlots(vDynBuf._storage.ptr() + vSmall._capa, inplaceCapa - vSmall._capa));
    AMC_ASAN_ANNOTATE(vSmall.annotateLargeInline(inplaceCapa));
    vSmall._storage.setDyn(oDynStorage);
  }

  void shrink();
  void resetToSmall(SizeType);
  void freeStorage() noexcept;

  SizeType _capa, _size;
  ElemWithPtrStorage<T> _storage;
};

/// swap2 of vectors which do not exchange their dynamic storages ('lhs' and 'rhs' may be any vectors): swaps all the
/// elements, after having grown each vector to the size of the other one (which throws if it does not fit in its size
/// type, or in the capacity of a FixedCapacityVector). Then swaps the sizes with setSize, which keeps the encoding of
/// the small state of SmallVector.
/// The capacities are adjusted with uintmax_t values, as the size types of both vectors may differ (public method
/// reserve takes a size_type).
template <class V1, class V2>
void swap2_deep(V1& lhs, V2& rhs) {
  using SizeType1 = typename V1::size_type;
  using SizeType2 = typename V2::size_type;
  lhs.adjustCapacity(rhs.size());
  rhs.adjustCapacity(lhs.size());
  const SizeType1 size1 = lhs.size();
  const SizeType2 size2 = rhs.size();
  assert(CapacitiesFitEachOther(size1, size2));
  AMC_ASAN_ANNOTATE(using T = typename std::remove_reference<decltype(*lhs.begin())>::type);
  AMC_ASAN_ANNOTATE(SizeAnnotation<T, V1> lAnnotation(lhs));
  AMC_ASAN_ANNOTATE(SizeAnnotation<T, V2> rAnnotation(rhs));
  AMC_ASAN_ANNOTATE(lAnnotation.prepare(std::max<std::uintmax_t>(size1, size2)));
  AMC_ASAN_ANNOTATE(rAnnotation.prepare(std::max<std::uintmax_t>(size1, size2)));
  swap_deep(lhs.begin(), size1, rhs.begin(), size2);
  lhs.setSize(static_cast<SizeType1>(size2));
  rhs.setSize(static_cast<SizeType2>(size1));
}

/// 'StaticPolicy' is a StaticGrowingPolicy: the growing policy of the FixedCapacityVector, and its stored size type.
/// No member is named after the growing policy: MSVC (without /permissive-) looks up the names of the derived classes
/// in their dependent bases, where it would hide their 'GrowingPolicy' template parameter.
template <class T, class SizeType, class StaticPolicy>
class StaticVector : public StaticVectorBase<T, SizeType, typename StaticPolicy::StoredSizeType> {
 public:
  using reference = T&;
  using iterator = T*;
  using pointer = T*;
  using const_iterator = const T*;
  using size_type = SizeType;

  size_type max_size() const noexcept { return this->capacity(); }

  void reserve(size_type capacity) { StaticPolicy::GrowingPolicy::Check(capacity, this->capacity()); }

  template <class... Args>
  iterator emplace(const_iterator position, Args&&... args) {
    assert(position >= this->cbegin() && position <= this->cbegin() + this->size());
    StaticPolicy::GrowingPolicy::Check(this->size() + 1U, this->capacity());
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, StaticVector> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator pos = const_cast<iterator>(position);
    emplace_n(pos, static_cast<SizeType>(this->size() - (pos - this->begin())), std::forward<Args>(args)...);
    this->incrSize();
    return pos;
  }

  template <class... Args>
  reference emplace_back(Args&&... args) {
    StaticPolicy::GrowingPolicy::Check(this->size() + 1U, this->capacity());
    return *this->constructBack(std::forward<Args>(args)...);
  }

  // Like the ones of C++26 std::inplace_vector, the 'try_' methods return a pointer to the new element (null when the
  // vector is full), the 'unchecked_' ones (which must not be called on a full vector) a reference to it.
  template <class... Args>
  pointer try_emplace_back(Args&&... args) {
    if (this->size() == this->capacity()) {
      return nullptr;
    }
    return this->constructBack(std::forward<Args>(args)...);
  }

  template <class... Args>
  reference unchecked_emplace_back(Args&&... args) {
    return *this->constructBack(std::forward<Args>(args)...);
  }

  pointer try_push_back(const T& value) { return try_emplace_back(value); }

  pointer try_push_back(T&& value) { return try_emplace_back(std::move(value)); }

  reference unchecked_push_back(const T& value) { return unchecked_emplace_back(value); }

  reference unchecked_push_back(T&& value) { return unchecked_emplace_back(std::move(value)); }

 protected:
  template <class... Args>
  explicit StaticVector(Args&&... args) noexcept
      : StaticVectorBase<T, SizeType, typename StaticPolicy::StoredSizeType>(std::forward<Args&&>(args)...) {}

  template <class, class, class>
  friend class StaticVector;

  template <class, class, class, bool>
  friend class DynamicVector;

  template <class V1, class V2>
  friend void swap2_deep(V1& lhs, V2& rhs);

  /// swap2 implementation ('o' may be any vector, the inline capacities are only used by the dynamic ones).
  /// We cannot exchange dynamic storages: swaps all elements (which may make 'o' grow).
  template <class VectorType>
  void swap2_impl(VectorType& o, std::uintmax_t, std::uintmax_t) {
    swap2_deep(*this, o);
  }

  /// Counterpart of DynamicVector's 'reserveExactly' for the constructors, which are its only callers here: nothing to
  /// allocate, and they check the capacity when they append the elements.
  void reserveExactly(std::uintmax_t) const noexcept {}

  // Adjust capacity methods take uintmax_t as parameter to check for size_type overflow
  void adjustCapacity(std::uintmax_t neededCapacity) const {
    StaticPolicy::GrowingPolicy::Check(neededCapacity, this->capacity());
  }

  /// Counterpart of DynamicVector's 'assignInNewStorage', for 'n' larger than the capacity: a FixedCapacityVector
  /// cannot grow, its growing policy handles the overflow (UncheckedGrowingPolicy returns, the behavior is undefined).
  template <class Construct>
  void assignInNewStorage(std::uintmax_t n, Construct) const {
    adjustCapacity(n);
  }

  /// Counterparts of DynamicVector's 'growFor', for a size larger than the capacity: see 'assignInNewStorage'.
  T* growFor(std::uintmax_t newSize, const T* position) const {
    adjustCapacity(newSize);
    return const_cast<T*>(position);
  }

  const T& growFor(std::uintmax_t newSize, const T& v, const T**) const {
    adjustCapacity(newSize);
    return v;
  }

  const T& adjustCapacity(std::uintmax_t neededCapacity, const T& v) const {
    adjustCapacity(neededCapacity);
    return v;
  }
};

template <class T, class Alloc, class SizeType, bool WithInlineElements>
struct DynamicVectorBaseTypeDispatcher {
  using type = typename std::conditional<WithInlineElements, SmallVectorBase<T, Alloc, SizeType>,
                                         StdVectorBase<T, Alloc, SizeType> >::type;
};

/// Tells whether the vectors grow their dynamic storage with the 'reallocate' method of their allocator (which may
/// extend it in place), rather than by allocating a new one and relocating the elements into it.
template <class Alloc>
struct CanReallocate
    : public std::integral_constant<bool, is_trivially_relocatable<typename Alloc::value_type>::value &&
                                              has_reallocate<Alloc>::value> {};

/// How a vector without room for new elements inserts them before its end (emplace, insert):
enum class GrowingInsert {
  /// In a new storage, in which the new elements are constructed while the elements are still in place (they may be
  /// their source), before the elements are relocated once, around them, like in std::vector. Nothing is relocated
  /// before the new elements are constructed: if this throws, the vector is unchanged, capacity included.
  kInNewStorage,
  /// By growing its storage with 'reallocate', which may extend it in place, then shifting the elements in it (a single
  /// memmove). FixedCapacityVector does not grow: its growing policy handles the overflow.
  kGrowAndShift,
  /// SmallVector growing with 'reallocate': in a new storage while its elements are inline, which 'reallocate' cannot
  /// extend, by growing its dynamic storage otherwise.
  kInNewStorageIfInline
};

template <GrowingInsert Kind>
using GrowingInsertTag = std::integral_constant<GrowingInsert, Kind>;

template <class Alloc, bool WithInlineElements>
struct GrowingInsertOf : GrowingInsertTag<!CanReallocate<Alloc>::value ? GrowingInsert::kInNewStorage
                                          : WithInlineElements         ? GrowingInsert::kInNewStorageIfInline
                                                                       : GrowingInsert::kGrowAndShift> {};

template <bool WithInlineElements>
struct GrowingInsertOf<EmptyAlloc, WithInlineElements> : GrowingInsertTag<GrowingInsert::kGrowAndShift> {};

template <class T, class Alloc, class SizeType, bool WithInlineElements>
class DynamicVector : public DynamicVectorBaseTypeDispatcher<T, Alloc, SizeType, WithInlineElements>::type {
 public:
  using reference = T&;
  using iterator = T*;
  using const_iterator = const T*;
  using size_type = SizeType;
  using allocator_type = Alloc;

  size_type max_size() const noexcept { return static_cast<size_type>(MaxCapacity<SizeType>(this->get_allocator())); }

  void reserve(size_type capacity) { reserveExactly(ToUnsignedCount(capacity)); }

  template <class... Args>
  iterator emplace(const_iterator position, Args&&... args) {
    assert(position >= this->cbegin() && position <= this->cbegin() + this->size());
    if (this->isFull()) {
      return emplaceGrowing(typename GrowingInsertOf<Alloc, WithInlineElements>::type(),
                            static_cast<SizeType>(position - this->begin()), std::forward<Args>(args)...);
    }
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, DynamicVector> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator pos = const_cast<iterator>(position);
    emplace_n(pos, static_cast<SizeType>(this->size() - (pos - this->begin())), std::forward<Args>(args)...);
    this->incrSize();
    return pos;
  }

  template <class... Args>
  reference emplace_back(Args&&... args) {
    if (this->isFull()) {
      return *emplaceBackGrowing(typename CanReallocate<Alloc>::type(), std::forward<Args>(args)...);
    }
    return *this->constructBack(std::forward<Args>(args)...);
  }

 protected:
  template <class... Args>
  explicit DynamicVector(Args&&... args) noexcept
      : DynamicVectorBaseTypeDispatcher<T, Alloc, SizeType, WithInlineElements>::type(std::forward<Args&&>(args)...) {}

  template <class, class, class>
  friend class StaticVector;

  template <class, class, class, bool>
  friend class DynamicVector;

  /// swap2 implementations, 'inplaceCapa' and 'oInplaceCapa' being the inline capacities of this vector and 'o'.
  template <class OSizeType, class OGrowingPolicy>
  void swap2_impl(StaticVector<T, OSizeType, OGrowingPolicy>& o, std::uintmax_t, std::uintmax_t) {
    // Here 'o' cannot grow so we cannot swap any dynamic storage. Deeply swap all elements
    swap2_deep(*this, o);
  }

  /// The dynamic storages are exchanged if each vector can take the one of the other vector.
  template <class OAlloc, class OSizeType, bool OWithInlineElems>
  void swap2_impl(DynamicVector<T, OAlloc, OSizeType, OWithInlineElems>& o, std::uintmax_t inplaceCapa,
                  std::uintmax_t oInplaceCapa) {
    if (this->canGiveDynStorage(oInplaceCapa) && o.canGiveDynStorage(inplaceCapa) &&
        AllocatorsAreEqual(this->get_allocator(), o.get_allocator()) &&
        CapacitiesFitEachOther(this->mcapacity(), o.mcapacity())) {
      // Both vectors are large: take their size members before swapping the capacities, as a SmallVector compares
      // them to know its state.
      SizeType& size = this->msize();
      OSizeType& oSize = o.msize();
      this->swapDynStorage(o);
      swap_sizetype(this->mcapacity(), o.mcapacity());
      swap_sizetype(size, oSize);
    } else {
      swap2_deep(*this, o);
    }
  }

  template <class V1, class V2>
  friend void swap2_deep(V1& lhs, V2& rhs);

  /// Allocates exactly 'newCapa' elements if the capacity is smaller, for 'reserve' and the constructors, which
  /// allocate exactly the capacity of their elements like the ones of std::vector: appending them to a SmallVector
  /// would apply the growth factor to its inline capacity.
  void reserveExactly(std::uintmax_t newCapa) {
    if (static_cast<std::uintmax_t>(this->capacity()) < newCapa) {
      this->grow(newCapa, true);
    }
  }

  // Adjust capacity methods take uintmax_t as parameter to check for size_type overflow
  void adjustCapacity(std::uintmax_t neededCapacity) {
    if (static_cast<std::uintmax_t>(this->capacity()) < neededCapacity) {
      this->grow(neededCapacity);
    }
  }

  /// Grows the storage, without room for 'newSize' elements, and returns 'position' in the grown storage.
  T* growFor(std::uintmax_t newSize, const T* position) {
    assert(static_cast<std::uintmax_t>(this->capacity()) < newSize);
    SizeType idx = static_cast<SizeType>(position - this->begin());  // pos will be invalidated
    this->grow(newSize);
    return this->begin() + idx;
  }

  /// Same as above, also returning 'v' in the grown storage if it is one of the elements.
  const T& growFor(std::uintmax_t newSize, const T& v, const T** position) {
    assert(static_cast<std::uintmax_t>(this->capacity()) < newSize);
    const T* ptr = std::addressof(v);
    std::ptrdiff_t idx = IsInRange(ptr, this->begin(), this->size()) ? ptr - this->begin() : -1;
    SizeType itIdx = static_cast<SizeType>(*position - this->begin());  // pos will be invalidated
    this->grow(newSize);
    *position = this->begin() + itIdx;
    return idx != -1 ? this->begin()[idx] : v;
  }

  const T& adjustCapacity(std::uintmax_t neededCapacity, const T& v) {
    if (static_cast<std::uintmax_t>(this->capacity()) < neededCapacity) {
      const T* ptr = std::addressof(v);
      std::ptrdiff_t idx = IsInRange(ptr, this->begin(), this->size()) ? ptr - this->begin() : -1;
      this->grow(neededCapacity);
      if (idx != -1) {
        return this->begin()[idx];
      }
    }
    return v;
  }

 private:
  // The growing emplace methods increment the size. The arguments of the emplace methods may reference elements of the
  // vector, so the new element is constructed while they are still in place: directly in a new storage, before the
  // elements are relocated into it around the new one (like the standard library implementations), without temporary
  // to relocate nor element to shift (see GrowingInsert).
  template <class... Args>
  iterator emplaceInNewStorage(SizeType idx, Args&&... args) {
    return this->growInsert(idx, static_cast<std::uintmax_t>(this->size()) + 1U,
                            [&](T* elem) { amc::construct_at(elem, std::forward<Args>(args)...); });
  }

  // 'reallocate' may extend the storage in place: the new element is then constructed in a temporary storage before
  // growing, and relocated into the vector afterwards.
  template <class... Args>
  iterator emplaceBackGrowing(std::true_type, Args&&... args) {
    TemporaryElem<T> e(std::forward<Args>(args)...);
    this->grow(static_cast<std::uintmax_t>(this->size()) + 1U);
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, DynamicVector> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator endIt = this->dynStorage() + this->size();
    amc::relocate_at(e.ptr(), endIt);
    e.release();
    this->incrSize();
    return endIt;
  }

  template <class... Args>
  iterator emplaceBackGrowing(std::false_type, Args&&... args) {
    return emplaceInNewStorage(this->size(), std::forward<Args>(args)...);
  }

  template <class... Args>
  iterator emplaceGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>, SizeType idx, Args&&... args) {
    TemporaryElem<T> e(std::forward<Args>(args)...);
    this->grow(static_cast<std::uintmax_t>(this->size()) + 1U);
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, DynamicVector> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator pos = this->begin() + idx;
    relocate_insert_n(pos, static_cast<SizeType>(this->size() - idx), e.ptr());
    e.release();
    this->incrSize();
    return pos;
  }

  template <class... Args>
  iterator emplaceGrowing(GrowingInsertTag<GrowingInsert::kInNewStorage>, SizeType idx, Args&&... args) {
    return emplaceInNewStorage(idx, std::forward<Args>(args)...);
  }

  template <class... Args>
  iterator emplaceGrowing(GrowingInsertTag<GrowingInsert::kInNewStorageIfInline>, SizeType idx, Args&&... args) {
    if (this->isSmall()) {
      return emplaceInNewStorage(idx, std::forward<Args>(args)...);
    }
    return emplaceGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>(), idx, std::forward<Args>(args)...);
  }

  // An rvalue of 'T' (such as the argument of 'push_back(T&&)' or 'insert(pos, T&&)') is only moved from once the
  // vector has grown, so that it keeps its value if the growth throws. It may be an element of the vector:
  // 'adjustCapacity' finds it back in the grown storage. Being non-templates, these overloads win over the ones above.
  iterator emplaceBackGrowing(std::true_type, T&& v) {
    const T& newV = this->adjustCapacity(static_cast<std::uintmax_t>(this->size()) + 1U, v);
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, DynamicVector> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator endIt = this->dynStorage() + this->size();
    amc::construct_at(endIt, std::move(const_cast<T&>(newV)));
    this->incrSize();
    return endIt;
  }

  iterator emplaceGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>, SizeType idx, T&& v) {
    const T& newV = this->adjustCapacity(static_cast<std::uintmax_t>(this->size()) + 1U, v);
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, DynamicVector> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator pos = this->begin() + idx;
    // 'newV' may be one of the elements to shift: 'emplace_n' moves from it before shifting them
    emplace_n(pos, static_cast<SizeType>(this->size() - idx), std::move(const_cast<T&>(newV)));
    this->incrSize();
    return pos;
  }
};

/// Standard growing policy which allows SmallVector to use dynamic memory
struct DynamicGrowingPolicy {};

template <class T, class Alloc, class SizeType, bool WithInlineElements, class GrowingPolicy>
struct VectorBaseTypeDispatcher {
  using type = typename std::conditional<std::is_same<GrowingPolicy, DynamicGrowingPolicy>::value,
                                         DynamicVector<T, Alloc, SizeType, WithInlineElements>,
                                         StaticVector<T, SizeType, GrowingPolicy> >::type;
};

/// VectorDestr simply defines a destructor for non trivially destructible T's, and stays trivially destructible for
/// trivially destructible T's.
/// There is no way to SFINAE the destructor so we use a derived class here.
template <class T, class Alloc, class SizeType, bool WithInlineElements, class GrowingPolicy, bool DefineDestructor>
class VectorDestr : public VectorBaseTypeDispatcher<T, Alloc, SizeType, WithInlineElements, GrowingPolicy>::type {
 public:
  ~VectorDestr() {
    amc::destroy_n(this->begin(), this->size());
    AMC_ASAN_ANNOTATE(this->unpoisonForDestruction());
  }

 protected:
  template <class... Args>
  explicit VectorDestr(Args&&... args) noexcept
      : VectorBaseTypeDispatcher<T, Alloc, SizeType, WithInlineElements, GrowingPolicy>::type(
            std::forward<Args&&>(args)...) {}
};

template <class T, class Alloc, class SizeType, bool WithInlineElements, class GrowingPolicy>
class VectorDestr<T, Alloc, SizeType, WithInlineElements, GrowingPolicy, false>
    : public VectorBaseTypeDispatcher<T, Alloc, SizeType, WithInlineElements, GrowingPolicy>::type {
 protected:
  template <class... Args>
  explicit VectorDestr(Args&&... args) noexcept
      : VectorBaseTypeDispatcher<T, Alloc, SizeType, WithInlineElements, GrowingPolicy>::type(
            std::forward<Args&&>(args)...) {}
};

/// Whether VectorDestr defines a destructor: only for elements which are not trivially destructible, so that a
/// FixedCapacityVector of a trivially destructible type is trivially destructible (also without capacity). amc::vector
/// always defines it, as it may be instantiated with an incomplete type: the other vectors store elements inline.
/// With the AddressSanitizer annotations, a FixedCapacityVector with inline elements always has one, which unpoisons
/// its inline storage: the memory of the object may then hold other objects.
#ifdef AMC_ASAN_ANNOTATIONS
template <class T, bool WithInlineElements, class GrowingPolicy>
struct DefineDestructor
    : std::integral_constant<bool,
                             !std::is_trivially_destructible<T>::value ||
                                 (WithInlineElements && !std::is_same<GrowingPolicy, DynamicGrowingPolicy>::value)> {};
#else
template <class T, bool WithInlineElements, class GrowingPolicy>
struct DefineDestructor : std::integral_constant<bool, !std::is_trivially_destructible<T>::value> {};
#endif

template <class T>
struct DefineDestructor<T, false, DynamicGrowingPolicy> : std::integral_constant<bool, true> {};

template <class It>
using IteratorCategory = typename std::iterator_traits<It>::iterator_category;

/// Whether 'It' is an input iterator: like for the standard containers, the overloads taking a range of iterators only
/// participate in overload resolution for them, so that two values of another type (two doubles, two enumerators...)
/// are a count and a value. 'std::iterator_traits' has no member for the types which are not iterators.
template <class It>
using IsInputIterator = std::is_convertible<amc::detected_or_t<void, IteratorCategory, It>, std::input_iterator_tag>;

/// Length of [first, last) if its iterators give it without being consumed (from C++20), 0 otherwise.
template <class InputIt, class Sentinel>
std::uintmax_t KnownLength(const InputIt& first, const Sentinel& last) {
  static_cast<void>(first);
  static_cast<void>(last);
#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
  if constexpr (std::sized_sentinel_for<Sentinel, InputIt>) {
    return static_cast<std::uintmax_t>(last - first);
  } else {
    return 0;
  }
#else
  return 0;
#endif
}

/// Implementation class with definitions independent from the traits of type T and number of elements
template <class T, class Alloc, class SizeType, bool WithInlineElements, class GrowingPolicy>
class VectorImpl : public VectorDestr<T, Alloc, SizeType, WithInlineElements, GrowingPolicy,
                                      DefineDestructor<T, WithInlineElements, GrowingPolicy>::value> {
 public:
  using value_type = T;
  using iterator = T*;
  using const_iterator = const T*;
  using pointer = T*;
  using const_pointer = const T*;
  using difference_type = std::ptrdiff_t;
  using reference = T&;
  using const_reference = const T&;
  using size_type = SizeType;
  using allocator_type = Alloc;

  bool empty() const noexcept { return this->size() == 0; }

  iterator end() noexcept { return this->begin() + this->size(); }
  const_iterator end() const noexcept { return this->begin() + this->size(); }
  const_iterator cend() const noexcept { return end(); }

  // reverse iterator support
  using reverse_iterator = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;

  reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
  const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
  const_reverse_iterator crbegin() const noexcept { return const_reverse_iterator(end()); }

  reverse_iterator rend() noexcept { return reverse_iterator(this->begin()); }
  const_reverse_iterator rend() const noexcept { return const_reverse_iterator(this->begin()); }
  const_reverse_iterator crend() const noexcept { return const_reverse_iterator(this->begin()); }

  pointer data() noexcept { return this->begin(); }
  const_pointer data() const noexcept { return this->begin(); }

  reference operator[](size_type idx) {
    assert(isValidIndex(idx));
    return this->begin()[idx];
  }
  const_reference operator[](size_type idx) const {
    assert(isValidIndex(idx));
    return this->begin()[idx];
  }

  reference at(size_type idx) {
    if (!isValidIndex(idx)) AMC_THROW(std::out_of_range("Out of Range access"));
    return this->begin()[idx];
  }
  const_reference at(size_type idx) const {
    if (!isValidIndex(idx)) AMC_THROW(std::out_of_range("Out of Range access"));
    return this->begin()[idx];
  }

  reference front() {
    assert(!empty());
    return *this->begin();
  }
  const_reference front() const {
    assert(!empty());
    return *this->begin();
  }

  reference back() {
    assert(!empty());
    return *(end() - 1);
  }
  const_reference back() const {
    assert(!empty());
    return *(end() - 1);
  }

  bool operator==(const VectorImpl& o) const {
    return this->size() == o.size() && std::equal(this->begin(), end(), o.begin());
  }
  bool operator!=(const VectorImpl& o) const { return !(*this == o); }

#ifdef AMC_CXX20
  /// Like the one of std::vector, only defined for elements which 'synth_three_way' can compare (see
  /// SynthThreeWayComparable). A constraint rather than an explicit return type, which would be computed when the class
  /// is instantiated, possibly with an incomplete element type.
  auto operator<=>(const VectorImpl& o) const
    requires algorithm_details::SynthThreeWayComparable<T>
  {
    return amc::lexicographical_compare_three_way(this->begin(), end(), o.begin(), o.end(), amc::synth_three_way());
  }
#else
  bool operator<(const VectorImpl& o) const {
    return std::lexicographical_compare(this->begin(), end(), o.begin(), o.end());
  }
  bool operator<=(const VectorImpl& o) const { return !(o < *this); }
  bool operator>(const VectorImpl& o) const { return o < *this; }
  bool operator>=(const VectorImpl& o) const { return !(*this < o); }
#endif

  void pop_back() {
    assert(!empty());
    amc::destroy_at(this->end() - 1);
    this->decrSize();
    AMC_ASAN_ANNOTATE(PoisonSlots(end(), 1U));  // see the AddressSanitizer annotations
  }

#ifdef AMC_NONSTD_FEATURES
  T pop_back_val() {
    T lastEl = std::move(back());
    pop_back();
    return lastEl;
  }
#endif

  void clear() noexcept {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(0U));
    amc::destroy_n(this->begin(), this->size());
    this->setSize(0);
  }

  void assign(size_type count, const_reference v) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    if (static_cast<std::uintmax_t>(this->size()) < ToUnsignedCount(count)) {
      if (static_cast<std::uintmax_t>(this->capacity()) < ToUnsignedCount(count)) {
        // 'v' may refer to an element (or to an object owned by one): it is not copied, as the elements are only
        // destroyed once its copies are constructed in the new storage
        this->assignInNewStorage(ToUnsignedCount(count),
                                 [&v, count](T* storage) { std::uninitialized_fill_n(storage, count, v); });
      } else {
        AMC_ASAN_ANNOTATE(annotation.prepare(ToUnsignedCount(count)));
        fill(this->begin(), this->size(), count, v);
      }
    } else {
      // copy to already existing elements and destroy remaining ones
      AMC_ASAN_ANNOTATE(annotation.prepare(ToUnsignedCount(count)));
      std::fill_n(this->begin(), count, v);
      amc::destroy_n(this->begin() + count, this->size() - count);
    }
    this->setSize(count);
  }

  /// Replaces the contents of the container.
  /// The behavior is undefined if either argument is an iterator into *this.
  template <class InputIt, typename std::enable_if<IsInputIterator<InputIt>::value, bool>::type = true>
  void assign(InputIt first, InputIt last) {
    assignImpl(first, last, typename std::iterator_traits<InputIt>::iterator_category());
  }

  void assign(std::initializer_list<T> ilist) { assign(ilist.begin(), ilist.end()); }

#ifdef AMC_CXX23
  /// Replaces the contents of the container with the elements of 'rg', which may not be common (its end may be a
  /// sentinel of another type than its iterator). 'rg' must not overlap the container.
  template <class R>
  void assign_range(R&& rg) {
    if constexpr (std::ranges::forward_range<R>) {
      assignN(std::ranges::begin(rg), static_cast<std::uintmax_t>(std::ranges::distance(rg)));
    } else {
      assignInput(std::ranges::begin(rg), std::ranges::end(rg));
    }
  }
#endif

  /// 'v' may be an element of the vector. A full vector copies it like 'emplace': before relocating its elements, once
  /// (around the new element, unless it extends its storage with 'reallocate', see GrowingInsert), instead of growing
  /// and then shifting them. If the copy throws, the vector is unchanged, capacity included.
  iterator insert(const_iterator position, const_reference v) {
    assert(position >= this->cbegin() && position <= cend());
    if (this->isFull()) {
      return this->emplace(position, v);
    }
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator pos = const_cast<iterator>(position);
    insert_n(pos, static_cast<SizeType>(this->size() - (pos - this->begin())), v);
    this->incrSize();
    return pos;
  }

  iterator insert(const_iterator position, T&& v) {
    assert(position >= this->cbegin() && position <= cend());
    if (this->isFull()) {
      // 'v' may be an element of the vector, like for 'push_back(T&&)', and keeps its value if the growth throws
      return this->emplace(position, std::move(v));
    }
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + 1U));
    iterator pos = const_cast<iterator>(position);
    insert_n(pos, static_cast<SizeType>(this->size() - (pos - this->begin())), std::move(v));
    this->incrSize();
    return pos;
  }

  iterator insert(const_iterator position, size_type count, const_reference v) {
    assert(position >= this->cbegin() && position <= cend());
    if (count == 0) {
      return const_cast<iterator>(position);
    }
    const std::uintmax_t newSize = NeededCapacity(this->size(), count);
    if (static_cast<std::uintmax_t>(this->capacity()) < newSize) {
      return insertGrowing(typename GrowingInsertOf<Alloc, WithInlineElements>::type(), position, newSize, count, v);
    }
    return insertFill(const_cast<iterator>(position), count, v);
  }

  /// Inserts elements at the specified location in the container.
  /// The behavior is undefined if first and last are iterators into *this
  template <class InputIt, typename std::enable_if<IsInputIterator<InputIt>::value, bool>::type = true>
  iterator insert(const_iterator position, InputIt first, InputIt last) {
    assert(position >= this->cbegin() && position <= cend());
    return insertImpl(position, first, last, typename std::iterator_traits<InputIt>::iterator_category());
  }

  iterator insert(const_iterator pos, std::initializer_list<T> list) { return insert(pos, list.begin(), list.end()); }

#ifdef AMC_CXX23
  /// Inserts the elements of 'rg' before 'pos'. 'rg' may not be common, and must not overlap the container.
  template <class R>
  iterator insert_range(const_iterator pos, R&& rg) {
    assert(pos >= this->cbegin() && pos <= cend());
    if constexpr (std::ranges::forward_range<R>) {
      return insertN(pos, std::ranges::begin(rg), static_cast<std::uintmax_t>(std::ranges::distance(rg)));
    } else {
      return insertInput(pos, std::ranges::begin(rg), std::ranges::end(rg));
    }
  }
#endif

  /// @brief Erases element at position in the vector. A 'large' SmallVector will not become small even if the size can
  /// fit in its inline storage.
  /// @param position iterator in a valid range of the vector, that is >= begin and < end
  /// @return iterator to the element immediately after the removed one
  iterator erase(const_iterator position) {
    assert(position >= this->cbegin() && position < cend());
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(0U));
    const iterator it = const_cast<iterator>(position);
    erase_n(it, SizeType{1}, static_cast<SizeType>(this->size() - (position - this->begin()) - 1));
    this->decrSize();
    return it;
  }

  iterator erase(const_iterator first, const_iterator last) {
    assert(first <= last && first >= this->cbegin() && last <= cend());
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(0U));
    const iterator mfirst = const_cast<iterator>(first);
    if (first == last) {
      // Nothing to erase. Return early, as 'erase_n' would self move assign all next elements, which may change them.
      return mfirst;
    }
    const SizeType n = static_cast<SizeType>(last - first);
    erase_n(mfirst, n, static_cast<SizeType>(this->size() - (last - this->begin())));
    this->setSize(this->size() - n);
    return mfirst;
  }

  /// Appends a copy of 'v', which may be an element of the vector: same as 'emplace_back(v)', whose check of a full
  /// vector costs less than the generic capacity check (up to 1.8 times faster to fill a SmallVector).
  /// A full vector copies 'v' before relocating its elements: if the copy throws, the vector is unchanged, capacity
  /// included.
  void push_back(const_reference v) { this->emplace_back(v); }

  /// Appends 'v', moving from it: same as 'emplace_back(std::move(v))'.
  /// 'v' may be an element of the vector (for instance 'v.push_back(std::move(v.front()))'): a full vector growing with
  /// 'reallocate' finds it back in the grown storage before moving from it, otherwise it moves it into its new storage
  /// before relocating its elements. Either way, 'v' keeps its value if the allocation fails.
  void push_back(T&& v) { this->emplace_back(std::move(v)); }

  void resize(size_type count) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    if (static_cast<std::uintmax_t>(this->size()) < ToUnsignedCount(count)) {
      this->adjustCapacity(ToUnsignedCount(count));
      AMC_ASAN_ANNOTATE(annotation.prepare(ToUnsignedCount(count)));
      amc::uninitialized_value_construct_n(end(), count - this->size());
    } else {
      AMC_ASAN_ANNOTATE(annotation.prepare(0U));
      amc::destroy_n(this->begin() + count, this->size() - count);
    }
    this->setSize(count);
  }

  void resize(size_type count, const_reference v) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    if (static_cast<std::uintmax_t>(this->size()) < ToUnsignedCount(count)) {
      const_reference newV = this->adjustCapacity(ToUnsignedCount(count), v);
      AMC_ASAN_ANNOTATE(annotation.prepare(ToUnsignedCount(count)));
      std::uninitialized_fill_n(end(), count - this->size(), newV);
    } else {
      AMC_ASAN_ANNOTATE(annotation.prepare(0U));
      amc::destroy_n(this->begin() + count, this->size() - count);
    }
    this->setSize(count);
  }

#ifndef AMC_NONSTD_FEATURES
 protected:
#endif

  // Additional convenient methods activated when non standard features are enabled

  /// Append elements to the end of the vector. Similar to: vec.insert(vec.end(), ...).
  /// The behavior is undefined if first and last are iterators into *this
  template <class InputIt, typename std::enable_if<IsInputIterator<InputIt>::value, bool>::type = true>
  void append(InputIt first, InputIt last) {
    appendImpl(first, last, typename std::iterator_traits<InputIt>::iterator_category());
  }

  void append(size_type count) {
    this->adjustCapacity(NeededCapacity(this->size(), count));
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(NeededCapacity(this->size(), count)));
    amc::uninitialized_value_construct_n(end(), count);
    this->setSize(static_cast<SizeType>(this->size() + count));
  }

  void append(size_type count, const_reference v) {
    const_reference newV = this->adjustCapacity(NeededCapacity(this->size(), count), v);
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(NeededCapacity(this->size(), count)));
    std::uninitialized_fill_n(end(), count, newV);
    this->setSize(static_cast<SizeType>(this->size() + count));
  }

  void append(std::initializer_list<T> list) { append(list.begin(), list.end()); }

#ifdef AMC_CXX23
 public:
  /// Appends the elements of 'rg', which may not be common. 'rg' must not overlap the container.
  template <class R>
  void append_range(R&& rg) {
    if constexpr (std::ranges::forward_range<R>) {
      appendN(std::ranges::begin(rg), static_cast<std::uintmax_t>(std::ranges::distance(rg)));
    } else {
      appendInput(std::ranges::begin(rg), std::ranges::end(rg));
    }
  }

  /// Appends elements of 'rg' until the vector is full.
  /// Returns an iterator to the first non appended element ('std::ranges::dangling' if 'rg' is a non borrowed rvalue).
  template <class R>
  std::ranges::borrowed_iterator_t<R> try_append_range(R&& rg) {
    auto first = std::ranges::begin(rg);
    if constexpr (std::ranges::sized_range<R> && std::ranges::random_access_range<R>) {
      // compute in uintmax_t as the size of the range may not fit in SizeType
      const std::uintmax_t count = std::min(static_cast<std::uintmax_t>(std::ranges::size(rg)),
                                            static_cast<std::uintmax_t>(this->capacity() - this->size()));
      AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
      AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + count));
      amc::uninitialized_copy_n(first, static_cast<SizeType>(count), this->end());
      this->setSize(static_cast<SizeType>(this->size() + count));
      return first + static_cast<std::ranges::range_difference_t<R> >(count);
    } else {
      // the range may not be common (its end may be a sentinel of a different type than its iterator)
      auto last = std::ranges::end(rg);
      for (; first != last && this->size() < this->capacity(); ++first) {
        this->constructBack(*first);
      }
      return first;
    }
  }
#endif

 private:
  /// Tells whether 'idx' is the index of an element. Compared as unsigned values: a negative index of a signed size
  /// type converts to a value larger than any size, so that it is rejected too.
  bool isValidIndex(size_type idx) const noexcept {
    using UnsignedSizeType = typename std::make_unsigned<SizeType>::type;
    return static_cast<UnsignedSizeType>(idx) < static_cast<UnsignedSizeType>(this->size());
  }

  // Range methods implementations, dispatched on the iterator category.
  // Forward iterators can be traversed several times: we compute the number of elements first to reserve once.
  // Single pass input iterators can be traversed only once, so we cannot know their number of elements in advance.
  // The ranges methods call the same implementations: the '*N' ones take a forward iterator and the number of elements,
  // the '*Input' ones an input iterator and a sentinel, which may be of another type.

  template <class ForwardIt>
  void assignImpl(ForwardIt first, ForwardIt last, std::forward_iterator_tag) {
    assignN(first, static_cast<std::uintmax_t>(std::distance(first, last)));
  }

  template <class InputIt>
  void assignImpl(InputIt first, InputIt last, std::input_iterator_tag) {
    assignInput(first, last);
  }

  template <class ForwardIt>
  iterator insertImpl(const_iterator position, ForwardIt first, ForwardIt last, std::forward_iterator_tag) {
    return insertN(position, first, static_cast<std::uintmax_t>(std::distance(first, last)));
  }

  template <class InputIt>
  iterator insertImpl(const_iterator position, InputIt first, InputIt last, std::input_iterator_tag) {
    return insertInput(position, first, last);
  }

  template <class ForwardIt>
  void appendImpl(ForwardIt first, ForwardIt last, std::forward_iterator_tag) {
    appendN(first, static_cast<std::uintmax_t>(std::distance(first, last)));
  }

  template <class InputIt>
  void appendImpl(InputIt first, InputIt last, std::input_iterator_tag) {
    appendInput(first, last);
  }

  template <class ForwardIt>
  void assignN(ForwardIt first, std::uintmax_t count) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    if (static_cast<std::uintmax_t>(this->size()) < count) {
      if (static_cast<std::uintmax_t>(this->capacity()) < count) {
        this->assignInNewStorage(count, [&first, count](T* storage) {
          amc::uninitialized_copy_n(first, static_cast<SizeType>(count), storage);
        });
      } else {
        AMC_ASAN_ANNOTATE(annotation.prepare(count));
        assign_n(first, static_cast<SizeType>(count), this->begin(), this->size());
      }
    } else {
      // copy to already existing elements and destroy remaining ones
      AMC_ASAN_ANNOTATE(annotation.prepare(count));
      amc::destroy(std::copy_n(first, static_cast<SizeType>(count), this->begin()), end());
    }
    this->setSize(static_cast<SizeType>(count));
  }

  template <class InputIt, class Sentinel>
  void assignInput(InputIt first, Sentinel last) {
    // copy to already existing elements, then destroy remaining ones or append remaining input elements
    const iterator endIt = end();
    iterator it = this->begin();
    for (; it != endIt && first != last; ++it, (void)++first) {
      *it = AsValueType<T>(*first);
    }
    if (it != endIt) {
      AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
      AMC_ASAN_ANNOTATE(annotation.prepare(0U));
      amc::destroy(it, endIt);
      this->setSize(static_cast<SizeType>(it - this->begin()));
    } else {
      appendInput(std::move(first), last);
    }
  }

  // Insertions without room for the new elements (see GrowingInsert): in a new storage, where they are constructed
  // while the elements are still in place ('v' may be one of them), or after having grown the storage.
  iterator insertGrowing(GrowingInsertTag<GrowingInsert::kInNewStorage>, const_iterator position,
                         std::uintmax_t newSize, size_type count, const_reference v) {
    return this->growInsert(static_cast<SizeType>(position - this->begin()), newSize,
                            [&v, count](T* first) { std::uninitialized_fill_n(first, count, v); });
  }

  iterator insertGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>, const_iterator position,
                         std::uintmax_t newSize, size_type count, const_reference v) {
    const_reference newV = this->growFor(newSize, v, &position);
    return insertFill(const_cast<iterator>(position), count, newV);
  }

  iterator insertGrowing(GrowingInsertTag<GrowingInsert::kInNewStorageIfInline>, const_iterator position,
                         std::uintmax_t newSize, size_type count, const_reference v) {
    if (this->isSmall()) {
      return insertGrowing(GrowingInsertTag<GrowingInsert::kInNewStorage>(), position, newSize, count, v);
    }
    return insertGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>(), position, newSize, count, v);
  }

  /// Inserts 'count' (> 0) copies of 'v' at 'pos', the capacity being large enough.
  iterator insertFill(iterator pos, size_type count, const_reference v) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + ToUnsignedCount(count)));
    const SizeType nElemsToShift = static_cast<SizeType>(this->size() - (pos - this->begin()));
    if (nElemsToShift == 0) {
      std::uninitialized_fill_n(pos, count, v);
    } else {
      // 'v' may alias one of the elements about to be shifted (e.g. inserting several copies of an element located at
      // or after 'pos'). 'shift_right' relocates that element 'count' slots to the right, so bind the source to its
      // post-shift location to keep reading the intended value - same rationale as 'insert_n'.
      const T* pv = std::addressof(v);
      const_reference src = IsInRange(pv, pos, nElemsToShift) ? *(pv + count) : v;
      shift_right(pos, nElemsToShift, count);
      AMC_TRY {
        fill_after_shift(pos, nElemsToShift, count, src);
      } AMC_CATCH_ALL {
        undo_shift_right(pos, nElemsToShift, count);
        AMC_RETHROW;
      }
    }
    this->setSize(static_cast<SizeType>(this->size() + count));
    return pos;
  }

  template <class ForwardIt>
  iterator insertN(const_iterator position, ForwardIt first, std::uintmax_t count) {
    iterator pos = const_cast<iterator>(position);
    if (count == 0) {
      return pos;
    }
    const std::uintmax_t newSize = static_cast<std::uintmax_t>(this->size()) + count;
    if (static_cast<std::uintmax_t>(this->capacity()) < newSize) {
      return insertNGrowing(typename GrowingInsertOf<Alloc, WithInlineElements>::type(), pos, first, newSize, count);
    }
    return insertCopy(pos, first, static_cast<SizeType>(count));
  }

  template <class ForwardIt>
  iterator insertNGrowing(GrowingInsertTag<GrowingInsert::kInNewStorage>, iterator pos, ForwardIt first,
                          std::uintmax_t newSize, std::uintmax_t count) {
    // 'growInsert' has checked that 'newSize', hence 'count', fits in SizeType when it constructs the new elements
    return this->growInsert(static_cast<SizeType>(pos - this->begin()), newSize, [&first, count](T* dest) {
      amc::uninitialized_copy_n(first, static_cast<SizeType>(count), dest);
    });
  }

  template <class ForwardIt>
  iterator insertNGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>, iterator pos, ForwardIt first,
                          std::uintmax_t newSize, std::uintmax_t count) {
    pos = this->growFor(newSize, pos);
    return insertCopy(pos, first, static_cast<SizeType>(count));
  }

  template <class ForwardIt>
  iterator insertNGrowing(GrowingInsertTag<GrowingInsert::kInNewStorageIfInline>, iterator pos, ForwardIt first,
                          std::uintmax_t newSize, std::uintmax_t count) {
    if (this->isSmall()) {
      return insertNGrowing(GrowingInsertTag<GrowingInsert::kInNewStorage>(), pos, first, newSize, count);
    }
    return insertNGrowing(GrowingInsertTag<GrowingInsert::kGrowAndShift>(), pos, first, newSize, count);
  }

  /// Inserts the 'n' (> 0) elements starting at 'first' at 'pos', the capacity being large enough.
  template <class ForwardIt>
  iterator insertCopy(iterator pos, ForwardIt first, SizeType n) {
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + ToUnsignedCount(n)));
    const SizeType nElemsToShift = static_cast<SizeType>(this->size() - (pos - this->begin()));
    if (nElemsToShift == 0) {
      amc::uninitialized_copy_n(first, n, pos);
    } else {
      shift_right(pos, nElemsToShift, n);
      AMC_TRY {
        copy_after_shift(first, nElemsToShift, n, pos);
      } AMC_CATCH_ALL {
        undo_shift_right(pos, nElemsToShift, n);
        AMC_RETHROW;
      }
    }
    this->setSize(static_cast<SizeType>(this->size() + n));
    return pos;
  }

  template <class InputIt, class Sentinel>
  iterator insertInput(const_iterator position, InputIt first, Sentinel last) {
    // append new elements at the end, then rotate them to their final position
    const size_type idx = static_cast<size_type>(position - this->cbegin());  // position may be invalidated by append
    const size_type oldSize = this->size();
    appendInput(std::move(first), last);
    const iterator pos = this->begin() + idx;
    std::rotate(pos, this->begin() + oldSize, end());
    return pos;
  }

  template <class ForwardIt>
  void appendN(ForwardIt first, std::uintmax_t count) {
    this->adjustCapacity(static_cast<std::uintmax_t>(this->size()) + count);
    AMC_ASAN_ANNOTATE(SizeAnnotation<T, VectorImpl> annotation(*this));
    AMC_ASAN_ANNOTATE(annotation.prepare(static_cast<std::uintmax_t>(this->size()) + count));
    amc::uninitialized_copy_n(first, static_cast<SizeType>(count), end());
    this->setSize(static_cast<SizeType>(this->size() + count));
  }

  template <class InputIt, class Sentinel>
  void appendInput(InputIt first, Sentinel last) {
    this->adjustCapacity(static_cast<std::uintmax_t>(this->size()) + vec::KnownLength(first, last));
    for (; first != last; ++first) {
      this->emplace_back(*first);
    }
  }

  template <class ForwardIt>
  void constructFromImpl(ForwardIt first, ForwardIt last, std::forward_iterator_tag) {
    const std::uintmax_t count = static_cast<std::uintmax_t>(std::distance(first, last));
    this->reserveExactly(count);
    appendN(first, count);
  }

  template <class InputIt>
  void constructFromImpl(InputIt first, InputIt last, std::input_iterator_tag) {
    const std::uintmax_t count = vec::KnownLength(first, last);
    if (count == 0) {
      appendInput(first, last);
    } else {
      this->reserveExactly(count);
      appendN(first, count);
    }
  }

 protected:
  template <class... Args>
  explicit VectorImpl(Args&&... args) noexcept
      : VectorDestr<T, Alloc, SizeType, WithInlineElements, GrowingPolicy,
                    DefineDestructor<T, WithInlineElements, GrowingPolicy>::value>(std::forward<Args&&>(args)...) {}

  /// Appends the elements of [first, last) to a vector being constructed, allocating exactly their number for a
  /// forward range (see 'reserveExactly').
  template <class InputIt>
  void constructFrom(InputIt first, InputIt last) {
    constructFromImpl(first, last, typename std::iterator_traits<InputIt>::iterator_category());
  }
};

/// Add inplace storage when needed
template <class T, class Alloc, class SizeType, class GrowingPolicy, SizeType N, class Enable = void>
class VectorWithInplaceStorage : public VectorImpl<T, Alloc, SizeType, true, GrowingPolicy> {
 protected:
  template <class... Args>
  explicit VectorWithInplaceStorage(Args&&... args) noexcept
      : VectorImpl<T, Alloc, SizeType, true, GrowingPolicy>(std::forward<Args&&>(args)...) {}

#ifdef AMC_ASAN_ANNOTATIONS
  /// Unpoisons the next inline elements, which the base classes do not know in the large state of a SmallVector (see
  /// the AddressSanitizer annotations).
  ~VectorWithInplaceStorage() { memory_details::UnpoisonBytes(_elems, sizeof(_elems)); }
#elif defined(AMC_MSAN)
  /// Without it, MemorySanitizer marks the inline elements as uninitialized before the base class destroys them.
  __attribute__((no_sanitize("memory"))) ~VectorWithInplaceStorage() = default;
#endif

 private:
  ElemStorage<T>
      _elems[N - (std::is_same<GrowingPolicy, DynamicGrowingPolicy>::value ? ElemWithPtrStorage<T>::kNbSlots : 1)];
};

template <class T, class GrowingPolicy, std::uintmax_t N>
struct NoInlineStorage : std::integral_constant<bool, std::is_same<GrowingPolicy, DynamicGrowingPolicy>::value &&
                                                          (N <= ElemWithPtrStorage<T>::kNbSlots)> {};

template <class T, class GrowingPolicy>
struct NoInlineStorage<T, GrowingPolicy, 0> : std::integral_constant<bool, true> {};

template <class T, class GrowingPolicy>
struct NoInlineStorage<T, GrowingPolicy, 1> : std::integral_constant<bool, true> {};

template <class T, class Alloc, class SizeType, class GrowingPolicy, SizeType N>
class VectorWithInplaceStorage<T, Alloc, SizeType, GrowingPolicy, N,
                               typename std::enable_if<NoInlineStorage<T, GrowingPolicy, N>::value>::type>
    : public VectorImpl<T, Alloc, SizeType, (N != 0), GrowingPolicy> {
 protected:
  template <class... Args>
  explicit VectorWithInplaceStorage(Args&&... args) noexcept
      : VectorImpl<T, Alloc, SizeType, (N != 0), GrowingPolicy>(std::forward<Args&&>(args)...) {}
};

/// Number of inline elements 'N' as a SizeType, checked to fit in it.
template <std::uintmax_t N, class SizeType>
struct SanitizeInlineSize : std::integral_constant<SizeType, static_cast<SizeType>(N)> {
  static_assert(N <= static_cast<std::uintmax_t>(std::numeric_limits<SizeType>::max()),
                "Inline storage too large for SizeType");
};

template <class T, class Alloc, class SizeType, std::uintmax_t M>
using SmallVectorStorage = VectorWithInplaceStorage<T, Alloc, SizeType, DynamicGrowingPolicy, static_cast<SizeType>(M)>;

/// Largest inline capacity from 'M' of a SmallVector of the size of the one of 'N' inline elements, while it is below
/// the maximum of SizeType (see the static_assert of Vector). The SmallVectorStorage of the next capacity is only
/// instantiated below this maximum, as it could otherwise be too large for the compiler.
template <class T, class Alloc, class SizeType, std::uintmax_t N, std::uintmax_t M,
          bool BelowMax = (M + 1U < static_cast<std::uintmax_t>(std::numeric_limits<SizeType>::max()))>
struct LargestInlineCapacity : std::integral_constant<std::uintmax_t, M> {};

template <class T, class Alloc, class SizeType, std::uintmax_t N, std::uintmax_t M>
struct LargestInlineCapacity<T, Alloc, SizeType, N, M, true>
    : std::conditional<
          sizeof(SmallVectorStorage<T, Alloc, SizeType, M + 1U>) == sizeof(SmallVectorStorage<T, Alloc, SizeType, N>),
          LargestInlineCapacity<T, Alloc, SizeType, N, M + 1U>, std::integral_constant<std::uintmax_t, M> >::type {};

/// Inline capacity of a vector of 'N' requested inline elements.
/// A SmallVector stores elements in all the bytes that its inline storage takes anyway, so that it is never smaller:
/// the bytes of the pointer to its dynamic storage after the first elements (a SmallVector<char, 3> stores 8 chars on a
/// 64-bit platform), and the padding at the end of the inline elements, up to the alignment of this pointer (a
/// SmallVector<int, 3> stores 4 ints on a 64-bit platform). Only the bytes of its data members are used, not its tail
/// padding, in which a compiler may place other objects.
/// The capacity of a FixedCapacityVector is its documented bound N, and a vector has no inline elements (its element
/// type may be incomplete).
template <class T, class Alloc, class SizeType, class GrowingPolicy, std::uintmax_t N>
struct InlineCapacity : std::integral_constant<std::uintmax_t, N> {};

template <class T, class Alloc, class SizeType, std::uintmax_t N>
struct InlineCapacity<T, Alloc, SizeType, DynamicGrowingPolicy, N> : LargestInlineCapacity<T, Alloc, SizeType, N, N> {};

template <class T, class Alloc, class SizeType>
struct InlineCapacity<T, Alloc, SizeType, DynamicGrowingPolicy, 0> : std::integral_constant<std::uintmax_t, 0> {};

/// Tells whether 'N' is at most 'Max', both of the same type: in the template arguments below, the built-in operator
/// between N and the maximum of a smaller type would make GCC warn that the "comparison is always false due to limited
/// range of data type" (-Wtype-limits). It also avoids the heavy <functional> header of std::less_equal.
template <std::uintmax_t N, std::uintmax_t Max>
struct FitsIn : std::integral_constant<bool, (N <= Max)> {};

/// Wrapper to get the smallest needed type for holding a maximum number of N elements
template <std::uintmax_t N>
struct SmallestSizeType {
  // clang-format off
  using type = typename std::conditional<FitsIn<N, std::numeric_limits<std::uint8_t>::max()>::value, std::uint8_t,
               typename std::conditional<FitsIn<N, std::numeric_limits<std::uint16_t>::max()>::value, std::uint16_t,
               typename std::conditional<FitsIn<N, std::numeric_limits<std::uint32_t>::max()>::value, std::uint32_t,
          std::uint64_t>::type>::type>::type;
  // clang-format on
};

/// Growing policy given to the base classes of a FixedCapacityVector: its growing policy 'Policy', and the type in
/// which they store its size and capacity (see BaseGrowingPolicy). It does not derive from 'Policy', which may be
/// final.
template <class Policy, class StoredSize>
struct StaticGrowingPolicy {
  using GrowingPolicy = Policy;
  using StoredSizeType = StoredSize;
};

/// Growing policy of the base classes of a Vector. A FixedCapacityVector stores its size and capacity, which never
/// exceed N, in the smallest unsigned type holding N if it is smaller than its size type: an inplace_vector<int, 4>,
/// whose size type is std::size_t, takes 20 bytes instead of 32. This type is at least a std::uint16_t: a std::uint8_t
/// is a character type, which may alias any element, so the compiler would reload the size after each store to an
/// element (GCC does not vectorize a loop over the elements any more).
template <class GrowingPolicy, class SizeType, std::uintmax_t N>
struct BaseGrowingPolicy {
  using SmallestType = typename SmallestSizeType<(N < 256U ? 256U : N)>::type;
  using type = StaticGrowingPolicy<GrowingPolicy, typename std::conditional<(sizeof(SmallestType) < sizeof(SizeType)),
                                                                            SmallestType, SizeType>::type>;
};

template <class SizeType, std::uintmax_t N>
struct BaseGrowingPolicy<DynamicGrowingPolicy, SizeType, N> {
  using type = DynamicGrowingPolicy;
};

/// Base class of Vector, with the inline storage of its inline capacity.
template <class T, class Alloc, class SizeType, class GrowingPolicy, SizeType N>
using VectorBase = VectorWithInplaceStorage<
    T, Alloc, SizeType, typename BaseGrowingPolicy<GrowingPolicy, SizeType, static_cast<std::uintmax_t>(N)>::type,
    static_cast<SizeType>(InlineCapacity<T, Alloc, SizeType, GrowingPolicy, static_cast<std::uintmax_t>(N)>::value)>;
}  // namespace vec

template <class T, class Compare, class Alloc, class VecType>
class FlatSet;

/// Allocators are handled like in the standard containers: copy construction calls
/// 'select_on_container_copy_construction', move construction moves the allocator, and assignments and swap propagate
/// it according to the 'propagate_on_container_*' traits. Memory is only exchanged between containers of equal
/// allocators, otherwise elements are moved one by one.
template <class T, class Alloc, class SizeType, class GrowingPolicy, SizeType N>
class Vector : public vec::VectorBase<T, Alloc, SizeType, GrowingPolicy, N> {
 private:
  using Base = vec::VectorBase<T, Alloc, SizeType, GrowingPolicy, N>;
  using AllocTraits = vec::AllocTraits<Alloc>;
  using IsAlwaysEqual = typename AllocTraits::is_always_equal;
  using PropagateOnMove = typename AllocTraits::propagate_on_move_assignment;
  /// Whether the memory of a move assigned container can be stolen (after having propagated its allocator if needed).
  using CanStealOnMoveAssign = std::integral_constant<bool, IsAlwaysEqual::value || PropagateOnMove::value>;

  /// Static checks to make sure of correct usage of this class
  static_assert(!std::is_same<GrowingPolicy, vec::DynamicGrowingPolicy>::value ||
                    N < std::numeric_limits<SizeType>::max(),
                "Invalid Vector: cannot grow, could be FixedCapacityVector. Use larger size_type or decrease "
                "number of inline elements.");

  static_assert(std::is_same<GrowingPolicy, vec::DynamicGrowingPolicy>::value ==
                    !std::is_same<Alloc, vec::EmptyAlloc>::value,
                "FixedCapacityVector should use EmptyAlloc");

 public:
  using const_reference = typename Base::const_reference;
  using size_type = SizeType;

  /// Number of elements stored without allocating memory: N, or more for a SmallVector whose inline storage has room
  /// for them anyway (see vec::InlineCapacity). It is the capacity of an empty vector.
  static constexpr SizeType kInlineCapacity = static_cast<SizeType>(
      vec::InlineCapacity<T, Alloc, SizeType, GrowingPolicy, static_cast<std::uintmax_t>(N)>::value);

  Vector() noexcept : Base(kInlineCapacity) {}

  explicit Vector(const Alloc& alloc) noexcept : Base(kInlineCapacity, alloc) {}

  // Like std::vector, the constructors allocate exactly the capacity for their elements (see 'reserveExactly')

  template <class InputIt, typename std::enable_if<vec::IsInputIterator<InputIt>::value, bool>::type = true>
  Vector(InputIt first, InputIt last, const Alloc& alloc = Alloc()) : Base(kInlineCapacity, alloc) {
    this->constructFrom(first, last);
  }

  explicit Vector(size_type count, const Alloc& alloc = Alloc()) : Base(kInlineCapacity, alloc) {
    this->reserveExactly(vec::ToUnsignedCount(count));
    this->append(count);
  }

  Vector(size_type count, const_reference v, const Alloc& alloc = Alloc()) : Base(kInlineCapacity, alloc) {
    this->reserveExactly(vec::ToUnsignedCount(count));
    this->append(count, v);
  }

  Vector(const Vector& o) : Base(kInlineCapacity, AllocTraits::SelectOnCopy(o.get_allocator())) {
    this->constructFrom(o.begin(), o.end());
  }

  Vector(const Vector& o, const Alloc& alloc) : Base(kInlineCapacity, alloc) {
    this->constructFrom(o.begin(), o.end());
  }

  Vector(Vector&& o) noexcept(vec::LazyOr<N == 0, vec::is_move_construct_nothrow<T> >::value)
      : Base(kInlineCapacity, o.get_allocator()) {
    this->move_construct(std::move(o), kInlineCapacity);
  }

  /// Build a SmallVector from a vector, stealing its dynamic storage if its capacity is larger than its inline
  /// capacity. Otherwise, its elements are relocated inline (a large SmallVector always has a capacity larger than its
  /// inline capacity), and its storage is freed.
  template <SizeType ON = N, class OGrowingPolicy = GrowingPolicy>
  Vector(Vector<T, Alloc, SizeType, OGrowingPolicy, 0>&& o,
         typename std::enable_if<std::is_same<OGrowingPolicy, vec::DynamicGrowingPolicy>::value && (ON > 0)>::type* = 0)
      : Base(kInlineCapacity, o.get_allocator()) {
    this->move_construct(std::move(o), kInlineCapacity);
  }

  /// If 'alloc' is not equal to the allocator of 'o', its elements are moved one by one.
  Vector(Vector&& o, const Alloc& alloc) noexcept(vec::LazyOr<N == 0, vec::is_move_construct_nothrow<T> >::value &&
                                                  IsAlwaysEqual::value)
      : Base(kInlineCapacity, alloc) {
    moveConstruct(std::move(o), IsAlwaysEqual());
  }

  Vector(std::initializer_list<T> init, const Alloc& alloc = Alloc()) : Base(kInlineCapacity, alloc) {
    this->constructFrom(init.begin(), init.end());
  }

  Vector& operator=(const Vector& o) {
    if (AMC_LIKELY(this != &o)) {
      propagateAllocator(o, typename AllocTraits::propagate_on_copy_assignment());
      this->assign(o.begin(), o.end());
    }
    return *this;
  }

  // Move assignment operator only defined here as it requires same N
  Vector& operator=(Vector&& o) noexcept(vec::LazyOr<N == 0, vec::is_shift_nothrow<T> >::value &&
                                         CanStealOnMoveAssign::value) {
    if (AMC_LIKELY(this != &o)) {
      moveAssign(std::move(o), CanStealOnMoveAssign());
    }
    return *this;
  }

  /// Like 'assign': the storage is kept if it is large enough. Defined here, as the assignment operators above hide the
  /// ones of the base classes.
  Vector& operator=(std::initializer_list<T> list) {
    this->assign(list.begin(), list.end());
    return *this;
  }

  // Define swap here instead of VectorImpl as noexcept swap is possible only for same inplace capacity
  void swap(Vector& o) noexcept(vec::LazyOr<N == 0, vec::is_swap_noexcept<T> >::value) {
    this->swap_impl(o);
    swapAllocators(o, typename AllocTraits::propagate_on_swap());
  }

#ifdef AMC_NONSTD_FEATURES
  /// Like swap, but can take other vectors of same type with different inline number of elements
  /// It has one drawback though: it can throw (as it can make SmallVectors grow)
  /// Defined here instead of VectorImpl as it needs the inline capacities of both vectors: a SmallVector only takes a
  /// dynamic storage larger than its inline capacity.
  template <class OAlloc, class OSizeType, class OGrowingPolicy, OSizeType ON>
  void swap2(Vector<T, OAlloc, OSizeType, OGrowingPolicy, ON>& o) {
    this->swap2_impl(o, static_cast<std::uintmax_t>(kInlineCapacity),
                     static_cast<std::uintmax_t>(Vector<T, OAlloc, OSizeType, OGrowingPolicy, ON>::kInlineCapacity));
  }
#endif

  void shrink_to_fit() { this->shrink_impl(kInlineCapacity); }

#ifdef AMC_ASAN_ANNOTATIONS
  /// Re-establishes the annotations of 'v' after a move of its bytes (see memory_details::AsanReannotate).
  friend void AsanReannotate(const Vector& v) noexcept { v.reannotate(kInlineCapacity); }
#endif

#ifdef AMC_CXX20
  template <class V>
  friend size_type erase(Vector& c, const V& value) {
    const auto it = std::remove(c.begin(), c.end(), value);
    const auto r = std::distance(it, c.end());
    c.erase(it, c.end());
    return static_cast<size_type>(r);
  }

  template <class Pred>
  friend size_type erase_if(Vector& c, Pred pred) {
    const auto it = std::remove_if(c.begin(), c.end(), pred);
    const auto r = std::distance(it, c.end());
    c.erase(it, c.end());
    return static_cast<size_type>(r);
  }
#endif

 private:
  // FlatSet::merge relocates elements in and out of the storages itself: it grows them with 'adjustCapacity', and
  // updates their sizes with 'setSize', which neither constructs nor destroys elements.
  template <class, class, class, class>
  friend class FlatSet;

  void moveConstruct(Vector&& o,
                     std::true_type) noexcept(vec::LazyOr<N == 0, vec::is_move_construct_nothrow<T> >::value) {
    this->move_construct(std::move(o), kInlineCapacity);
  }

  void moveConstruct(Vector&& o, std::false_type) {
    if (AllocTraits::Equal(this->get_allocator(), o.get_allocator())) {
      this->move_construct(std::move(o), kInlineCapacity);
    } else {
      this->constructFrom(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
    }
  }

  /// Replaces our allocator by the one of 'o', after having released our memory if it cannot deallocate it.
  void propagateAllocator(const Vector& o, std::true_type) noexcept {
    if (!AllocTraits::Equal(this->get_allocator(), o.get_allocator())) {
      this->clear();
      this->shrink_to_fit();  // no element to relocate: cannot throw
    }
    this->setAllocator(o.get_allocator());
  }

  void propagateAllocator(const Vector&, std::false_type) noexcept {}

  void swapAllocators(Vector& o, std::true_type) noexcept { this->swapAllocator(o); }

  void swapAllocators(Vector& o, std::false_type) noexcept { checkEqualAllocators(o, IsAlwaysEqual()); }

  void checkEqualAllocators(Vector&, std::true_type) noexcept {}

  /// Like for the standard containers, swapping containers with unequal allocators that do not propagate is undefined
  void checkEqualAllocators(Vector& o, std::false_type) noexcept {
    assert(this->get_allocator() == o.get_allocator());
    (void)o;
  }

  /// Our allocator is equal to the one of 'o', or it propagates: we can steal the memory of 'o'.
  void moveAssign(Vector&& o, std::true_type) noexcept(vec::LazyOr<N == 0, vec::is_shift_nothrow<T> >::value) {
    moveAssignPropagating(std::move(o), PropagateOnMove());
  }

  void moveAssignPropagating(Vector&& o,
                             std::false_type) noexcept(vec::LazyOr<N == 0, vec::is_shift_nothrow<T> >::value) {
    this->move_assign(std::move(o), kInlineCapacity);
  }

  /// If our allocators are unequal, our memory has to be freed by ours before it is replaced by the one of 'o'. 'o' is
  /// then moved to a temporary first, as it may be owned by one of the elements destroyed meanwhile (see move_assign).
  void moveAssignPropagating(Vector&& o,
                             std::true_type) noexcept(vec::LazyOr<N == 0, vec::is_shift_nothrow<T> >::value) {
    if (AllocTraits::Equal(this->get_allocator(), o.get_allocator())) {
      this->setAllocator(o.get_allocator());
      this->move_assign(std::move(o), kInlineCapacity);
    } else {
      Vector source(std::move(o));
      propagateAllocator(source, std::true_type());
      this->move_assign(std::move(source), kInlineCapacity);
    }
  }

  /// Our allocator does not propagate: we can steal the memory of 'o' only if our allocators are equal.
  void moveAssign(Vector&& o, std::false_type) {
    if (AllocTraits::Equal(this->get_allocator(), o.get_allocator())) {
      this->move_assign(std::move(o), kInlineCapacity);
    } else {
      this->assign(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
    }
  }
};

template <class T, class A, class S, class G, S N>
inline void swap(Vector<T, A, S, G, N>& lhs,
                 Vector<T, A, S, G, N>& rhs) noexcept(vec::LazyOr<N == 0, vec::is_swap_noexcept<T> >::value) {
  lhs.swap(rhs);
}

#ifndef AMC_CXX17
// Before C++17, a static constexpr data member which is odr-used (bound to a reference, like by std::min) needs a
// definition outside of its class. From C++17, it is implicitly inline, and this redeclaration is deprecated.
template <class T, class A, class S, class G, S N>
constexpr S Vector<T, A, S, G, N>::kInlineCapacity;
#endif

}  // namespace amc
