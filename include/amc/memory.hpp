#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

#include "config.hpp"
#include "type_traits.hpp"

#ifndef AMC_CXX17
#include <algorithm>
#endif

#ifndef AMC_CXX20
#include <new>
#endif

namespace amc {

// destroy
#ifdef AMC_CXX17
using std::destroy;
using std::destroy_at;
using std::destroy_n;
#else
template <class T>
void destroy_at(T* p, typename std::enable_if<!std::is_array<T>::value>::type* = nullptr) {
  p->~T();
}

template <class T>
void destroy_at(T* p, typename std::enable_if<std::is_array<T>::value>::type* = nullptr) {
  for (auto& elem : *p) {
    destroy_at(std::addressof(elem));
  }
}

template <class ForwardIt>
void destroy(ForwardIt first, ForwardIt last) {
  for (; first != last; ++first) {
    destroy_at(std::addressof(*first));
  }
}

template <class ForwardIt, class Size>
ForwardIt destroy_n(ForwardIt first, Size n) {
  for (; n > 0; (void)++first, --n) {
    destroy_at(std::addressof(*first));
  }
  return first;
}
#endif

// construct_at
#ifdef AMC_CXX20
using std::construct_at;
#else
namespace memory_details {
struct TriviallyCopyable {};
struct NonTriviallyCopyable {};
struct NonTriviallyCopyableArray {};

template <class T>
inline void construct_at_impl(T* pos, const T& v, NonTriviallyCopyable) {
  ::new (const_cast<void*>(static_cast<const volatile void*>(pos))) T(v);
}

template <class T>
inline void construct_at_impl(T* pos, const T& v, NonTriviallyCopyableArray) {
  int i = 0;
  AMC_TRY {
    using ElemT = typename std::remove_reference<decltype(**pos)>::type;
    typedef
        typename std::conditional<std::is_array<ElemT>::value, NonTriviallyCopyableArray, NonTriviallyCopyable>::type
            TypeTraits;
    for (ElemT& elem : *pos) {
      construct_at_impl(&elem, v[i++], TypeTraits());
    }
  } AMC_CATCH_ALL {
    amc::destroy(*pos, *pos + --i);
    AMC_RETHROW;
  }
}

template <class T>
inline void construct_at_impl(T* pos, T&& v, NonTriviallyCopyable) {
  ::new (const_cast<void*>(static_cast<const volatile void*>(pos))) T(::std::move(v));
}

template <class T>
inline void construct_at_impl(T* pos, T&& v, NonTriviallyCopyableArray) {
  int i = 0;
  AMC_TRY {
    using ElemT = typename std::remove_reference<decltype(**pos)>::type;
    typedef
        typename std::conditional<std::is_array<ElemT>::value, NonTriviallyCopyableArray, NonTriviallyCopyable>::type
            TypeTraits;
    for (ElemT& elem : *pos) {
      construct_at_impl(&elem, ::std::move(v[i++]), TypeTraits());
    }
  } AMC_CATCH_ALL {
    amc::destroy(*pos, *pos + --i);
    AMC_RETHROW;
  }
}

template <class T>
inline void construct_at_impl(T* pos, const T& v, TriviallyCopyable) {
  std::memcpy(const_cast<void*>(static_cast<const volatile void*>(pos)), std::addressof(v), sizeof(T));
}

template <typename, class T, class... Args>
struct construct_at {
  inline T* operator()(T* pos, Args&&... args) {
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244)
#endif
    return ::new (const_cast<void*>(static_cast<const volatile void*>(pos))) T(std::forward<Args>(args)...);
#ifdef _MSC_VER
#pragma warning(pop)
#endif
  }
};

/// Construction from a single rvalue of T, which may be copied with memcpy. Only selected for exactly one argument:
/// an rvalue of T followed by other arguments goes to the primary template (like std::string(std::string&&, pos)).
template <class T, class B>
struct construct_at<typename std::enable_if<std::is_same<B, T>::value>::type, T, B> {
  typedef typename std::conditional<std::is_trivially_copyable<T>::value, TriviallyCopyable,
                                    typename std::conditional<std::is_array<T>::value, NonTriviallyCopyableArray,
                                                              NonTriviallyCopyable>::type>::type TypeTraits;

  inline T* operator()(T* pos, const T& v) const {
    construct_at_impl(pos, v, TypeTraits());
    return pos;
  }

  inline T* operator()(T* pos, T&& v) const {
    construct_at_impl(pos, std::move(v), TypeTraits());
    return pos;
  }
};
}  // namespace memory_details

template <class T, class... Args>
T* construct_at(T* pos, Args&&... args) {
  return memory_details::construct_at<void, T, Args...>()(pos, std::forward<Args>(args)...);
}
#endif

// default / value construct
#ifdef AMC_CXX17
using std::uninitialized_default_construct;
using std::uninitialized_default_construct_n;
using std::uninitialized_value_construct;
using std::uninitialized_value_construct_n;
#else
template <class ForwardIt>
void uninitialized_default_construct(ForwardIt first, ForwardIt last,
                                     typename std::enable_if<!std::is_trivially_default_constructible<
                                         typename std::iterator_traits<ForwardIt>::value_type>::value>::type* = 0) {
  using Value = typename std::iterator_traits<ForwardIt>::value_type;
  ForwardIt current = first;
  AMC_TRY {
    for (; current != last; ++current) {
      ::new (static_cast<void*>(std::addressof(*current))) Value;
    }
  } AMC_CATCH_ALL {
    amc::destroy(first, current);
    AMC_RETHROW;
  }
}
template <class ForwardIt>
void uninitialized_default_construct(ForwardIt, ForwardIt,
                                     typename std::enable_if<std::is_trivially_default_constructible<
                                         typename std::iterator_traits<ForwardIt>::value_type>::value>::type* = 0) {}

template <class ForwardIt, class Size>
ForwardIt uninitialized_default_construct_n(
    ForwardIt first, Size n,
    typename std::enable_if<
        !std::is_trivially_default_constructible<typename std::iterator_traits<ForwardIt>::value_type>::value>::type* =
        0) {
  using Value = typename std::iterator_traits<ForwardIt>::value_type;
  ForwardIt current = first;
  AMC_TRY {
    for (; n > 0; (void)++current, --n) {
      ::new (static_cast<void*>(std::addressof(*current))) Value;
    }
    return current;
  } AMC_CATCH_ALL {
    amc::destroy(first, current);
    AMC_RETHROW;
  }
}
template <class ForwardIt, class Size>
ForwardIt uninitialized_default_construct_n(
    ForwardIt first, Size n,
    typename std::enable_if<
        std::is_trivially_default_constructible<typename std::iterator_traits<ForwardIt>::value_type>::value>::type* =
        0) {
  // nothing to construct, but the end of the range is returned like the standard function
  return std::next(first, static_cast<typename std::iterator_traits<ForwardIt>::difference_type>(n));
}

template <class ForwardIt>
void uninitialized_value_construct(
    ForwardIt first, ForwardIt last,
    typename std::enable_if<!std::is_trivial<typename std::iterator_traits<ForwardIt>::value_type>::value>::type* = 0) {
  ForwardIt current = first;
  AMC_TRY {
    for (; current != last; ++current) {
      amc::construct_at(std::addressof(*current));
    }
  } AMC_CATCH_ALL {
    amc::destroy(first, current);
    AMC_RETHROW;
  }
}
template <class ForwardIt>
void uninitialized_value_construct(
    ForwardIt first, ForwardIt last,
    typename std::enable_if<std::is_trivial<typename std::iterator_traits<ForwardIt>::value_type>::value>::type* = 0) {
  return std::fill(first, last, typename std::iterator_traits<ForwardIt>::value_type());
}

template <class ForwardIt, class Size>
ForwardIt uninitialized_value_construct_n(
    ForwardIt first, Size n,
    typename std::enable_if<!std::is_trivial<typename std::iterator_traits<ForwardIt>::value_type>::value>::type* = 0) {
  ForwardIt current = first;
  AMC_TRY {
    for (; n > 0; (void)++current, --n) {
      amc::construct_at(std::addressof(*current));
    }
    return current;
  } AMC_CATCH_ALL {
    amc::destroy(first, current);
    AMC_RETHROW;
  }
}
template <class ForwardIt, class Size>
ForwardIt uninitialized_value_construct_n(
    ForwardIt first, Size n,
    typename std::enable_if<std::is_trivial<typename std::iterator_traits<ForwardIt>::value_type>::value>::type* = 0) {
  return std::fill_n(first, n, typename std::iterator_traits<ForwardIt>::value_type());
}

#endif

/// uninitialized_copy with optimization for trivially copyable types.
/// In earlier C++ versions std::uninitialized_copy was optimized only for trivial types, but we can optimize it for
/// trivially copyable types.
namespace memory_details {
struct Default {};
struct MemMoveInALoop {};
struct MemMove {};

// Type factory deducing the optimization mode from the 3 defined above.
// The memory modes copy the bytes of the objects that the iterators designate: they require lvalue references, an
// iterator returning its elements by value, by proxy or as rvalues (std::move_iterator) uses the 'Default' mode.
template <class InputIt, class OutputIt, bool IsMemMovePossible>
struct ImplModeFactory {
  using InputType = typename std::iterator_traits<InputIt>::value_type;
  using OutputType = typename std::iterator_traits<OutputIt>::value_type;
  typedef typename std::conditional<std::is_pointer<InputIt>::value && std::is_pointer<OutputIt>::value, MemMove,
                                    MemMoveInALoop>::type MemMoveType;
  typedef
      typename std::conditional<IsMemMovePossible && std::is_same<InputType, OutputType>::value &&
                                    std::is_lvalue_reference<typename std::iterator_traits<InputIt>::reference>::value,
                                MemMoveType, Default>::type type;
};
}  // namespace memory_details

#ifdef AMC_CXX17
using std::uninitialized_copy;
using std::uninitialized_copy_n;
using std::uninitialized_move;
using std::uninitialized_move_n;
#else
namespace memory_details {

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_copy_impl(InputIt first, InputIt last, OutputIt dest, Default) {
  return std::uninitialized_copy(first, last, dest);
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_copy_impl(InputIt first, InputIt last, OutputIt dest, MemMoveInALoop) {
  for (; first != last; ++dest, void(), ++first) {
    using ValueType = typename std::iterator_traits<InputIt>::value_type;
    ::std::memcpy(static_cast<void*>(std::addressof(*dest)), static_cast<const void*>(std::addressof(*first)),
                  sizeof(ValueType));
  }
  return dest;
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_copy_impl(InputIt first, InputIt last, OutputIt dest, MemMove) {
  using ValueType = typename std::iterator_traits<InputIt>::value_type;
  typename std::iterator_traits<InputIt>::difference_type count = last - first;
  if (count > 0) {
    // We can use memcpy here as for uninitialized_copy, we know that ranges do not overlap
    ::std::memcpy(static_cast<void*>(dest), static_cast<const void*>(first), count * sizeof(ValueType));
  }
  return dest + count;
}

template <class InputIt, class Size, class OutputIt>
inline OutputIt uninitialized_copy_n_impl(InputIt first, Size count, OutputIt dest, Default) {
  OutputIt current = dest;
  AMC_TRY {
    for (; count > 0; ++first, (void)++current, --count) {
      amc::construct_at(std::addressof(*current), *first);
    }
  } AMC_CATCH_ALL {
    amc::destroy(dest, current);
    AMC_RETHROW;
  }
  return current;
}

template <class InputIt, class Size, class OutputIt>
inline OutputIt uninitialized_copy_n_impl(InputIt first, Size count, OutputIt dest, MemMoveInALoop) {
  for (; count > 0; ++dest, void(), ++first, --count) {
    using ValueType = typename std::iterator_traits<InputIt>::value_type;
    ::std::memcpy(static_cast<void*>(std::addressof(*dest)), static_cast<const void*>(std::addressof(*first)),
                  sizeof(ValueType));
  }
  return dest;
}

template <class InputIt, class Size, class OutputIt>
inline OutputIt uninitialized_copy_n_impl(InputIt first, Size count, OutputIt dest, MemMove) {
  using ValueType = typename std::iterator_traits<InputIt>::value_type;
  // We can use memcpy here as for uninitialized_copy, we know that ranges do not overlap
  if (count > 0) {
    ::std::memcpy(static_cast<void*>(dest), static_cast<const void*>(first), count * sizeof(ValueType));
  }
  return dest + count;
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_move_impl(InputIt first, InputIt last, OutputIt dest, Default) {
  return std::uninitialized_copy(std::make_move_iterator(first), std::make_move_iterator(last), dest);
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_move_impl(InputIt first, InputIt last, OutputIt dest, MemMoveInALoop) {
  return uninitialized_copy_impl(first, last, dest, MemMoveInALoop());
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_move_impl(InputIt first, InputIt last, OutputIt dest, MemMove) {
  return uninitialized_copy_impl(first, last, dest, MemMove());
}

template <class InputIt, class Size, class OutputIt>
std::pair<InputIt, OutputIt> uninitialized_move_n_impl(InputIt first, Size count, OutputIt dest, Default) {
  OutputIt current = dest;
  AMC_TRY {
    for (; count > 0; ++first, (void)++current, --count) {
      amc::construct_at(std::addressof(*current), ::std::move(*first));
    }
  } AMC_CATCH_ALL {
    amc::destroy(dest, current);
    AMC_RETHROW;
  }
  return std::pair<InputIt, OutputIt>(first, current);
}

template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_move_n_impl(InputIt first, Size count, OutputIt dest,
                                                              MemMoveInALoop) {
  for (; count > 0; ++dest, void(), ++first, --count) {
    using ValueType = typename std::iterator_traits<InputIt>::value_type;
    ::std::memcpy(static_cast<void*>(std::addressof(*dest)), static_cast<const void*>(std::addressof(*first)),
                  sizeof(ValueType));
  }
  return std::pair<InputIt, OutputIt>(first, dest);
}

template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_move_n_impl(InputIt first, Size count, OutputIt dest, MemMove) {
  return std::pair<InputIt, OutputIt>(first + count, uninitialized_copy_n_impl(first, count, dest, MemMove()));
}

}  // namespace memory_details

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_copy(InputIt first, InputIt last, OutputIt dest) {
  typedef typename memory_details::ImplModeFactory<
      InputIt, OutputIt, std::is_trivially_copyable<typename std::iterator_traits<InputIt>::value_type>::value>::type
      ImplMode;
  return memory_details::uninitialized_copy_impl(first, last, dest, ImplMode());
}

template <class InputIt, class Size, class OutputIt>
inline OutputIt uninitialized_copy_n(InputIt first, Size count, OutputIt dest) {
  typedef typename memory_details::ImplModeFactory<
      InputIt, OutputIt, std::is_trivially_copyable<typename std::iterator_traits<InputIt>::value_type>::value>::type
      ImplMode;
  return memory_details::uninitialized_copy_n_impl(first, count, dest, ImplMode());
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_move(InputIt first, InputIt last, OutputIt dest) {
  typedef typename memory_details::ImplModeFactory<
      InputIt, OutputIt, std::is_trivially_copyable<typename std::iterator_traits<InputIt>::value_type>::value>::type
      ImplMode;
  return memory_details::uninitialized_move_impl(first, last, dest, ImplMode());
}

template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_move_n(InputIt first, Size count, OutputIt dest) {
  typedef typename memory_details::ImplModeFactory<
      InputIt, OutputIt, std::is_trivially_copyable<typename std::iterator_traits<InputIt>::value_type>::value>::type
      ImplMode;
  return memory_details::uninitialized_move_n_impl(first, count, dest, ImplMode());
}
#endif

#ifdef AMC_ASAN_ANNOTATIONS
/// AddressSanitizer annotations (see AMC_ASAN_ANNOTATIONS). Only defined with them: the containers call them through
/// AMC_ASAN_ANNOTATE or under AMC_ASAN_ANNOTATIONS, and without the sanitizer, inline functions which nothing calls
/// would count as uncovered lines in the coverage report. Without them, the ones that the hash tables name in the
/// discarded branches of 'if constexpr (hash_details::kAsanAnnotations)' are only declared (see below).
namespace memory_details {
/// Tells AddressSanitizer that the 'n' bytes at 'p' must not be accessed: it then reports their use (use-after-poison).
/// Its shadow memory describes granules of 8 bytes by the number of their first bytes which may be accessed: a granule
/// whose last bytes are outside the range and accessible is not poisoned.
inline void PoisonBytes(const void* p, std::size_t n) noexcept { __asan_poison_memory_region(p, n); }

/// Tells AddressSanitizer that the 'n' bytes at 'p' may be accessed again.
inline void UnpoisonBytes(const void* p, std::size_t n) noexcept { __asan_unpoison_memory_region(p, n); }

/// Whether one of the 'n' bytes at 'p' is poisoned.
inline bool HasPoisonedBytes(const void* p, std::size_t n) noexcept {
  return n != 0U && __asan_region_is_poisoned(const_cast<void*>(p), n) != nullptr;
}

/// Copies the 'n' bytes at 'src' to 'dest', which do not overlap, with their poisoning: the poisoned bytes of 'src' are
/// unpoisoned, and the same bytes of 'dest' (which must be accessible) are poisoned, as far as the granules of 'dest'
/// allow it. The poisoned bytes of a granule being its last ones, a run of poisoned bytes ends at the start of a
/// granule whose first byte is accessible.
inline void CopyPoisonedBytes(char* dest, const char* src, std::size_t n) noexcept {
  const char* const end = src + n;
  while (src != end) {
    const char* run = static_cast<const char*>(
        __asan_region_is_poisoned(const_cast<char*>(src), static_cast<std::size_t>(end - src)));
    const std::size_t accessible = static_cast<std::size_t>((run == nullptr ? end : run) - src);
    std::memcpy(dest, src, accessible);
    if (run == nullptr) {
      return;
    }
    dest += accessible;
    const char* runEnd = run + (8U - (reinterpret_cast<std::uintptr_t>(run) & 7U));
    while (runEnd < end && __asan_address_is_poisoned(runEnd)) {
      runEnd += 8;
    }
    if (end < runEnd) {
      runEnd = end;
    }
    const std::size_t len = static_cast<std::size_t>(runEnd - run);
    __asan_unpoison_memory_region(run, len);
    std::memcpy(dest, run, len);
    __asan_poison_memory_region(dest, len);
    dest += len;
    src = runEnd;
  }
}

/// Moves the 'n' bytes of trivially relocatable objects of 'elemSize' bytes from 'src' to 'dest', which may overlap,
/// like memmove. The objects keep their poisoned bytes (those of the amc containers they hold, like the inline storage
/// of a SmallVector), the source ones being unpoisoned: the bytes of 'dest' outside 'src' must be accessible.
/// Overlapping ranges are moved object by object, in the order of memmove: the source and destination of each object do
/// not overlap, as they are at least an object apart. Returns whether poisoned bytes were moved.
/// The poisoning of a granule shared with accessible bytes is lost (see PoisonBytes): the amc containers re-establish
/// their own annotations after such a move (see ReannotateObjects).
inline bool RelocateBytes(void* dest, const void* src, std::size_t n, std::size_t elemSize) noexcept {
  if (dest != src && HasPoisonedBytes(src, n)) {
    char* d = static_cast<char*>(dest);
    const char* s = static_cast<const char*>(src);
    const std::uintptr_t dAddr = reinterpret_cast<std::uintptr_t>(d);
    const std::uintptr_t sAddr = reinterpret_cast<std::uintptr_t>(s);
    if (dAddr + n <= sAddr || sAddr + n <= dAddr) {
      CopyPoisonedBytes(d, s, n);
    } else if (dAddr < sAddr) {
      for (std::size_t pos = 0; pos != n; pos += elemSize) {
        CopyPoisonedBytes(d + pos, s + pos, elemSize);
      }
    } else {
      for (std::size_t pos = n; pos != 0;) {
        pos -= elemSize;
        CopyPoisonedBytes(d + pos, s + pos, elemSize);
      }
    }
    return true;
  }
  std::memmove(dest, src, n);
  return false;
}

/// Copies the 'n' bytes of trivially relocatable objects from 'src' to 'dest', which do not overlap, like memcpy, with
/// their poisoned bytes (see RelocateBytes).
inline void RelocateDisjointBytes(void* dest, const void* src, std::size_t n) noexcept {
  if (HasPoisonedBytes(src, n)) {
    CopyPoisonedBytes(static_cast<char*>(dest), static_cast<const char*>(src), n);
    return;
  }
  std::memcpy(dest, src, n);
}

/// Re-establishes the annotations of an object moved with its poisoned bytes (see RelocateBytes): nothing by default,
/// the moved poisoning stays. The amc containers with an inline storage define an overload, found by argument-dependent
/// lookup (a hidden friend of Vector and of HashTable), which poisons its slots without element from its state.
template <class T>
inline void AsanReannotate(const T&) noexcept {}

template <class T1, class T2>
inline void AsanReannotate(const std::pair<T1, T2>& p) noexcept {
  AsanReannotate(p.first);
  AsanReannotate(p.second);
}

/// Re-establishes the annotations of the 'n' objects starting at 'first', moved with their poisoned bytes. Trivially
/// copyable objects hold no amc container: nothing to do.
template <class T>
inline void ReannotateObjects(const T* first, std::size_t n, std::false_type /*isTriviallyCopyable*/) noexcept {
  for (std::size_t i = 0; i < n; ++i) {
    AsanReannotate(first[i]);
  }
}

template <class T>
inline void ReannotateObjects(const T*, std::size_t, std::true_type /*isTriviallyCopyable*/) noexcept {}

template <class T>
inline void ReannotateObjects(const T* first, std::size_t n) noexcept {
  ReannotateObjects(first, n, typename std::is_trivially_copyable<T>::type());
}

/// Relocation of the 'n' trivially relocatable objects starting at 'src' to 'dest', with their annotations. They are
/// re-established even if the source showed no poisoned byte: its granules may not have allowed it (like those shared
/// with the next object), while the ones of 'dest' do.
template <class T>
inline void RelocateObjects(T* dest, const T* src, std::size_t n) noexcept {
  // The casts to void* tell GCC that copying the bytes of a non trivially copyable type is intended (-Wclass-memaccess)
  RelocateBytes(static_cast<void*>(dest), static_cast<const void*>(src), n * sizeof(T), sizeof(T));
  ReannotateObjects(dest, n);
}
}  // namespace memory_details
#else
namespace memory_details {
/// Only declared without the annotations: the hash tables name these functions in the discarded branches of
/// 'if constexpr (hash_details::kAsanAnnotations)', whose names are looked up when the templates are defined, but which
/// are never instantiated. They need no definition, which would count as uncovered lines in the coverage report.
void PoisonBytes(const void* p, std::size_t n) noexcept;
void UnpoisonBytes(const void* p, std::size_t n) noexcept;
bool HasPoisonedBytes(const void* p, std::size_t n) noexcept;
void RelocateDisjointBytes(void* dest, const void* src, std::size_t n) noexcept;
template <class T>
void ReannotateObjects(const T* first, std::size_t n) noexcept;
}  // namespace memory_details
#endif

// Copies the bytes of trivially relocatable objects which do not overlap (see RelocateDisjointBytes): a plain memcpy
// without the annotations, whose code is then unchanged.
#ifdef AMC_ASAN_ANNOTATIONS
#define AMC_RELOCATE_DISJOINT_BYTES(dest, src, n) ::amc::memory_details::RelocateDisjointBytes(dest, src, n)
#else
#define AMC_RELOCATE_DISJOINT_BYTES(dest, src, n) ::std::memcpy(dest, src, n)
#endif

/// Useful helping functions taking advantage of the properties of trivially relocatable types.
/// Relocate elements in [first, last) to another raw memory starting at dest, according to the traits of T.

namespace memory_details {
/// Relocation of elements which are not trivially relocatable, but whose move construction and destruction cannot
/// throw: each element is moved then destroyed right away, in a single pass over both ranges.
struct NothrowMoveAndDestroy {};

/// Relocation mode: 'Default' (all elements moved, then all destroyed) is kept for moves which may throw, as the
/// source elements have to stay alive until all of them have been moved.
template <class InputIt, class OutputIt>
struct RelocateImplModeFactory {
  using InputType = typename std::iterator_traits<InputIt>::value_type;
  using OutputType = typename std::iterator_traits<OutputIt>::value_type;
  typedef typename ImplModeFactory<InputIt, OutputIt, amc::is_trivially_relocatable<InputType>::value>::type BaseMode;
  typedef typename std::conditional<std::is_same<BaseMode, Default>::value &&
                                        std::is_nothrow_constructible<OutputType, InputType&&>::value &&
                                        std::is_nothrow_destructible<InputType>::value,
                                    NothrowMoveAndDestroy, BaseMode>::type type;
};

/// Relocate element pointed by 'elem' at a raw memory location 'dest'
template <class T>
inline T* relocate_at_impl(T* elem, T* dest, Default) {
  dest = amc::construct_at(dest, ::std::move(*elem));
  amc::destroy_at(elem);
  return dest;
}

template <class T>
inline T* relocate_at_impl(T* elem, T* dest, MemMove) {
#ifdef AMC_ASAN_ANNOTATIONS
  RelocateObjects(dest, elem, 1U);  // with the annotations of the object
#else
  // The casts to void* tell GCC that copying the bytes of a non trivially copyable type is intended (-Wclass-memaccess)
  ::std::memmove(static_cast<void*>(dest), static_cast<const void*>(elem), sizeof(T));
#endif
  return dest;
}

/// If a move throws, the elements constructed at 'dest' are destroyed and all the source elements stay alive.
template <class InputIt, class OutputIt>
inline OutputIt uninitialized_relocate_impl(InputIt first, InputIt last, OutputIt dest, Default) {
  dest = amc::uninitialized_move(first, last, dest);
  amc::destroy(first, last);
  return dest;
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_relocate_impl(InputIt first, InputIt last, OutputIt dest, NothrowMoveAndDestroy) {
  for (; first != last; ++dest, void(), ++first) {
    amc::construct_at(std::addressof(*dest), ::std::move(*first));
    amc::destroy_at(std::addressof(*first));
  }
  return dest;
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_relocate_impl(InputIt first, InputIt last, OutputIt dest, MemMoveInALoop) {
  for (; first != last; ++dest, void(), ++first) {
    relocate_at_impl(std::addressof(*first), std::addressof(*dest), MemMove());
  }
  return dest;
}

template <class InputIt, class OutputIt>
inline OutputIt uninitialized_relocate_impl(InputIt first, InputIt last, OutputIt dest, MemMove) {
  using ValueType = typename std::iterator_traits<InputIt>::value_type;
  typename std::iterator_traits<InputIt>::difference_type count = last - first;
  if (count > 0) {
#ifdef AMC_ASAN_ANNOTATIONS
    RelocateObjects<ValueType>(dest, first, static_cast<std::size_t>(count));  // with the annotations of the objects
#else
    ::std::memmove(static_cast<void*>(dest), static_cast<const void*>(first),
                   static_cast<std::size_t>(count) * sizeof(ValueType));
#endif
  }
  return dest + count;
}

/// If a move throws, the elements constructed at 'dest' are destroyed and all the source elements stay alive.
template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_relocate_n_impl(InputIt first, Size count, OutputIt dest, Default) {
  std::pair<InputIt, OutputIt> p = amc::uninitialized_move_n(first, count, dest);
  amc::destroy_n(first, count);
  return p;
}

template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_relocate_n_impl(InputIt first, Size count, OutputIt dest,
                                                                  NothrowMoveAndDestroy) {
  for (; count > 0; ++dest, void(), ++first, --count) {
    amc::construct_at(std::addressof(*dest), ::std::move(*first));
    amc::destroy_at(std::addressof(*first));
  }
  return std::pair<InputIt, OutputIt>(first, dest);
}

template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_relocate_n_impl(InputIt first, Size count, OutputIt dest,
                                                                  MemMoveInALoop) {
  for (; count > 0; ++dest, void(), ++first, --count) {
    relocate_at_impl(std::addressof(*first), std::addressof(*dest), MemMove());
  }
  return std::pair<InputIt, OutputIt>(first, dest);
}

template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_relocate_n_impl(InputIt first, Size count, OutputIt dest, MemMove) {
  using ValueType = typename std::iterator_traits<InputIt>::value_type;
  if (count > 0) {
#ifdef AMC_ASAN_ANNOTATIONS
    RelocateObjects<ValueType>(dest, first, static_cast<std::size_t>(count));  // with the annotations of the objects
#else
    ::std::memmove(static_cast<void*>(dest), static_cast<const void*>(first),
                   static_cast<std::size_t>(count) * sizeof(ValueType));
#endif
  }
  return std::pair<InputIt, OutputIt>(first + count, dest + count);
}
}  // namespace memory_details

/// Relocates [first, last) to the raw memory starting at 'dest'.
/// If a move throws, the elements constructed at 'dest' are destroyed and all the source elements stay alive (some of
/// them moved from).
template <class InputIt, class OutputIt>
inline OutputIt uninitialized_relocate(InputIt first, InputIt last, OutputIt dest) {
  typedef typename memory_details::RelocateImplModeFactory<InputIt, OutputIt>::type ImplMode;
  return memory_details::uninitialized_relocate_impl(first, last, dest, ImplMode());
}

/// Relocates the 'count' elements starting at 'first' to the raw memory starting at 'dest', see
/// 'uninitialized_relocate'.
template <class InputIt, class Size, class OutputIt>
inline std::pair<InputIt, OutputIt> uninitialized_relocate_n(InputIt first, Size count, OutputIt dest) {
  typedef typename memory_details::RelocateImplModeFactory<InputIt, OutputIt>::type ImplMode;
  return memory_details::uninitialized_relocate_n_impl(first, count, dest, ImplMode());
}

/// Relocate element pointed by 'elem' at a raw memory location 'dest'
template <class T>
inline T* relocate_at(T* elem, T* dest) {
  typedef typename std::conditional<amc::is_trivially_relocatable<T>::value, memory_details::MemMove,
                                    memory_details::Default>::type ImplMode;
  return memory_details::relocate_at_impl(elem, dest, ImplMode());
}

}  // namespace amc
