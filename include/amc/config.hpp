#pragma once

#if defined(__clang__) && defined(__clang_minor__)
#define AMC_CLANG (__clang_major__ * 10000 + __clang_minor__ * 100 + __clang_patchlevel__)
#elif defined(__GNUC__) && defined(__GNUC_MINOR__) && defined(__GNUC_PATCHLEVEL__)
#define AMC_GCC (__GNUC__ * 10000 + __GNUC_MINOR__ * 100 + __GNUC_PATCHLEVEL__)
#endif

#if defined(AMC_GCC) && AMC_GCC < 40600
#define AMC_PUSH_WARNING
#define AMC_POP_WARNING
#else
#define AMC_PUSH_WARNING _Pragma("GCC diagnostic push")
#define AMC_POP_WARNING _Pragma("GCC diagnostic pop")
#endif
#define AMC_DISABLE_WARNING_INTERNAL(warningName) #warningName
#define AMC_DISABLE_WARNING(warningName) _Pragma(AMC_DISABLE_WARNING_INTERNAL(GCC diagnostic ignored warningName))
#ifdef AMC_CLANG
#define AMC_CLANG_DISABLE_WARNING(warningName) AMC_DISABLE_WARNING(warningName)
#define AMC_GCC_DISABLE_WARNING(warningName)
#else
#define AMC_CLANG_DISABLE_WARNING(warningName)
#define AMC_GCC_DISABLE_WARNING(warningName) AMC_DISABLE_WARNING(warningName)
#endif

#if defined(__GNUC__) || defined(__clang__)
#define AMC_LIKELY(x) (__builtin_expect(!!(x), 1))
#define AMC_UNLIKELY(x) (__builtin_expect(!!(x), 0))
#else
#define AMC_LIKELY(x) (!!(x))
#define AMC_UNLIKELY(x) (!!(x))
#endif

// Hints a random condition, so that Clang emits a conditional move. Not parenthesized: the builtin must be directly
// the 'if' condition. Only defined if supported.
#ifdef __has_builtin
#if __has_builtin(__builtin_unpredictable)
#define AMC_UNPREDICTABLE(x) __builtin_unpredictable(!!(x))
#endif
#endif

// Prefetches the cache line of 'addr', with no other effect.
#if defined(__GNUC__) || defined(__clang__)
#define AMC_PREFETCH(addr) __builtin_prefetch(addr)
#elif defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64)) && !defined(_M_ARM64EC)
#include <xmmintrin.h>
#define AMC_PREFETCH(addr) _mm_prefetch(reinterpret_cast<const char*>(addr), _MM_HINT_T0)
#elif defined(_MSC_VER) && defined(_M_ARM64)
#include <intrin.h>
#define AMC_PREFETCH(addr) __prefetch(addr)
#else
#define AMC_PREFETCH(addr) static_cast<void>(addr)
#endif

// For element-by-element move loops (non-trivially relocatable types). GCC: out of line and flattened so callers
// consistently inline the element moves; other compilers keep it inline to avoid call overhead on small vectors.
#ifdef AMC_GCC
#define AMC_FLATTEN_NOINLINE __attribute__((noinline, flatten))
#else
#define AMC_FLATTEN_NOINLINE inline
#endif

// Applies the empty base optimization to all empty bases on the Microsoft ABI (by default, only to the first one).
#ifdef _MSC_VER
#define AMC_EMPTY_BASES __declspec(empty_bases)
#else
#define AMC_EMPTY_BASES
#endif

#if defined(_MSC_VER)

#define AMC_CXX14 1

#if _MSVC_LANG >= 201703L
#define AMC_CXX17 1
#define AMC_SMALLSET 1
#endif

#if _MSVC_LANG >= 202002L
#define AMC_CXX20 1
#endif

#if _MSVC_LANG > 202002L
#define AMC_CXX23 1
#endif

#else
#if __cplusplus >= 201402L
#define AMC_CXX14 1
#endif

#if __cplusplus >= 201703L
#define AMC_CXX17 1
#define AMC_SMALLSET 1
#endif

#if __cplusplus >= 202002L
#define AMC_CXX20 1
#endif

#if __cplusplus > 202002L
#define AMC_CXX23 1
#endif

#endif

// Without exceptions, throwing and rethrowing abort, and catch blocks never run. AMC_TRY / AMC_CATCH_ALL become
// if (true) / else. AMC_RETHROW must abort so that value-returning 'try' blocks do not fall off the function end.
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
#define AMC_TRY try
#define AMC_CATCH_ALL catch (...)
#define AMC_RETHROW throw
#define AMC_THROW(exception) throw exception
#else
#include <cstdlib>
#define AMC_TRY if (true)
#define AMC_CATCH_ALL else
#define AMC_RETHROW std::abort()
#define AMC_THROW(exception) std::abort()
#endif

// For header constants: inline from C++17, for external linkage (required by the C++20 module).
#ifdef AMC_CXX17
#define AMC_INLINE_VARIABLE inline
#else
#define AMC_INLINE_VARIABLE
#endif

// ASan poisoning of unused container storage (see docs/containers.md). AMC_NO_ASAN_ANNOTATIONS disables it, and must
// then be defined in the whole program (the annotations change class layouts and destructors).
#ifndef AMC_NO_ASAN_ANNOTATIONS
#if defined(__SANITIZE_ADDRESS__)
#define AMC_ASAN_ANNOTATIONS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define AMC_ASAN_ANNOTATIONS 1
#endif
#endif
#endif

#ifdef AMC_ASAN_ANNOTATIONS
#if defined(__has_include)
#if __has_include(<sanitizer/asan_interface.h>)
#include <sanitizer/asan_interface.h>
#else
#undef AMC_ASAN_ANNOTATIONS
#endif
#else
#undef AMC_ASAN_ANNOTATIONS
#endif
#endif

// A macro rather than empty inline functions, which would change the generated code when annotations are off.
#ifdef AMC_ASAN_ANNOTATIONS
#define AMC_ASAN_ANNOTATE(...) __VA_ARGS__
#else
#define AMC_ASAN_ANNOTATE(...)
#endif

// MemorySanitizer (Clang only)
#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#define AMC_MSAN 1
#endif
#endif

// With ASan annotations, hash table insertions move storage to expose dangling references and iterators (see
// HashTable::movesForChecks). This adds a member: disable it in the whole program only, with either
// AMC_NO_HASHTABLE_INVALIDATION_CHECKS or AMC_NO_ASAN_ANNOTATIONS.
#if defined(AMC_HASHTABLE_INVALIDATION_CHECKS) && !defined(AMC_ASAN_ANNOTATIONS)
#error "AMC_HASHTABLE_INVALIDATION_CHECKS requires AddressSanitizer (AMC_ASAN_ANNOTATIONS)"
#endif
#if defined(AMC_ASAN_ANNOTATIONS) && !defined(AMC_NO_HASHTABLE_INVALIDATION_CHECKS)
#define AMC_HASHTABLE_INVALIDATION_CHECKS 1
#endif

// ABI inline namespace of HashTable, its aliases and hash_details. Bump it (hv3...) on any incompatible change of
// layout or element placement (hash mixing, fingerprints, counters...). Mismatched builds then fail to link where a
// table crosses between them, but not if it is only a member of another class.
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
#define AMC_HASHTABLE_ABI_NAMESPACE hv2_checked
#else
#define AMC_HASHTABLE_ABI_NAMESPACE hv2
#endif

// States an invariant: asserted in debug builds, assumed by the optimizer otherwise (also avoids GCC -Warray-bounds
// false positives). 'cond' must have no side effects, as it may not be evaluated.
#ifndef NDEBUG
#include <cassert>
#define AMC_ASSUME(cond) assert(cond)
#elif defined(__GNUC__) || defined(__clang__)
// LCOV_EXCL_START __builtin_unreachable branch, never taken in the coverage build
#define AMC_ASSUME(cond)       \
  do {                         \
    if (!(cond)) {             \
      __builtin_unreachable(); \
    }                          \
  } while (false)
// LCOV_EXCL_STOP
#elif defined(_MSC_VER)
#define AMC_ASSUME(cond) __assume(cond)
#else
#define AMC_ASSUME(cond) static_cast<void>(0)
#endif