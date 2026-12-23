#pragma once

// Internal implementation details of amc::HashTable (included by hashtable.hpp, which undefines the
// AMC_HASHTABLE_* helper macros at the end).

#include "config.hpp"

#ifndef AMC_CXX17
#error "The amc hash containers (HashMap, HashSet, FlatHashMap, FlatHashSet, SmallHashMap, SmallHashSet) need C++17"
#endif

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

#ifdef _MSC_VER
#include <intrin.h>
#endif

// SIMD fingerprint matching (undefined at the end of hashtable.hpp); falls back to 64-bit word ops.
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define AMC_HASHTABLE_SSE2 1
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#define AMC_HASHTABLE_NEON 1
#include <arm_neon.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
#define AMC_HASHTABLE_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define AMC_HASHTABLE_ASAN 1
#endif
#endif

// Force-inline home-group fast paths; keep overflow/growth cold paths out of line without taking references to
// register-held arguments. Disabled in debug builds, under ASan, or when AMC_NO_FORCE_INLINE is defined.
// AMC_HASHTABLE_INLINE_LAMBDA, after the parameters of a per-element loop lambda, forces its call operator inline in
// the same builds so GCC does not leave hot growth/indexing lambdas out of line. Empty for MSVC.
#if (defined(__GNUC__) || defined(__clang__)) && defined(__OPTIMIZE__) && !defined(AMC_HASHTABLE_ASAN) && \
    !defined(AMC_NO_FORCE_INLINE)
#define AMC_HASHTABLE_INLINE inline __attribute__((always_inline))
#define AMC_HASHTABLE_INLINE_LAMBDA __attribute__((always_inline))
#define AMC_HASHTABLE_NOINLINE __attribute__((noinline))
#elif defined(__GNUC__) || defined(__clang__)
#define AMC_HASHTABLE_INLINE inline
#define AMC_HASHTABLE_INLINE_LAMBDA
#define AMC_HASHTABLE_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER) && !defined(_DEBUG) && !defined(AMC_HASHTABLE_ASAN) && !defined(AMC_NO_FORCE_INLINE)
#define AMC_HASHTABLE_INLINE __forceinline
#define AMC_HASHTABLE_INLINE_LAMBDA
#define AMC_HASHTABLE_NOINLINE __declspec(noinline)
#elif defined(_MSC_VER)
#define AMC_HASHTABLE_INLINE inline
#define AMC_HASHTABLE_INLINE_LAMBDA
#define AMC_HASHTABLE_NOINLINE __declspec(noinline)
#else
#define AMC_HASHTABLE_INLINE inline
#define AMC_HASHTABLE_INLINE_LAMBDA
#define AMC_HASHTABLE_NOINLINE
#endif

// Always inline prefetch-only helpers so compilers cannot drop calls whose only effect is a prefetch.
#if (defined(__GNUC__) || defined(__clang__)) && defined(__OPTIMIZE__)
#define AMC_HASHTABLE_PREFETCH_INLINE inline __attribute__((always_inline))
#else
#define AMC_HASHTABLE_PREFETCH_INLINE inline
#endif

// AMC_HASHTABLE_INLINE with Clang only, for flat erase(it): avoids out-of-line calls in erase-while-iterating loops
// under Clang, while GCC already inlines it without forcing (which would bloat dense erase(it)).
#if defined(__clang__)
#define AMC_HASHTABLE_CLANG_INLINE AMC_HASHTABLE_INLINE
#else
#define AMC_HASHTABLE_CLANG_INLINE inline
#endif

// Allows eliminating SkipHoles calls when erase(it)'s returned iterator is discarded.
#if defined(__GNUC__) || defined(__clang__)
#define AMC_HASHTABLE_PURE __attribute__((pure))
#else
#define AMC_HASHTABLE_PURE
#endif

// Hole links in dense storage live in poisoned slots under ASan (see TableSizing::LinkOf).
#ifdef AMC_ASAN_ANNOTATIONS
#define AMC_HASHTABLE_LINK_OF(s) LinkOf(s)
#define AMC_HASHTABLE_SET_LINK(s, next) SetLink(s, next)
#if defined(_MSC_VER) && !defined(__clang__)
#define AMC_HASHTABLE_NO_ASAN __declspec(no_sanitize_address) __declspec(noinline)
#else
#define AMC_HASHTABLE_NO_ASAN __attribute__((no_sanitize_address, noinline))
#endif
#else
#define AMC_HASHTABLE_LINK_OF(s) (s).e.nextFree
#define AMC_HASHTABLE_SET_LINK(s, next) (s).e.nextFree = (next)
#define AMC_HASHTABLE_NO_ASAN
#endif

#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
#define AMC_HASHTABLE_CHECKS(...) __VA_ARGS__
#else
#define AMC_HASHTABLE_CHECKS(...)
#endif

#include "allocator.hpp"
#include "hasreallocate.hpp"
#include "isdetected.hpp"
#include "memory.hpp"
#include "setnode.hpp"
#include "type_traits.hpp"

namespace amc {

inline namespace AMC_HASHTABLE_ABI_NAMESPACE {

namespace hash_details {

[[noreturn]] AMC_HASHTABLE_NOINLINE inline void ThrowMaxSizeExceeded() {
  AMC_THROW(std::overflow_error("Attempt to use more elements than max_size(). Use a larger size_type"));
}

/// 128-bit product of 'a' and 'b' folded to 64 bits via XOR of its halves (wyhash 'mum' mix).
inline std::uint64_t MulFold(std::uint64_t a, std::uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
  __extension__ typedef unsigned __int128 UInt128;
  const UInt128 product = static_cast<UInt128>(a) * b;
  return static_cast<std::uint64_t>(product) ^ static_cast<std::uint64_t>(product >> 64U);
#elif defined(_MSC_VER) && defined(_M_X64)
  std::uint64_t high;
  const std::uint64_t low = _umul128(a, b, &high);
  return low ^ high;
#elif defined(_MSC_VER) && defined(_M_ARM64)
  return (a * b) ^ __umulh(a, b);
#else
  // Product of the 32 bits halves (32-bit platforms)
  const std::uint64_t aLow = a & 0xFFFFFFFFU;
  const std::uint64_t aHigh = a >> 32U;
  const std::uint64_t bLow = b & 0xFFFFFFFFU;
  const std::uint64_t bHigh = b >> 32U;
  const std::uint64_t lowLow = aLow * bLow;
  const std::uint64_t lowHigh = aLow * bHigh;
  const std::uint64_t highLow = aHigh * bLow;
  const std::uint64_t mid = (lowLow >> 32U) + (lowHigh & 0xFFFFFFFFU) + (highLow & 0xFFFFFFFFU);
  const std::uint64_t low = (mid << 32U) | (lowLow & 0xFFFFFFFFU);
  const std::uint64_t high = aHigh * bHigh + (lowHigh >> 32U) + (highLow >> 32U) + (mid >> 32U);
  return low ^ high;
#endif
}

/// Evaluates Hash::is_avalanching: uses T::value if present, otherwise true (e.g. 'using is_avalanching = void;').
template <class T, class = void>
struct AvalanchingValue : std::true_type {};

template <class T>
struct AvalanchingValue<T, std::void_t<decltype(T::value)>> : std::bool_constant<static_cast<bool>(T::value)> {};

template <class Hash, class = void>
struct IsAvalanching : std::false_type {};

template <class Hash>
struct IsAvalanching<Hash, std::void_t<typename Hash::is_avalanching>>
    : AvalanchingValue<typename Hash::is_avalanching> {};

inline constexpr std::uint64_t kMixMultiplier = 0x9E3779B97F4A7C15ULL;
inline constexpr std::uint64_t kSpreadMultiplier = 0x9DDFEA08EB382D69ULL;

/// Tests only: bypasses salting and mixing so tests can control home groups and fingerprints directly.
struct HashUsedAsIs {};

/// Flat tables always salt and mix (they iterate in home-group order); dense tables skip both for is_avalanching
/// hashes (they iterate in allocation order).
template <class Hash, bool kFlat>
inline constexpr bool kSaltsHash =
    !std::is_base_of<HashUsedAsIs, Hash>::value && (kFlat || !IsAvalanching<Hash>::value);

/// Produces the 64-bit internal hash from a user hash 'h' and 64-bit spread salt:
/// - flat + is_avalanching (64-bit): multiplies by an odd multiplier drawn from the spread salt (2 spreadSalt +
///   kMixMultiplier, odd for every salt) and swaps the halves of the product, so that tables have unrelated home groups
///   (no clustering when inserting from a flat table's iteration order) without the 128-bit multiplication of the
///   other salted hashes;
/// - other salted: MulFold(h ^ spreadSalt, kMixMultiplier) for full 128-bit mixing of non-avalanching hashes;
/// - dense + is_avalanching: rotates right by 24 bits (or spreads on 32-bit) to decouple from low-bit sharding and
///   high-bit tables without paying a full mix;
/// - HashUsedAsIs: unchanged.
template <class Hash, bool kFlat = true, class Result>
inline std::uint64_t MixHash(Result h, [[maybe_unused]] std::uint64_t spreadSalt) noexcept {
  if constexpr (kSaltsHash<Hash, kFlat>) {
    if constexpr (kFlat && IsAvalanching<Hash>::value && sizeof(Result) >= sizeof(std::uint64_t)) {
      const std::uint64_t p = static_cast<std::uint64_t>(h) * ((spreadSalt << 1U) + kMixMultiplier);
      return (p >> 32U) | (p << 32U);
    } else {
      return MulFold(static_cast<std::uint64_t>(h) ^ spreadSalt, kMixMultiplier);
    }
  } else {
    if constexpr (sizeof(Result) < sizeof(std::uint64_t)) {
      return static_cast<std::uint64_t>(h) * kSpreadMultiplier;
    } else if constexpr (std::is_base_of<HashUsedAsIs, Hash>::value) {
      return static_cast<std::uint64_t>(h);
    } else {
      const auto v = static_cast<std::uint64_t>(h);
      return (v >> 24U) | (v << 40U);
    }
  }
}

constexpr std::uint64_t SpreadSalt(std::uint16_t salt) noexcept { return std::uint64_t{salt} * kSpreadMultiplier; }

struct SaltSequence {
  std::uint64_t count = 0;  // (sequence index + 1) << 32 | draws in this thread; 0 before first draw
};

inline SaltSequence& ThreadSaltSequence() noexcept {
  thread_local SaltSequence sequence;
  return sequence;
}

AMC_HASHTABLE_NOINLINE inline std::uint64_t NewSaltSequence() noexcept {
  static std::atomic<std::uint32_t> nbSequences{0};
  return std::uint64_t{nbSequences.fetch_add(1U, std::memory_order_relaxed)} + 1U;
}

/// Draws a non-zero per-table salt from a deterministic per-thread sequence seeded by a global atomic counter.
inline std::uint16_t NextSalt() noexcept {
  SaltSequence& sequence = ThreadSaltSequence();
  if (sequence.count == 0) {
    sequence.count = NewSaltSequence() << 32U;
  }
  ++sequence.count;
  const auto salt = static_cast<std::uint16_t>(MulFold(sequence.count, kMixMultiplier) >> 48U);
  return salt != 0 ? salt : std::uint16_t{1};
}

/// Cheap replacement salt for a moved-from or emptied table (odd step avoids NextSalt's TLS access).
inline std::uint16_t SaltAfterMove(std::uint16_t salt) noexcept { return static_cast<std::uint16_t>(salt + 0x9E37U); }

inline constexpr std::size_t kGroupLanes = 12;
inline constexpr std::size_t kIndexPosStride = 16;  // group * 16 + lane (power-of-two stride)
inline constexpr std::size_t kCountersByte = 12;
/// Byte of the sentinel ending the iterations of the flat storage, never a fingerprint of the flat storage.
inline constexpr std::uint8_t kFlatEndByte = 1;

// A fingerprint as the lookups load it: 4 times in a word, which SSE2 broadcasts with a single shuffle, or a byte. A
// macro, as no declaration may depend on AVX2: a program may mix units with and without it, or import the module.
#if defined(AMC_HASHTABLE_SSE2) && !defined(__AVX2__)
#define AMC_HASHTABLE_FINGERPRINT_WORD std::uint32_t
#else
#define AMC_HASHTABLE_FINGERPRINT_WORD std::uint8_t
#endif

/// The fingerprint of each high byte of a hash (see FingerprintOf).
template <class Word>
struct FingerprintTable {
  Word words[256];
};

template <bool kFlat, class Word>
constexpr FingerprintTable<Word> MakeFingerprintTable() noexcept {
  constexpr auto kOnes = static_cast<Word>(std::numeric_limits<Word>::max() / 255U);  // 1 in each byte
  FingerprintTable<Word> table{};
  for (std::size_t i = 0; i < 256U; ++i) {
    table.words[i] = static_cast<Word>(i * kOnes);
  }
  table.words[0] = static_cast<Word>(8U * kOnes);
  if constexpr (kFlat) {
    table.words[kFlatEndByte] = static_cast<Word>(9U * kOnes);
  }
  return table;
}

template <bool kFlat, class Word>
inline constexpr FingerprintTable<Word> kFingerprintTable = MakeFingerprintTable<kFlat, Word>();

/// High byte of 'h', mapping 0 (empty slot) to 8 and, in flat storage, kFlatEndByte to 9 so both keep their 3-bit
/// class. Read from a lookup table rather than computed with branches to keep cached lookups fast.
template <bool kFlat = false>
inline std::uint8_t FingerprintOf(std::uint64_t h) noexcept {
  return static_cast<std::uint8_t>(kFingerprintTable<kFlat, AMC_HASHTABLE_FINGERPRINT_WORD>.words[h >> 56U]);
}

inline unsigned int CounterShift(std::uint8_t fingerprint) noexcept { return (fingerprint & 7U) * 4U; }

/// Number of trailing zero bits of non-zero 'x'.
inline unsigned int CountTrailingZeros(std::uint64_t x) noexcept {
#if defined(__GNUC__) || defined(__clang__)
  return static_cast<unsigned int>(__builtin_ctzll(x));
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
  unsigned long idx;
  _BitScanForward64(&idx, x);
  return static_cast<unsigned int>(idx);
#else
  unsigned long idx;
  if (_BitScanForward(&idx, static_cast<unsigned long>(x))) {
    return static_cast<unsigned int>(idx);
  }
  _BitScanForward(&idx, static_cast<unsigned long>(x >> 32U));
  return static_cast<unsigned int>(idx) + 32U;
#endif
}

#ifdef AMC_HASHTABLE_NEON
/// NEON has no movemask; matching sets one bit per 4-bit nibble.
using LaneMask = std::uint64_t;
inline constexpr unsigned int kLaneStride = 4;
inline constexpr LaneMask kGroupLanesMask = 0x0000111111111111ULL;
#else
using LaneMask = std::uint32_t;
inline constexpr unsigned int kLaneStride = 1;
inline constexpr LaneMask kGroupLanesMask = 0x0FFFU;
#endif

/// Whether a lane is set in 'm', which may have bits above the lanes, except with NEON (Group::matchTopByte).
inline bool AnyLane(LaneMask m) noexcept { return (kLaneStride == 1 ? m & kGroupLanesMask : m) != 0; }

/// Bitmask (bits 0..7) of zero bytes in 'x', without cross-byte borrows.
inline std::uint32_t MatchZeroBytes(std::uint64_t x) noexcept {
  constexpr std::uint64_t kLows = 0x7F7F7F7F7F7F7F7FULL;
  constexpr std::uint64_t kHighs = 0x8080808080808080ULL;
  const std::uint64_t zeros = ~(((x & kLows) + kLows) | x) & kHighs;

  return static_cast<std::uint32_t>(((zeros >> 7U) * 0x0102040810204080ULL) >> 56U);
}

inline std::uint64_t LoadBytes(const std::uint8_t* pBytes) noexcept {
  std::uint64_t word;
  std::memcpy(&word, pBytes, sizeof(word));
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  word = __builtin_bswap64(word);
#endif
  return word;
}

/// Portable 16-byte match against 'b' using two 64-bit word loads.
inline std::uint32_t MatchByteWords(const std::uint8_t* pBytes, std::uint8_t b) noexcept {
  const std::uint64_t broadcast = static_cast<std::uint64_t>(b) * 0x0101010101010101ULL;
  return MatchZeroBytes(LoadBytes(pBytes) ^ broadcast) | (MatchZeroBytes(LoadBytes(pBytes + 8) ^ broadcast) << 8U);
}

/// First slot index in a non-empty lane mask (64-bit index avoids zero-extension on pointer arithmetic).
inline std::size_t FirstLaneIndex(LaneMask lanes) noexcept {
#if (defined(__x86_64__) || defined(__i386__)) && defined(__GNUC__) && !defined(AMC_HASHTABLE_ASAN)
  // Break false dependency on the destination register of tzcnt; skipped under ASan so locals stay on the fake stack.
  std::size_t lane;
  __asm__("xor{l} %k0, %k0\n\ttzcnt{l} {%1, %k0|%k0, %1}" : "=&r"(lane) : "r"(lanes) : "cc");
  return lane;
#else
  const unsigned int bit = CountTrailingZeros(lanes);
#if defined(__clang__)
  // Lets Clang index 4-byte dense positions directly from the NEON bit offset without shifting.
  AMC_ASSUME(bit % kLaneStride == 0);
#endif
  return bit / kLaneStride;
#endif
}

/// First slot index in a non-empty lane mask.
inline unsigned int FirstLane(LaneMask lanes) noexcept { return static_cast<unsigned int>(FirstLaneIndex(lanes)); }

/// 'lanes' without its first lane.
inline LaneMask WithoutFirstLane(LaneMask lanes) noexcept {
#if defined(__BMI__) && (defined(__x86_64__) || defined(__i386__)) && defined(__GNUC__) && !defined(AMC_HASHTABLE_ASAN)
  // Zen 5's blsr depends on its destination register, as tzcnt (FirstLaneIndex): zero it first.
  LaneMask after;
  __asm__("xor{l} %k0, %k0\n\tblsr{l} {%1, %k0|%k0, %1}" : "=&r"(after) : "r"(lanes) : "cc");
  return after;
#else
  return lanes & (lanes - 1U);
#endif
}

/// Lane mask for [first, first + count), with first + count <= 12.
inline LaneMask LanesMask(unsigned int first, unsigned int count) noexcept {
  const LaneMask lanes = kLaneStride == 1 ? ~LaneMask{0} : static_cast<LaneMask>(0x1111111111111111ULL);
  const unsigned int nbBits = count * kLaneStride;
  const LaneMask low = nbBits >= sizeof(LaneMask) * 8U ? ~LaneMask{0} : (LaneMask{1} << nbBits) - 1U;

  return (low & lanes) << (first * kLaneStride);
}

/// Number of set lanes in 'lanes'; SWAR fallback avoids libgcc calls when POPCNT is unavailable.
inline unsigned int LaneCount(LaneMask lanes) noexcept {
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__POPCNT__) || defined(__aarch64__))
  return static_cast<unsigned int>(__builtin_popcountll(lanes));
#else
  std::uint64_t x = lanes;
  x -= (x >> 1U) & 0x5555555555555555ULL;
  x = (x & 0x3333333333333333ULL) + ((x >> 2U) & 0x3333333333333333ULL);
  x = (x + (x >> 4U)) & 0x0F0F0F0F0F0F0F0FULL;
  return static_cast<unsigned int>((x * 0x0101010101010101ULL) >> 56U);
#endif
}

// Iterators and occupancyByteOf step across groups via std::uint8_t pointers, which requires unsigned char aliasing.
static_assert(std::is_same_v<std::uint8_t, unsigned char>, "std::uint8_t should be unsigned char");

#if defined(AMC_HASHTABLE_SSE2)
/// Per-lane 16-byte masks (0xFF at lane, 0 elsewhere) for 16-byte aligned group-header updates (Group::setLane):
/// avoids store-forwarding stalls against the 16-byte loads of subsequent insertions into the same group.
struct alignas(16) LaneMaskTable {
  std::uint8_t rows[kGroupLanes][16];
};

inline constexpr LaneMaskTable kLaneMaskTable = []() noexcept {
  LaneMaskTable table{};
  for (std::size_t lane = 0; lane < kGroupLanes; ++lane) {
    table.rows[lane][lane] = 0xFFU;
  }
  return table;
}();
#endif

/**
 * 16-byte index group header: 12 8-bit fingerprints (0 = empty) followed by 8 4-bit overflow counters (one per 3-bit
 * fingerprint class). Counters are exact until saturating at 15, after which they act as upper bounds and lost
 * decrements lower the growth threshold instead (see HashTable::uncommitIndexPos).
 */
class alignas(16) Group {
 public:
  std::uint32_t counters() const noexcept { return DecodeCounters(bytes); }

  void setCounters(std::uint32_t counters) noexcept {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    counters = __builtin_bswap32(counters);
#endif
    std::memcpy(bytes + kCountersByte, &counters, sizeof(counters));
  }

  unsigned int counter(std::uint8_t fingerprint) const noexcept {
    return (counters() >> CounterShift(fingerprint)) & 0xFU;
  }

  /// Scalar load of the overflow counter under NEON so the compiler avoids extracting it from the SIMD register, and
  /// with Clang so that a hit does not load it; skipped under ASan so locals stay on the fake stack.
  unsigned int counterFromMemory(std::uint8_t fingerprint) const noexcept {
#if (defined(AMC_HASHTABLE_NEON) || defined(__clang__)) && defined(__GNUC__) && !defined(AMC_HASHTABLE_ASAN)
    const std::uint8_t* pBytes = bytes;
    __asm__("" : "+r"(pBytes));
    return (DecodeCounters(pBytes) >> CounterShift(fingerprint)) & 0xFU;
#else
    return counter(fingerprint);
#endif
  }

  void incrementCounter(std::uint8_t fingerprint) noexcept {
    const std::uint32_t countersVal = counters();
    if (((countersVal >> CounterShift(fingerprint)) & 0xFU) != kSaturatedCounter) {
      setCounters(countersVal + (1U << CounterShift(fingerprint)));
    }
  }

  /// Returns false without modifying the counter when already saturated.
  bool decrementCounter(std::uint8_t fingerprint) noexcept {
    const std::uint32_t countersVal = counters();
    const unsigned int counter = (countersVal >> CounterShift(fingerprint)) & 0xFU;
    if (counter == kSaturatedCounter) {
      return false;
    }
    // an exact counter counts the element whose erasure walks past this group
    assert(counter != 0 && "overflow counter already zero: did the hash of the key change?");

    setCounters(countersVal - (1U << CounterShift(fingerprint)));

    return true;
  }

  LaneMask matchBytes(std::uint8_t b) const noexcept {
#if defined(AMC_HASHTABLE_SSE2)
    const __m128i data = _mm_load_si128(reinterpret_cast<const __m128i*>(bytes));
    return static_cast<std::uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(data, _mm_set1_epi8(static_cast<char>(b)))));
#elif defined(AMC_HASHTABLE_NEON)
    const uint8x16_t cmp = vceqq_u8(vld1q_u8(bytes), vdupq_n_u8(b));
    const uint8x8_t nibbles = vshrn_n_u16(vreinterpretq_u16_u8(cmp), 4);
    return vget_lane_u64(vreinterpret_u64_u8(nibbles), 0) & 0x1111111111111111ULL;
#else
    return MatchByteWords(bytes, b);
#endif
  }

  LaneMask matchFingerprint(std::uint8_t fingerprint) const noexcept {
    return matchBytes(fingerprint) & kGroupLanesMask;
  }

  /// matchFingerprint of the high byte 'topByte' of a hash, with any bits above the lanes except with NEON: AnyLane
  /// tests the lanes without writing a register, and the first lane is the same.
  template <bool kFlat>
  LaneMask matchTopByte(std::uint8_t topByte) const noexcept {
    const auto word = kFingerprintTable<kFlat, AMC_HASHTABLE_FINGERPRINT_WORD>.words[topByte];
#if defined(AMC_HASHTABLE_SSE2)
    if constexpr (sizeof(word) == sizeof(std::uint32_t)) {
      const __m128i data = _mm_load_si128(reinterpret_cast<const __m128i*>(bytes));
      const __m128i cmp = _mm_cmpeq_epi8(data, _mm_set1_epi32(static_cast<int>(word)));
      return static_cast<std::uint32_t>(_mm_movemask_epi8(cmp));
    } else {
      return matchBytes(static_cast<std::uint8_t>(word));
    }
#else
    return kLaneStride == 1 ? matchBytes(word) : matchFingerprint(word);
#endif
  }

  LaneMask matchEmpty() const noexcept { return matchBytes(0) & kGroupLanesMask; }

  LaneMask matchFull() const noexcept { return ~matchBytes(0) & kGroupLanesMask; }

  /// Cached group header and broadcast fingerprint for full-width updates (SSE2; empty on other targets).
  struct Loaded {
#if defined(AMC_HASHTABLE_SSE2)
    __m128i header;
    __m128i fp;
#endif
  };

  /// Loads the group header once and matches 'fingerprint'; pairs with matchEmpty(loaded) and setLane(loaded, ...).
  AMC_HASHTABLE_INLINE LaneMask loadAndMatch(std::uint8_t fingerprint, [[maybe_unused]] Loaded& loaded) const noexcept {
#if defined(AMC_HASHTABLE_SSE2)
    loaded.header = _mm_load_si128(reinterpret_cast<const __m128i*>(bytes));
    loaded.fp = _mm_set1_epi8(static_cast<char>(fingerprint));
    return static_cast<std::uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(loaded.header, loaded.fp))) & kGroupLanesMask;
#else
    return matchFingerprint(fingerprint);
#endif
  }

  /// Empty lanes of a header previously loaded by loadAndMatch().
  AMC_HASHTABLE_INLINE LaneMask matchEmpty([[maybe_unused]] const Loaded& loaded) const noexcept {
#if defined(AMC_HASHTABLE_SSE2)
    return static_cast<std::uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(loaded.header, _mm_setzero_si128()))) &
           kGroupLanesMask;
#else
    return matchEmpty();
#endif
  }

  /// Writes 'fingerprint' into empty 'lane' using the loaded header (16-byte aligned store on SSE2, byte otherwise).
  AMC_HASHTABLE_INLINE void setLane([[maybe_unused]] const Loaded& loaded, std::size_t lane,
                                    [[maybe_unused]] std::uint8_t fingerprint) noexcept {
#if defined(AMC_HASHTABLE_SSE2)
    const __m128i laneMask = _mm_load_si128(reinterpret_cast<const __m128i*>(kLaneMaskTable.rows[lane]));
    _mm_store_si128(reinterpret_cast<__m128i*>(bytes), _mm_or_si128(loaded.header, _mm_and_si128(loaded.fp, laneMask)));
#else
    bytes[lane] = fingerprint;
#endif
  }

  std::uint8_t bytes[16];

 private:
  /// Little-endian word of bytes 12 to 15, read and written by memcpy: MSVC reads and writes them byte by byte when
  /// they are composed with shifts.
  static std::uint32_t DecodeCounters(const std::uint8_t* pBytes) noexcept {
    std::uint32_t counters;
    std::memcpy(&counters, pBytes + kCountersByte, sizeof(counters));
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    counters = __builtin_bswap32(counters);
#endif
    return counters;
  }

  static constexpr unsigned int kSaturatedCounter = 15;
};

/// Dense occupancy byte values: 0 = hole/unused, kAliveByte = occupied, kEndByte = sentinel past last used position.
inline constexpr std::uint8_t kAliveByte = 1;
inline constexpr std::uint8_t kEndByte = 2;
/// The occupancy bytes of a new last position: the element, then the end sentinel.
inline constexpr std::uint8_t kAliveEndBytes[]{kAliveByte, kEndByte};

/// Distance from a zero occupancy byte 'pByte' to the next non-zero byte (element or kEndByte). Scans 8-byte-aligned
/// words: occupancy arrays are 8-byte aligned and 8-byte padded, so aligning down stays strictly inside the array.
AMC_HASHTABLE_PURE inline std::size_t SkipHoles(const std::uint8_t* pByte) noexcept {
  const auto mis = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(pByte) & 7U);
  const std::uint8_t* pWord = pByte - mis;

  std::uint64_t word = LoadBytes(pWord) >> (mis * 8U);
  if (word != 0) {
    return CountTrailingZeros(word) / 8U;
  }

  pWord += 8;

  word = LoadBytes(pWord);
  while (word == 0) {
    pWord += 8;
    word = LoadBytes(pWord);
  }

  return static_cast<std::size_t>(pWord - pByte) + (CountTrailingZeros(word) / 8U);
}

/// True when std::pair<Key, T> and std::pair<const Key, T> share layout (common initial sequence), allowing elements to
/// be constructed as std::pair<Key, T> and moved from without casting away const.
template <class Key, class T,
          bool = std::is_standard_layout<std::pair<Key, T>>::value &&
                 std::is_standard_layout<std::pair<const Key, T>>::value>
struct IsPairLayoutCompatible : std::false_type {};

template <class Key, class T>
struct PairLayout {
  using Pair = std::pair<Key, T>;
  using ConstPair = std::pair<const Key, T>;

  static constexpr bool kCompatible = sizeof(Pair) == sizeof(ConstPair) && alignof(Pair) == alignof(ConstPair) &&
                                      offsetof(Pair, first) == offsetof(ConstPair, first) &&
                                      offsetof(Pair, second) == offsetof(ConstPair, second);
};

template <class Key, class T>
struct IsPairLayoutCompatible<Key, T, true> : std::bool_constant<PairLayout<Key, T>::kCompatible> {};

/// Separate from MutableOf/ElementsRelocatable so the mapped type may remain incomplete at declaration.
template <class Key, class T>
struct ElementTypes {
  using value_type = std::pair<const Key, T>;

  static const Key& KeyOf(const value_type& v) noexcept { return v.first; }

  template <class V>
  static const Key& KeyOfArg(const V& v) noexcept {
    static_assert(std::is_same<std::remove_cv_t<typename V::first_type>, Key>::value, "not a key of type Key");
    return v.first;
  }

  /// operator== of the mapped values of two elements.
  static bool MappedEqual(const value_type& lhs, const value_type& rhs) {
    return static_cast<bool>(lhs.second == rhs.second);
  }
};

template <class Key>
struct ElementTypes<Key, void> {
  using value_type = Key;

  static const Key& KeyOf(const Key& k) noexcept { return k; }

  template <class V>
  static const Key& KeyOfArg(const V& v) noexcept {
    static_assert(std::is_same<std::remove_cv_t<V>, Key>::value, "not a key of type Key");
    return v;
  }

  /// A set has no mapped values.
  static constexpr bool MappedEqual(const Key&, const Key&) noexcept { return true; }
};

/// Tells whether 'KeyEqual' compares keys of type 'Key' with their operator==, as the operator== of the elements does:
/// std::equal_to of 'Key' (whose specializations return x == y, as the standard requires) or transparent, and
/// std::ranges::equal_to.
template <class KeyEqual, class Key>
struct ComparesWithEqualityOperator : std::false_type {};

template <class Key>
struct ComparesWithEqualityOperator<std::equal_to<Key>, Key> : std::true_type {};

template <class Key>
struct ComparesWithEqualityOperator<std::equal_to<>, Key> : std::true_type {};

#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
template <class Key>
struct ComparesWithEqualityOperator<std::ranges::equal_to, Key> : std::true_type {};
#endif

/// std::equal_to<Key>::operator() is not declared noexcept in the standard even when Key == Key cannot throw.
template <class KeyEqual, class Key>
constexpr bool KeyEqualNothrow() noexcept {
  if constexpr (ComparesWithEqualityOperator<KeyEqual, Key>::value) {
    return noexcept(std::declval<const Key&>() == std::declval<const Key&>());
  } else {
    return std::is_nothrow_invocable<const KeyEqual&, const Key&, const Key&>::value;
  }
}

/// operator== of an element and of the one found under its key in another table. A KeyEqual comparing with operator==
/// has compared the keys already, in the same order: only the mapped values are left (nothing for a set).
template <class KeyEqual, class Key, class T>
AMC_HASHTABLE_INLINE bool EqualsFound(const typename ElementTypes<Key, T>::value_type& v,
                                      const typename ElementTypes<Key, T>::value_type& found) {
  if constexpr (ComparesWithEqualityOperator<KeyEqual, Key>::value) {
    return ElementTypes<Key, T>::MappedEqual(v, found);
  } else {
    return static_cast<bool>(v == found);
  }
}

template <class Key, class T>
struct MutableOf {
  using type = typename std::conditional<IsPairLayoutCompatible<Key, T>::value, std::pair<Key, T>,
                                         std::pair<const Key, T>>::type;
};

template <class Key>
struct MutableOf<Key, void> {
  using type = Key;
};

template <class Key, class T>
struct ElementsRelocatable
    : std::bool_constant<is_trivially_relocatable<Key>::value && is_trivially_relocatable<T>::value> {};

template <class Key>
struct ElementsRelocatable<Key, void> : std::bool_constant<is_trivially_relocatable<Key>::value> {};

template <class Key, class T>
struct FlatElements : std::bool_constant<ElementsRelocatable<Key, T>::value &&
                                         alignof(typename ElementTypes<Key, T>::value_type) <= 64U> {};

template <class Key, class T>
struct NothrowMovableElements : std::is_nothrow_move_constructible<typename MutableOf<Key, T>::type> {};

/// Short-circuits on N == 0 so incomplete mapped types are not inspected at declaration.
template <class Key, class T, std::uintmax_t N>
struct InlineMovesNothrow
    : std::disjunction<std::bool_constant<N == 0>, ElementsRelocatable<Key, T>, NothrowMovableElements<Key, T>> {};

template <class Key, class T, class Hash, class KeyEqual, class Alloc, std::uintmax_t N>
struct TableRelocatable
    : std::bool_constant<is_trivially_relocatable<Hash>::value && is_trivially_relocatable<KeyEqual>::value &&
                         is_trivially_relocatable<Alloc>::value &&
                         std::disjunction<std::bool_constant<N == 0>, ElementsRelocatable<Key, T>>::value> {};

#ifdef AMC_ASAN_ANNOTATIONS
inline constexpr bool kAsanAnnotations = true;

/// Copies 'n' poisoned bytes from 'pSrc' to 'pDst' without unpoisoning 'pSrc'.
/// Volatile prevents the optimizer from turning the loop into a call to memcpy, which ASan intercepts.
AMC_HASHTABLE_NO_ASAN inline void CopyPoisonedRun(unsigned char* pDst, const unsigned char* pSrc,
                                                  std::size_t n) noexcept {
  const volatile unsigned char* pVolSrc = pSrc;
  for (std::size_t i = 0; i < n; ++i) {
    pDst[i] = pVolSrc[i];
  }
}

/// Copies the 'n' bytes of a trivially relocatable slot from 'pSrc' to 'pDst', which do not overlap, propagating
/// poisoned bytes to 'pDst' without unpoisoning 'pSrc'. Used by flat rehash so that a throwing hash leaves the old
/// table's ASan annotations intact (including wrapped containers and adjacent slots).
inline void CopySlotBytesPreservingPoison(void* pDst, const void* pSrc, std::size_t n) noexcept {
  unsigned char* pD = static_cast<unsigned char*>(pDst);
  const unsigned char* pS = static_cast<const unsigned char*>(pSrc);
  const unsigned char* const pEnd = pS + n;
  while (pS != pEnd) {
    const unsigned char* const pRun = static_cast<const unsigned char*>(
        __asan_region_is_poisoned(const_cast<unsigned char*>(pS), static_cast<std::size_t>(pEnd - pS)));
    const std::size_t accessible = static_cast<std::size_t>((pRun == nullptr ? pEnd : pRun) - pS);
    if (accessible != 0U) {
      std::memcpy(pD, pS, accessible);
      pD += accessible;
    }
    if (pRun == nullptr) {
      return;
    }
    const std::size_t rem = static_cast<std::size_t>(pEnd - pRun);
    std::size_t len = 8U - (reinterpret_cast<std::uintptr_t>(pRun) & 7U);
    if (len > rem) {
      len = rem;
    } else {
      while (len < rem && __asan_address_is_poisoned(pRun + len)) {
        const std::size_t step = rem - len;
        len += step < 8U ? step : 8U;
      }
    }
    CopyPoisonedRun(pD, pRun, len);
    __asan_poison_memory_region(pD, len);
    pD += len;
    pS = pRun + len;
  }
}
#else
inline constexpr bool kAsanAnnotations = false;

/// Declared only: referenced in the discarded 'if constexpr (hash_details::kAsanAnnotations)' branch of rehashFlat.
void CopySlotBytesPreservingPoison(void* pDst, const void* pSrc, std::size_t n) noexcept;
#endif

#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
inline constexpr bool kInvalidationChecks = true;

/// Controls whether insertions relocate storage for invalidation checks (kNever/kAlways are for tests).
enum class ChecksPolicy : unsigned char { kSometimes, kNever, kAlways };

inline ChecksPolicy checksPolicy = ChecksPolicy::kSometimes;
#else
inline constexpr bool kInvalidationChecks = false;
#endif

template <class Key, class T, class Hash, class KeyEqual, class Alloc, std::uintmax_t N>
struct AnnotatesInline : std::bool_constant<kAsanAnnotations && N != 0> {};

using memory_details::PoisonBytes;
using memory_details::UnpoisonBytes;

struct TestAccess;

/// True when the allocator constructs elements with placement new, enabling raw-byte copies of trivial elements.
template <class Alloc>
struct ConstructsInPlace : std::false_type {};

template <class T>
struct ConstructsInPlace<std::allocator<T>> : std::true_type {};

template <class T, class BasicAllocator>
struct ConstructsInPlace<BasicAllocatorWrapper<T, BasicAllocator>> : std::true_type {};

template <class Key, class T, class SlotAlloc, bool kFlat>
constexpr bool CanReallocate() noexcept {
  return !kFlat && ElementsRelocatable<Key, T>::value && vec::has_reallocate<SlotAlloc>::value;
}

/// True for map elements whose key is copied (its move may throw) and mapped value moved (it cannot throw, so that
/// undoMove can give it back): the strong guarantee without copying mapped values.
template <class Key, class T>
struct MovesWithKeyCopy
    : std::bool_constant<!std::is_const<T>::value && !ElementsRelocatable<Key, T>::value &&
                         !std::is_nothrow_move_constructible<typename MutableOf<Key, T>::type>::value &&
                         std::is_nothrow_move_constructible<T>::value && std::is_copy_constructible<Key>::value> {};

template <class Key>
struct MovesWithKeyCopy<Key, void> : std::false_type {};

/// True when a throwing move cannot fall back to copying, so a failed relocation must clear the source.
template <class Key, class T>
struct MovesMayCorrupt
    : std::bool_constant<!ElementsRelocatable<Key, T>::value &&
                         !std::is_nothrow_move_constructible<typename MutableOf<Key, T>::type>::value &&
                         !std::is_copy_constructible<typename MutableOf<Key, T>::type>::value &&
                         !MovesWithKeyCopy<Key, T>::value> {};

/// True when extracting/merging a throwing-move map element copies its key (to protect the index) and moves its value.
template <class Key, class T, class M = typename MutableOf<Key, T>::type>
struct CopiesKeyOut
    : std::bool_constant<!std::is_nothrow_move_constructible<M>::value && std::is_copy_constructible<Key>::value &&
                         (!std::is_copy_constructible<M>::value ||
                          (!std::is_const<T>::value && std::is_nothrow_move_constructible<T>::value))> {};

template <class Key, class M>
struct CopiesKeyOut<Key, void, M> : std::false_type {};

/// True when extracting/merging must move a non-copyable key and may throw afterwards (requiring erasure on failure).
template <class Key, class T>
struct MovesKeyOut : std::bool_constant<!std::is_nothrow_move_constructible<typename MutableOf<Key, T>::type>::value &&
                                        !std::is_copy_constructible<typename MutableOf<Key, T>::type>::value &&
                                        !CopiesKeyOut<Key, T>::value> {};

/// True when elements can be copied/moved as raw bytes with memcpy under this allocator.
template <class Key, class T, class Alloc>
constexpr bool CopiesBytes() noexcept {
  using Mutable = typename MutableOf<Key, T>::type;
  return std::is_trivially_copy_constructible<Mutable>::value && std::is_trivially_move_constructible<Mutable>::value &&
         std::is_trivially_destructible<Mutable>::value && ConstructsInPlace<Alloc>::value;
}

/// True for dense elements copied on growth (cannot build aside and copy afterwards without weakening exception
/// safety).
template <class Key, class T, bool kFlat>
struct CopiesOnGrowth
    : std::bool_constant<!kFlat && !ElementsRelocatable<Key, T>::value &&
                         !std::is_nothrow_move_constructible<typename MutableOf<Key, T>::type>::value &&
                         std::is_copy_constructible<typename MutableOf<Key, T>::type>::value &&
                         !MovesWithKeyCopy<Key, T>::value> {};

template <class SlotT>
inline void ReannotateElements([[maybe_unused]] const SlotT* pSlots, [[maybe_unused]] const std::uint8_t* pAlive,
                               [[maybe_unused]] std::size_t endPos) noexcept {
  if constexpr (kAsanAnnotations && !std::is_trivially_copyable<typename SlotT::Mutable>::value) {
    for (std::size_t pos = 0; pos < endPos; ++pos) {
      if (pAlive[pos] != 0) {
        memory_details::ReannotateObjects(std::addressof(pSlots[pos].e.mut), 1U);
      }
    }
  }
}

/// Base of the guards of HashTable.
struct NonCopyable {
  NonCopyable() noexcept = default;
  NonCopyable(const NonCopyable&) = delete;
  NonCopyable& operator=(const NonCopyable&) = delete;
};

/// Pre-mixed (key, hash) pair passed through findInIndex/findOrInsert without rehashing.
template <class Key>
struct HashedKey {
  const Key& key;
  std::uint64_t hash;
};

template <class SlotT>
struct Placement {
  SlotT* pSlot;
  std::size_t indexPos;
};

/// Raw slot storage: constructed/destroyed via 'mut', exposed via 'val', and overlaid with 'nextFree' for dense holes.
template <class Value, class Mutable, class Link>
union ElementStorage {
  ElementStorage() noexcept {}

  ElementStorage(const ElementStorage&) = delete;
  ElementStorage(ElementStorage&&) noexcept = delete;
  ElementStorage& operator=(const ElementStorage&) = delete;
  ElementStorage& operator=(ElementStorage&&) noexcept = delete;

  ~ElementStorage() {}

  Value& value() noexcept { return val; }

  const Value& value() const noexcept { return val; }

  Mutable mut;
  Value val;
  Link nextFree;
};

template <class Value, class Link>
union ElementStorage<Value, Value, Link> {
  ElementStorage() noexcept {}

  ElementStorage(const ElementStorage&) = delete;
  ElementStorage(ElementStorage&&) noexcept = delete;
  ElementStorage& operator=(const ElementStorage&) = delete;
  ElementStorage& operator=(ElementStorage&&) noexcept = delete;

  ~ElementStorage() {}

  Value& value() noexcept { return mut; }

  const Value& value() const noexcept { return mut; }

  Value mut;
  Link nextFree;
};

/// Element slot, optionally prefixed with a cached hash when kHashed is true.
template <class Key, class T, class Link, bool kHashed>
struct Slot {
  using Value = typename ElementTypes<Key, T>::value_type;
  using Mutable = typename MutableOf<Key, T>::type;
  using trivially_relocatable = std::bool_constant<ElementsRelocatable<Key, T>::value>;

  Value& value() noexcept { return e.value(); }

  const Value& value() const noexcept { return e.value(); }

  ElementStorage<Value, Mutable, Link> e;
};

template <class Key, class T, class Link>
struct Slot<Key, T, Link, true> {
  using Value = typename ElementTypes<Key, T>::value_type;
  using Mutable = typename MutableOf<Key, T>::type;
  using trivially_relocatable = std::bool_constant<ElementsRelocatable<Key, T>::value>;

  Value& value() noexcept { return e.value(); }

  const Value& value() const noexcept { return e.value(); }

  std::uint64_t hash = 0;
  ElementStorage<Value, Mutable, Link> e;
};

/// Cached occupied-lane mask of the current group for flat iterators (0 when unknown).
template <bool kFlat>
struct IteratorLanes {};

template <>
struct IteratorLanes<true> {
  LaneMask _lanes = 0;
};

/// Forward iterator holding slot and occupancy-byte pointers. Dense iterators become null at kEndByte; flat iterators
/// get a null slot at the sentinel group (kFlatEndByte, never a fingerprint there) and cache occupied lanes of their
/// group (so any insertion invalidates them). Iterators compare their slots.
template <class SlotT, class Value, bool kFlat, bool IsConst>
class HashIterator : private IteratorLanes<kFlat> {
 private:
  using SlotPtr = typename std::conditional<IsConst, const SlotT*, SlotT*>::type;
  using Lanes = IteratorLanes<kFlat>;

 public:
  using iterator_category = std::forward_iterator_tag;
  using value_type = typename std::remove_const<Value>::type;
  using difference_type = std::ptrdiff_t;
  using pointer = typename std::conditional<IsConst, const Value*, Value*>::type;
  using reference = typename std::conditional<IsConst, const Value&, Value&>::type;

  HashIterator() noexcept = default;

  template <bool C = IsConst, typename std::enable_if<C, bool>::type = true>
  HashIterator(const HashIterator<SlotT, Value, kFlat, false>& o) noexcept
      : Lanes(o), _pSlot(o._pSlot), _pByte(o._pByte) {}

  [[nodiscard]] reference operator*() const noexcept { return _pSlot->value(); }

  [[nodiscard]] pointer operator->() const noexcept { return std::addressof(_pSlot->value()); }

  /// Forced inline so compilers do not call it out of line during flat iteration.
  AMC_HASHTABLE_INLINE HashIterator& operator++() noexcept {
    if constexpr (kFlat) {
      // Fast path: advance by the distance to the next cached lane if it is still occupied.
      const LaneMask lanes = this->_lanes;
      const LaneMask after = WithoutFirstLane(lanes);

      if (AMC_LIKELY(after != 0)) {
        const unsigned int distance = FirstLane(after) - FirstLane(lanes);
        if (AMC_LIKELY(_pByte[distance] != 0)) {
          _pSlot += distance;
          _pByte += distance;
          this->_lanes = after;
          return *this;
        }
      }

      // Slow path: scan forward from the group header (16-byte aligned) for the next occupied slot.
      const auto lane = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(_pByte) & (sizeof(Group) - 1U));
      const std::uint8_t* pGroup = _pByte - lane;

      SlotPtr pRow = _pSlot - lane;
      // Known lanes all passed: none after is occupied (insertions invalidate flat iterators), skip to the next group.
      // Unknown lanes (find) or an erased next lane rescan the group.
      LaneMask full = 0;
      if (lanes == 0 || after != 0) {
        full = (*reinterpret_cast<const Group*>(pGroup)).matchFull() & (~LaneMask{0} << ((lane + 1U) * kLaneStride));
      }
      while (full == 0) {
        pGroup += sizeof(Group);
        pRow += kGroupLanes;
        full = (*reinterpret_cast<const Group*>(pGroup)).matchFull();
      }

      // Not FirstLane: Clang would keep its assembly, and the scan, when the result of erase(it) is discarded.
      const unsigned int next = static_cast<unsigned int>(CountTrailingZeros(full)) / kLaneStride;

      _pByte = pGroup + next;
      _pSlot = *_pByte == kFlatEndByte ? nullptr : pRow + next;

      this->_lanes = full;
    } else {
      ++_pSlot;
      ++_pByte;
      if (AMC_UNLIKELY(*_pByte != kAliveByte)) {
        if (*_pByte == 0) {
          const std::size_t step = SkipHoles(_pByte);
          _pSlot += step;
          _pByte += step;
        }
        if (*_pByte != kAliveByte) {
          _pSlot = nullptr;
          _pByte = nullptr;
        }
      }
    }
    return *this;
  }

  HashIterator operator++(int) noexcept {
    HashIterator it = *this;
    ++*this;
    return it;
  }

  [[nodiscard]] friend bool operator==(const HashIterator& lhs, const HashIterator& rhs) noexcept {
    return lhs._pSlot == rhs._pSlot;
  }
  [[nodiscard]] friend bool operator!=(const HashIterator& lhs, const HashIterator& rhs) noexcept {
    return lhs._pSlot != rhs._pSlot;
  }

 private:
  template <class, class, bool, bool>
  friend class HashIterator;

  template <class, class, class, class, class, class, std::uintmax_t, bool>
  friend class amc::HashTable;

  template <class S, class V, bool kConst>
  friend std::size_t FlatRangeSize(const HashIterator<S, V, true, kConst>& first,
                                   const HashIterator<S, V, true, kConst>& last) noexcept;

  /// Tag of the private constructors, without which {0, 0} would convert to an iterator.
  struct Access {
    explicit Access() = default;
  };

  HashIterator(Access /*unused*/, SlotPtr pSlot, const std::uint8_t* pByte) noexcept : _pSlot(pSlot), _pByte(pByte) {}

  HashIterator(Access /*unused*/, SlotPtr pSlot, const std::uint8_t* pByte, LaneMask lanes) noexcept
      : _pSlot(pSlot), _pByte(pByte) {
    this->_lanes = lanes;
  }

  HashIterator<SlotT, Value, kFlat, false> toMutable() const noexcept {
    using MutableIterator = HashIterator<SlotT, Value, kFlat, false>;
    MutableIterator it(typename MutableIterator::Access{}, const_cast<SlotT*>(_pSlot), _pByte);
    static_cast<Lanes&>(it) = static_cast<const Lanes&>(*this);
    return it;
  }

  SlotPtr _pSlot = nullptr;
  const std::uint8_t* _pByte = nullptr;
};

template <class It>
struct IsFlatTableIterator : std::false_type {};

template <class SlotT, class Value, bool IsConst>
struct IsFlatTableIterator<HashIterator<SlotT, Value, true, IsConst>> : std::true_type {};

/// Functions of the aside tables of swapWithInline, never called: copying the ones of the user may throw.
template <class Key>
struct UnusedHash {
  std::size_t operator()(const Key&) const noexcept { return 0; }
};

template <class Key>
struct UnusedKeyEqual {
  bool operator()(const Key&, const Key&) const noexcept { return false; }
};

/// EBO holder for Hash, KeyEqual and Alloc (falls back to a member for final or non-class types).
template <class T, int kTag, bool kDerive = std::is_class_v<T> && !std::is_final_v<T>>
class EboHolder : private T {
 public:
  EboHolder() = default;

  explicit EboHolder(const T& v) noexcept(std::is_nothrow_copy_constructible_v<T>) : T(v) {}

  T& get() noexcept { return *this; }
  const T& get() const noexcept { return *this; }
};

template <class T, int kTag>
class EboHolder<T, kTag, false> {
 public:
  /// Not '= default' nor 'T _v{}': either changes the deduced noexcept, and can turn is_default_constructible queries
  /// into compile errors for stateful allocators.
  EboHolder() : _v() {}

  explicit EboHolder(const T& v) noexcept(std::is_nothrow_copy_constructible_v<T>) : _v(v) {}

  T& get() noexcept { return _v; }
  const T& get() const noexcept { return _v; }

 private:
  T _v;
};

template <class Hash>
using HashHolder = EboHolder<Hash, 0>;

template <class KeyEqual>
using KeyEqualHolder = EboHolder<KeyEqual, 1>;

template <class Alloc>
using AllocHolder = EboHolder<Alloc, 2, std::is_empty_v<Alloc> && !std::is_final_v<Alloc>>;

template <class T>
struct MappedType {
  using mapped_type = T;
};

template <>
struct MappedType<void> {};

/// Node handle for hash maps, owning at most one element constructed and destroyed via its stored allocator.
template <class Key, class T, class Alloc>
class MapNodeHandle {
 private:
  using AllocTraits = std::allocator_traits<Alloc>;
  using Pair = std::pair<Key, T>;

  /// As for the node handles of the sets (setnode.hpp), the construction of the element by the allocator of the node
  /// is assumed not to throw if the move constructor of the element does not.
  static constexpr bool kNothrowMove = std::is_nothrow_move_constructible<Pair>::value;

 public:
  using key_type = Key;
  using mapped_type = T;
  using allocator_type = Alloc;

  MapNodeHandle() noexcept {}

  MapNodeHandle(const MapNodeHandle&) = delete;

  MapNodeHandle(MapNodeHandle&& o) noexcept(kNothrowMove) {
    if (o._alloc) {
      if constexpr (kNothrowMove) {
        emplace(*o._alloc, std::move(o._s.kv));
      } else {
        _alloc.emplace(*o._alloc);
        AMC_TRY {
          buildFrom(o);
        } AMC_CATCH_ALL {
          _alloc.reset();
          AMC_RETHROW;
        }
      }
      o.reset();
    }
  }

  MapNodeHandle& operator=(const MapNodeHandle&) = delete;

  MapNodeHandle& operator=(MapNodeHandle&& o) noexcept(kNothrowMove) {
    if (this != &o) {
      if (o._alloc) {
        if (_alloc) {
          AllocTraits::destroy(*_alloc, std::addressof(_s.kv));
          if constexpr (AllocTraits::propagate_on_container_move_assignment::value) {
            // copy constructed rather than assigned (only the move assignment must not throw): if the copy throws, this
            // node is left empty, not with an allocator and no element
            _alloc.reset();
            _alloc.emplace(*o._alloc);
          }
        } else {
          _alloc.emplace(*o._alloc);
        }
        if constexpr (kNothrowMove) {
          AllocTraits::construct(*_alloc, std::addressof(_s.kv), std::move(o._s.kv));
        } else {
          AMC_TRY {
            buildFrom(o);
          } AMC_CATCH_ALL {
            _alloc.reset();
            AMC_RETHROW;
          }
        }
        o.reset();
      } else {
        reset();
      }
    }
    return *this;
  }

  ~MapNodeHandle() { reset(); }

  [[nodiscard]] bool empty() const noexcept { return !_alloc.has_value(); }
  [[nodiscard]] explicit operator bool() const noexcept { return _alloc.has_value(); }

  [[nodiscard]] allocator_type get_allocator() const { return *_alloc; }

  [[nodiscard]] key_type& key() const { return _s.kv.first; }
  [[nodiscard]] mapped_type& mapped() const { return _s.kv.second; }

  void swap(MapNodeHandle& o) noexcept(kNothrowMove && amc::is_nothrow_swappable<Pair>::value) {
    if (!o._alloc) {
      o = std::move(*this);
    } else if (!_alloc) {
      *this = std::move(o);
    } else {
      using std::swap;
      swap(_s.kv, o._s.kv);
      if constexpr (AllocTraits::propagate_on_container_swap::value) {
        swap(*_alloc, *o._alloc);
      }
    }
  }

  friend void swap(MapNodeHandle& lhs, MapNodeHandle& rhs) noexcept(noexcept(lhs.swap(rhs))) { lhs.swap(rhs); }

 private:
  template <class, class, class, class, class, class, std::uintmax_t, bool>
  friend class amc::HashTable;

  struct InPlace {};

  /// Node filled by 'fill' (an extraction): built in the object returned by 'extract', it is never moved, which would
  /// copy an element whose move may throw after the element left its table.
  template <class Fill>
  MapNodeHandle(InPlace, Fill&& fill) {
    std::forward<Fill>(fill)(*this);
  }

  /// Copies the key when moving T may throw so 'o' stays intact on exception (std::pair moves first before second).
  void buildFrom(MapNodeHandle& o) {
    if constexpr (!std::is_nothrow_move_constructible<T>::value && std::is_copy_constructible<Key>::value) {
      AllocTraits::construct(*_alloc, std::addressof(_s.kv), std::piecewise_construct,
                             std::forward_as_tuple(std::as_const(o._s.kv.first)),
                             std::forward_as_tuple(std::move(o._s.kv.second)));
    } else {
      AllocTraits::construct(*_alloc, std::addressof(_s.kv), std::move(o._s.kv));
    }
  }

  template <class... Args>
  void emplace(const Alloc& alloc, Args&&... args) {
    _alloc.emplace(alloc);
    AMC_TRY {
      AllocTraits::construct(*_alloc, std::addressof(_s.kv), std::forward<Args>(args)...);
    } AMC_CATCH_ALL {
      _alloc.reset();
      AMC_RETHROW;
    }
  }

  void reset() noexcept {
    if (_alloc) {
      AllocTraits::destroy(*_alloc, std::addressof(_s.kv));
      _alloc.reset();
    }
  }

  union Storage {
    Storage() noexcept {}

    Storage(const Storage&) = delete;
    Storage(Storage&&) noexcept = delete;
    Storage& operator=(const Storage&) = delete;
    Storage& operator=(Storage&&) noexcept = delete;

    ~Storage() {}

    Pair kv;
  };

  /// Mutable because key() and mapped() return non-const references on const node handles.
  mutable Storage _s;
  std::optional<Alloc> _alloc;
};

template <class Key, class T, class Alloc>
struct NodeHandleOf {
  using type = MapNodeHandle<Key, T, Alloc>;
};

template <class Key, class Alloc>
struct NodeHandleOf<Key, void, Alloc> {
  using type = set_details::NodeHandle<Key, Alloc>;
};

template <class T>
using RemoveCvRefT = std::remove_cv_t<std::remove_reference_t<T>>;

/// Matches emplace(key, mapped) without decaying K, so array/function-to-pointer conversions do not bind a reference
/// to a temporary key (see ElementTypes::KeyOfArg).
template <class Key, class... Args>
struct IsKeyAndMapped : std::false_type {};

template <class Key, class K, class M>
struct IsKeyAndMapped<Key, K, M> : std::is_same<Key, RemoveCvRefT<K>> {};

template <class Key, class P>
struct IsPairWithKeyImpl : std::false_type {};

template <class Key, class K, class M>
struct IsPairWithKeyImpl<Key, std::pair<K, M>> : std::is_same<Key, std::remove_cv_t<K>> {};

template <class Key, class P>
struct IsPairWithKeyArg : IsPairWithKeyImpl<Key, RemoveCvRefT<P>> {};

template <class Key, class... Args>
struct IsSingleKey : std::false_type {};

template <class Key, class K>
struct IsSingleKey<Key, K> : std::is_same<Key, RemoveCvRefT<K>> {};

/// Debug-only check that heterogeneous insertions construct a key with the same raw hash as the argument.
template <class Key, class Hash, class K>
constexpr bool ChecksBuiltKey() noexcept {
#ifdef NDEBUG
  return false;
#else
  return std::is_nothrow_invocable_v<const Hash&, const RemoveCvRefT<K>&> &&
         std::is_nothrow_invocable_v<const Hash&, const Key&>;
#endif
}

/// True for small trivially copyable/destructible arguments kept in registers (see HashTable::findOrInsert).
template <class A>
struct IsArgInRegisters : std::bool_constant<std::is_trivially_copy_constructible_v<A> &&
                                             std::is_trivially_destructible_v<A> && sizeof(A) <= 2U * sizeof(void*)> {};

template <class... Ts>
struct IsArgInRegisters<std::tuple<Ts...>> : std::conjunction<IsArgInRegisters<std::decay_t<Ts>>...> {};

template <class... Args>
struct ArgsInRegisters : std::conjunction<IsArgInRegisters<std::decay_t<Args>>...> {};

[[noreturn]] AMC_HASHTABLE_NOINLINE inline void ThrowKeyNotFound() { AMC_THROW(std::out_of_range("Key not found")); }

template <class It>
using IteratorCategoryOf = typename std::iterator_traits<It>::iterator_category;

template <class It>
using IsInputIterator = std::is_convertible<amc::detected_or_t<void, IteratorCategoryOf, It>, std::input_iterator_tag>;

/// The length of [first, last) is known in constant time: a random access iterator, or from C++20 an iterator modeling
/// std::sized_sentinel_for with itself, whose iterator_category may be a lower one, like the iterators of
/// std::views::iota and of a std::views::transform computing its elements (input), or a std::counted_iterator over a
/// forward iterator. The range insertions reserve room for such ranges (see HashTable::insertEstimating).
template <class It>
inline constexpr bool kSizedIterator =
    std::is_base_of<std::random_access_iterator_tag, amc::detected_or_t<void, IteratorCategoryOf, It>>::value
#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
    || std::sized_sentinel_for<It, It>
#endif
    ;

/// Length of [first, last), in constant time for a kSizedIterator (std::distance would iterate the range when the
/// iterator_category of the iterator is not random access).
template <class It>
auto IteratorDistance(const It& first, const It& last) {
#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
  if constexpr (std::sized_sentinel_for<It, It>) {
    return std::ranges::distance(first, last);
  } else {
    return std::distance(first, last);
  }
#else
  return std::distance(first, last);
#endif
}

/// A contiguous iterator other than a pointer (the iterators of std::vector, std::array, std::span, std::string), from
/// C++20: the range insertions pass the addresses of its elements, so that all these ranges share the code of pointers.
template <class It>
inline constexpr bool kUnwrapsToPointer =
#if defined(AMC_CXX20) && defined(__cpp_lib_ranges)
    std::contiguous_iterator<It> && !std::is_pointer<It>::value;
#else
    false;
#endif

/// Address of the first element of a contiguous range of 'count' elements ('first' for a pointer), null if empty:
/// 'first' is then an end iterator, which checked iterators do not dereference.
template <class It, class Count>
auto FirstAddress(const It& first, [[maybe_unused]] Count count) noexcept(noexcept(*first)) {
  if constexpr (std::is_pointer<It>::value) {
    return first;
  } else {
    return count == 0 ? nullptr : std::addressof(*first);
  }
}

/// A scalar, or a std::pair of scalars: built alike from an lvalue and from a const lvalue.
template <class T>
struct IsScalarOrScalarPair : std::is_scalar<T> {};

template <class A, class B>
struct IsScalarOrScalarPair<std::pair<A, B>>
    : std::bool_constant<std::is_scalar<A>::value && std::is_scalar<B>::value> {};

template <class T>
struct IsStdPair : std::false_type {};

template <class A, class B>
struct IsStdPair<std::pair<A, B>> : std::true_type {};

struct NonConstPairSource {};

struct BuiltFromNonConstOnly {
  explicit BuiltFromNonConstOnly(NonConstPairSource&) noexcept {}
};

/// Whether std::pair has a constructor from a non-const lvalue pair, building its members from non-const lvalues
/// (from C++23, P2321R2).
inline constexpr bool kPairBuildsFromNonConstPair =
    std::is_constructible<std::pair<BuiltFromNonConstOnly, int>, std::pair<NonConstPairSource, int>&>::value;

/// True when forward-iterator look-ahead hashing cannot throw and preserves exact insertion order.
template <class Key, class T, class Hash, class It, class Sentinel>
constexpr bool HashesAhead() noexcept {
  using Ref = decltype(*std::declval<It&>());
  if constexpr (std::is_reference<Ref>::value &&
                std::is_convertible<amc::detected_or_t<void, IteratorCategoryOf, It>,
                                    std::forward_iterator_tag>::value &&
                std::is_nothrow_invocable<const Hash&, const Key&>::value && noexcept(*std::declval<It&>()) &&
                noexcept(++std::declval<It&>()) && noexcept(std::declval<It&>() != std::declval<Sentinel&>())) {
    constexpr bool kIsMap = !std::is_void<T>::value;
    return (kIsMap && IsPairWithKeyArg<Key, Ref>::value) || (!kIsMap && IsSingleKey<Key, Ref>::value);
  } else {
    return false;
  }
}

struct alignas(64) CacheLine {
  std::byte bytes[64];
};

/// Static empty index shared by unallocated tables (one empty group followed by the flat sentinel group). Its address
/// is never compared so separate shared libraries may each hold their own copy.
struct alignas(64) EmptyIndex {
  Group groups[8];
};

inline constexpr EmptyIndex kEmptyIndex{{{{0}}, {{kFlatEndByte}}, {{0}}, {{0}}, {{0}}, {{0}}, {{0}}, {{0}}}};

template <class SlotT, class SizeType, bool kFlat>
struct HeapStorage {
  SlotT* pSlots = nullptr;
  SizeType maxSize = 0;
  SizeType mask = 0;
  SizeType cap = 0;
  SizeType first = 0;
};

template <class SlotT, class SizeType>
struct HeapStorage<SlotT, SizeType, true> {
  SlotT* pSlots = nullptr;
  SizeType maxSize = 0;
  SizeType mask = 0;
};

/// Inline storage for SmallHashMap/SmallHashSet; 'alive' is 8-byte aligned and padded for SkipHoles.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // intentional padding for 8-byte alignment of 'alive'
#endif
template <class SlotT, std::uintmax_t N>
struct InlineStorage {
  static constexpr std::size_t kAliveSize = static_cast<std::size_t>((N + 1U + 7U) & ~std::uintmax_t{7});

  InlineStorage() noexcept : alive{kEndByte} {}

  alignas(SlotT) std::byte slots[N * sizeof(SlotT)];
  alignas(sizeof(std::uint64_t)) std::uint8_t alive[kAliveSize];
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

/// Dense storage members: '_in' is active while unindexed (N > 0), '_h' otherwise.
template <class SlotT, class SizeType, std::uintmax_t N, bool kFlat, bool kAnnotatedInline>
struct DenseMembers {
  using HeapT = HeapStorage<SlotT, SizeType, false>;
  using InlineT = InlineStorage<SlotT, N>;

  DenseMembers() noexcept : _in() {}

  SizeType _end = 0;
  SizeType _freeHead = std::numeric_limits<SizeType>::max();
  union {
    HeapT _h;
    InlineT _in;
  };
};

/// Poisons inline slots from construction until destruction under ASan.
template <class SlotT, class SizeType, std::uintmax_t N>
struct DenseMembers<SlotT, SizeType, N, false, true> : DenseMembers<SlotT, SizeType, N, false, false> {
  DenseMembers() noexcept { PoisonBytes(this->_in.slots, sizeof(this->_in.slots)); }

  DenseMembers(const DenseMembers&) = delete;
  DenseMembers(DenseMembers&&) noexcept = delete;
  DenseMembers& operator=(const DenseMembers&) = delete;
  DenseMembers& operator=(DenseMembers&&) noexcept = delete;

  ~DenseMembers() { UnpoisonBytes(std::addressof(this->_in), sizeof(this->_in.slots)); }
};

template <class SlotT, class SizeType>
struct DenseMembers<SlotT, SizeType, 0, false, false> {
  using HeapT = HeapStorage<SlotT, SizeType, false>;

  SizeType _end = 0;
  SizeType _freeHead = std::numeric_limits<SizeType>::max();
  HeapT _h;
};

template <class SlotT, class SizeType, std::uintmax_t N>
struct DenseMembers<SlotT, SizeType, N, true, false> {
  using HeapT = HeapStorage<SlotT, SizeType, true>;

  HeapT _h;
};

template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N,
          bool kFlatStorage>
struct TableTraits {
  using Types = ElementTypes<Key, T>;
  using value_type = typename Types::value_type;

  static constexpr bool kFlat = kFlatStorage;
  static constexpr bool kAnnotatedInline = AnnotatesInline<Key, T, Hash, KeyEqual, Alloc, N>::value;

  /// Cache hashes in dense slots for keys that are non-trivially copyable or larger than 16 bytes.
  static constexpr bool kCacheHash = !kFlat && (!std::is_trivially_copyable<Key>::value || sizeof(Key) > 16U);

  using Link = typename std::conditional<kFlat, unsigned char, SizeType>::type;  // unused by the flat storage
  using SlotT = Slot<Key, T, Link, kCacheHash>;
  using Dense = DenseMembers<SlotT, SizeType, N, kFlat, kAnnotatedInline>;
};

/// The group probed after 'g' by a lookup whose 'nbProbed'-th group is 'g' (the home group is the first): triangular
/// steps of 1, 2, 3... groups, which visit every group of a power-of-two index once. The first step checks the next
/// group like linear probing, while further steps jump over the runs of full groups formed under churn.
AMC_HASHTABLE_INLINE std::size_t NextGroup(std::size_t g, std::size_t nbProbed, std::size_t mask) noexcept {
  return (g + nbProbed) & mask;
}

/// Non-template constants and helpers shared by all HashTable instantiations.
class TableBase {
 public:
  static constexpr float kDefaultMaxLoadFactor = 0.75F;
  static constexpr float kMinMaxLoadFactor = 0.0625F;
  /// 7/8: beyond this load, churn saturates overflow counters and causes repeated index rebuilds (see
  /// docs/hashtables.md).
  static constexpr float kMaxMaxLoadFactor = 0.875F;

  static constexpr std::uint32_t kLoadUnit = 65536;  // _maxLoad fixed-point denominator

  static std::uint16_t MaxLoadOf(float ml) noexcept {
    const float clamped = ml > kMinMaxLoadFactor ? std::min(ml, kMaxMaxLoadFactor) : kMinMaxLoadFactor;
    return static_cast<std::uint16_t>(clamped * static_cast<float>(kLoadUnit));
  }

  static constexpr std::uint16_t kDefaultMaxLoad =
      static_cast<std::uint16_t>(kDefaultMaxLoadFactor * static_cast<float>(kLoadUnit));

  static constexpr std::size_t kLanes = kGroupLanes;
  static constexpr std::size_t kPosStride = kIndexPosStride;

  static_assert(kPosStride == sizeof(Group), "The flat storage finds the header byte of a slot at its index position");

  /// Quadruple small indexes up to this many groups instead of doubling, reducing rebuilds during growth.
  static constexpr std::size_t kMaxQuadrupledGroups = 16;

  /// Flat storage prefetches the preferred slot cache line once the index exceeds this many groups.
  static constexpr std::size_t kPrefetchMinGroups = 4096;

  /// Prefetch look-ahead distance and group-count thresholds for large-index batch loops: insertions of ranges and
  /// index rebuilds; erase(first, last), flat merges, operator== with stored hashes or flat; the other ones.
  static constexpr unsigned int kIndexLookAhead = 16;
  static_assert((kIndexLookAhead & (kIndexLookAhead - 1U)) == 0, "the rings of the look-aheads are masked");
#ifndef AMC_HASHTABLE_TEST_THRESHOLDS
  static constexpr std::size_t kInsertLookAheadMinGroups = 1UL << 13U;
  static constexpr std::size_t kSearchLookAheadMinGroups = 1UL << 14U;
  static constexpr std::size_t kMergeLookAheadMinGroups = 1UL << 16U;
#else
  // Tests only (the differential test, see test/CMakeLists.txt), with the same definition in all the translation units
  // of the program: the look-ahead loops, and the ones of indexAllElements, in tables of a few hundred elements.
  static constexpr std::size_t kInsertLookAheadMinGroups = 32;
  static constexpr std::size_t kSearchLookAheadMinGroups = 64;
  static constexpr std::size_t kMergeLookAheadMinGroups = 128;
#endif

  /// Indexes of at most this many groups are filled by stores of whole group headers (Group::setLane): consecutive
  /// elements often share a group there, and a header load cannot forward from the store of one of its bytes.
#ifndef AMC_HASHTABLE_TEST_THRESHOLDS
  static constexpr std::size_t kHeaderStoreMaxGroups = 256;
#else
  static constexpr std::size_t kHeaderStoreMaxGroups = 4;
#endif

  /// Dense clear() removes elements one by one when groups per element exceed this ratio, avoiding a full memset.
  static constexpr std::size_t kClearByElementGroups = 16;

#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
  /// Expected number of elements relocated per insertion under invalidation checks.
  static constexpr std::size_t kChecksMoveSlots = 16;
#endif

  /// Range estimation parameters for insertEstimating (reserve directly below kEstimatedRange).
  static constexpr std::uintmax_t kRangeSlices = 32;
  static constexpr std::uintmax_t kEstimatedRange = kRangeSlices * 8U;

  /// Sentinel returned by HashTable::findOrPlace when growth is required.
  static constexpr std::size_t kGrowthPos = std::numeric_limits<std::size_t>::max();

  /// findOrInsert reads the overflow counter of the home group with the top byte of the hash, as findInIndex, only with
  /// GCC: Clang spills registers in the flat insertion loops then.
#if defined(__GNUC__) && !defined(__clang__)
  static constexpr bool kInsertCounterOfTopByte = true;
#else
  static constexpr bool kInsertCounterOfTopByte = false;
#endif

  /// Non-NEON Clang tests the bound before the first group so dense home misses exit in a single jump and flat misses
  /// past home mispredict less. Other targets test it at the bottom to keep the bound check out of the home-group miss
  /// path.
#if defined(__clang__) && !defined(AMC_HASHTABLE_NEON)
  static constexpr bool kBoundBeforeFirstGroup = true;
#else
  static constexpr bool kBoundBeforeFirstGroup = false;
#endif

  struct EraseInfo {
    std::size_t indexPos;
    std::uint64_t hash;
    bool atHome;
  };

  /// Members assigned individually rather than via braced init, so compilers that zero-initialize padding bits keep
  /// EraseInfo in registers.
  AMC_HASHTABLE_INLINE static EraseInfo MakeEraseInfo(std::size_t indexPos, std::uint64_t hash, bool atHome) noexcept {
    EraseInfo info;
    info.indexPos = indexPos;
    info.hash = hash;
    info.atHome = atHome;
    return info;
  }

  /// Marker base for moveStorageTo callbacks that construct new elements before relocating existing ones.
  /// holds(pos): whether a new element fills the hole at 'pos'.
  struct PlacedFirst {};

  struct NoNewElement {
    template <class P>
    void operator()(P*) const noexcept {}
  };

  /// Pass small trivially copyable/destructible keys by value to out-of-line slow paths so they stay in registers.
  template <class K>
  using KeyParam =
      typename std::conditional<std::is_trivially_copy_constructible<K>::value &&
                                    std::is_trivially_destructible<K>::value && sizeof(K) <= 2U * sizeof(void*),
                                K, const K&>::type;

  [[noreturn]] static void ThrowMaxSizeExceeded() { hash_details::ThrowMaxSizeExceeded(); }

  /// Exact floor(nbGroups * kLanes * maxLoad / 65536) without 64-bit overflow.
  static std::uint64_t MaxSizeOfGroups(std::size_t nbGroups, std::uint16_t maxLoad) noexcept {
    const std::uint64_t nbSlots = static_cast<std::uint64_t>(nbGroups) * kLanes;
    return (nbSlots >> 16U) * maxLoad + (((nbSlots & 0xFFFFU) * maxLoad) >> 16U);
  }

  static std::size_t GroupCountFor(std::uintmax_t n, std::uint16_t mlf, std::size_t maxGroupCount) {
    std::size_t nbGroups = 1;
    for (; static_cast<std::uintmax_t>(MaxSizeOfGroups(nbGroups, mlf)) < n; nbGroups *= 2U) {
      if (nbGroups == maxGroupCount) {
        ThrowMaxSizeExceeded();
      }
    }
    return nbGroups;
  }

  static std::size_t GroupCountForBuckets(std::uintmax_t n, std::uintmax_t minBuckets, std::uint16_t mlf,
                                          std::size_t maxGroupCount) {
    std::size_t nbGroups = GroupCountFor(n, mlf, maxGroupCount);
    for (; static_cast<std::uintmax_t>(nbGroups) * kLanes < minBuckets; nbGroups *= 2U) {
      if (nbGroups == maxGroupCount) {
        ThrowMaxSizeExceeded();
      }
    }
    return nbGroups;
  }

  static std::size_t GrowthGroupCountFor(std::uintmax_t n, std::uint16_t mlf, std::size_t maxGroupCount,
                                         std::size_t quadrupledGroups) {
    std::size_t nbGroups = 1;
    while (static_cast<std::uintmax_t>(MaxSizeOfGroups(nbGroups, mlf)) < n) {
      if (nbGroups >= maxGroupCount) {
        ThrowMaxSizeExceeded();
      }
      nbGroups = std::min(nbGroups * (nbGroups < quadrupledGroups ? 4U : 2U), maxGroupCount);
    }
    return nbGroups;
  }

  /// Offset of flat slots after group headers and the trailing sentinel group, 64-byte aligned.
  static std::size_t SlotsOffset(std::size_t nbGroups) noexcept {
    return ((nbGroups + 1U) * sizeof(Group) + 63U) / 64U * 64U;
  }

  template <class SlotT>
  static SlotT* SlotsOf(Group* pGroups, std::size_t nbGroups) noexcept {
    return reinterpret_cast<SlotT*>(reinterpret_cast<char*>(pGroups) + SlotsOffset(nbGroups));
  }

  /// Occupancy array length rounded up to a multiple of 8 bytes for SkipHoles.
  static constexpr std::size_t AliveByteCount(std::size_t cap) noexcept { return (cap + 1U + 7U) & ~std::size_t{7}; }

  /// 8-byte-aligned address of the occupancy array following 'cap' dense slots (for SkipHoles).
  template <class SlotT>
  static std::uint8_t* AliveOf(SlotT* pSlots, std::size_t cap) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(pSlots + cap);
    if constexpr (alignof(SlotT) >= sizeof(std::uint64_t)) {
      return reinterpret_cast<std::uint8_t*>(base);
    } else {
      return reinterpret_cast<std::uint8_t*>((base + 7U) & ~std::uintptr_t{7});
    }
  }

  /// Number of SlotT units allocated for 'cap' dense slots plus alignment padding and AliveByteCount(cap).
  template <class SlotT>
  static std::size_t StorageCount(std::size_t cap) noexcept {
    constexpr std::size_t kAlignPad = alignof(SlotT) >= sizeof(std::uint64_t) ? 0U : 7U;
    const std::size_t bytes = kAlignPad + AliveByteCount(cap);
    return cap + (bytes + sizeof(SlotT) - 1U) / sizeof(SlotT);
  }

  static std::size_t GroupOf(std::size_t indexPos) noexcept { return indexPos / kPosStride; }
  static unsigned int LaneOf(std::size_t indexPos) noexcept { return static_cast<unsigned int>(indexPos % kPosStride); }

  /// Preferred slot block in the flat home group, from the high byte of the hash: the lookups already have it.
  template <unsigned int kNbBlocks>
  static std::size_t BlockOf(std::uint64_t h) noexcept {
    return static_cast<std::size_t>(((h >> 56U) * kNbBlocks) >> 8U);
  }

  template <std::size_t kStride>
  AMC_HASHTABLE_INLINE static Group& GroupAt(Group* pGroups, std::size_t g) noexcept {
    return *reinterpret_cast<Group*>(reinterpret_cast<char*>(pGroups) + g * kStride);
  }

  template <std::size_t kStride>
  AMC_HASHTABLE_INLINE static const Group& GroupAt(const Group* pGroups, std::size_t g) noexcept {
    return *reinterpret_cast<const Group*>(reinterpret_cast<const char*>(pGroups) + g * kStride);
  }

  /// First empty slot along the probe sequence of 'h', preferring BlockOf(h) in the home group when kNbBlocks > 1.
  template <std::size_t kStride, unsigned int kBlockLanes, unsigned int kNbBlocks>
  AMC_HASHTABLE_INLINE static std::size_t FreeIndexPos(const Group* pGroups, std::uint64_t h,
                                                       std::size_t mask) noexcept {
    std::size_t g = static_cast<std::size_t>(h) & mask;
    LaneMask empties = GroupAt<kStride>(pGroups, g).matchEmpty();
    if (AMC_LIKELY(empties != 0)) {
      if constexpr (kNbBlocks > 1) {
        const LaneMask preferred =
            empties & LanesMask(static_cast<unsigned int>(BlockOf<kNbBlocks>(h)) * kBlockLanes, kBlockLanes);
        empties = preferred != 0 ? preferred : empties;
      }
      return g * kPosStride + FirstLane(empties);
    }
    std::size_t nbProbed = 1;
    do {
      g = NextGroup(g, nbProbed++, mask);
      empties = GroupAt<kStride>(pGroups, g).matchEmpty();
    } while (empties == 0);
    return g * kPosStride + FirstLane(empties);
  }

  /// Writes the fingerprint at 'indexPos' and increments overflow counters on preceding probed groups.
  template <std::size_t kStride>
  AMC_HASHTABLE_INLINE static void CommitIndexPos(Group* pGroups, std::size_t indexPos, std::uint64_t h,
                                                  std::size_t mask) noexcept {
    const std::uint8_t fingerprint = FingerprintOf<kStride == sizeof(Group)>(h);
    const std::size_t g = GroupOf(indexPos);

    GroupAt<kStride>(pGroups, g).bytes[LaneOf(indexPos)] = fingerprint;
    std::size_t x = static_cast<std::size_t>(h) & mask;
    for (std::size_t nbProbed = 1; x != g; x = NextGroup(x, nbProbed++, mask)) {
      GroupAt<kStride>(pGroups, x).incrementCounter(fingerprint);
    }
  }

  /// Group and lane of an index position.
  struct GroupLane {
    std::size_t g;
    std::size_t lane;
  };

  /// FreeIndexPos and CommitIndexPos in one pass (same slot, same counters), for the loops filling an index: a slot at
  /// home skips the walk over the probed groups. kStoreHeader: the fingerprint is written by a store of the whole
  /// header.
  template <std::size_t kStride, unsigned int kBlockLanes, unsigned int kNbBlocks, bool kStoreHeader = false>
  AMC_HASHTABLE_INLINE static GroupLane CommitFreeIndexPos(Group* pGroups, std::uint64_t h, std::size_t mask) noexcept {
    const std::uint8_t fingerprint = FingerprintOf<kStride == sizeof(Group)>(h);
    std::size_t g = static_cast<std::size_t>(h) & mask;
    Group* pGroup = &GroupAt<kStride>(pGroups, g);
    LaneMask empties = pGroup->matchEmpty();
    if (AMC_LIKELY(empties != 0)) {
      if constexpr (kNbBlocks > 1) {
        const LaneMask preferred =
            empties & LanesMask(static_cast<unsigned int>(BlockOf<kNbBlocks>(h)) * kBlockLanes, kBlockLanes);
        empties = preferred != 0 ? preferred : empties;
      }
    } else {
      std::size_t nbProbed = 1;
      do {
        pGroup->incrementCounter(fingerprint);
        g = NextGroup(g, nbProbed++, mask);
        pGroup = &GroupAt<kStride>(pGroups, g);
        empties = pGroup->matchEmpty();
      } while (empties == 0);
    }
    const std::size_t lane = FirstLaneIndex(empties);
    if constexpr (kStoreHeader) {
      typename Group::Loaded loaded;
      (void)pGroup->loadAndMatch(fingerprint, loaded);
      pGroup->setLane(loaded, lane, fingerprint);
    } else {
      pGroup->bytes[lane] = fingerprint;
    }
    return {g, lane};
  }

  /// Out-of-line flat overflow placement helpers for room-bounded batch insertions (one pass when construction cannot
  /// throw, two passes otherwise so a throwing constructor leaves fingerprints and overflow counters untouched).
  template <unsigned int kBlockLanes, unsigned int kNbBlocks>
  AMC_HASHTABLE_NOINLINE static GroupLane CommitFreeFlatOverflow(Group* pGroups, std::size_t mask,
                                                                 std::uint64_t h) noexcept {
    return CommitFreeIndexPos<sizeof(Group), kBlockLanes, kNbBlocks>(pGroups, h, mask);
  }

  template <unsigned int kBlockLanes, unsigned int kNbBlocks>
  AMC_HASHTABLE_NOINLINE static std::size_t FreeFlatOverflow(const Group* pGroups, std::size_t mask,
                                                             std::uint64_t h) noexcept {
    return FreeIndexPos<sizeof(Group), kBlockLanes, kNbBlocks>(pGroups, h, mask);
  }

  AMC_HASHTABLE_NOINLINE static void CommitFlatOverflow(Group* pGroups, std::size_t mask, std::size_t indexPos,
                                                        std::uint64_t h) noexcept {
    CommitIndexPos<sizeof(Group)>(pGroups, indexPos, h, mask);
  }

  template <std::size_t kStride>
  AMC_HASHTABLE_INLINE static void ClearIndexPos(Group* pGroups, std::size_t indexPos) noexcept {
    GroupAt<kStride>(pGroups, GroupOf(indexPos)).bytes[LaneOf(indexPos)] = 0;
  }

  /// Geometric extrapolation of remaining distinct keys from the first two slices, plus a 1/8 margin.
  static std::uintmax_t EstimatedNewKeys(std::uintmax_t first, std::uintmax_t second, std::uintmax_t sliceLength,
                                         std::uintmax_t remaining) noexcept {
    const double ratio = first != 0 && second < first ? static_cast<double>(second) / static_cast<double>(first) : 1.0;
    double nbNewKeys = 0.0;
    double perSlice = static_cast<double>(second);
    for (std::uintmax_t nbLeft = remaining; nbLeft != 0 && perSlice >= 0.5;) {
      const std::uintmax_t length = std::min(nbLeft, sliceLength);
      perSlice *= ratio;
      nbNewKeys += perSlice * static_cast<double>(length) / static_cast<double>(sliceLength);
      nbLeft -= length;
    }
    nbNewKeys += nbNewKeys / 8.0;
    return nbNewKeys >= static_cast<double>(remaining) ? remaining : static_cast<std::uintmax_t>(nbNewKeys) + 1U;
  }

  /// Whether [first, last) is a random-access range whose end can be capped to 'maxCount' once before the loop.
  template <class It, class Sentinel>
  static constexpr bool CanCapEnd() noexcept {
    return std::is_same<It, Sentinel>::value && std::is_convertible<amc::detected_or_t<void, IteratorCategoryOf, It>,
                                                                    std::random_access_iterator_tag>::value;
  }

  /// Caps 'last' to at most 'maxCount' elements from 'first' when kCapEnd is true so the batch loop drops maxCount.
  template <bool kCapEnd, class It, class Sentinel>
  AMC_HASHTABLE_INLINE static void CapEnd([[maybe_unused]] const It& first, [[maybe_unused]] Sentinel& last,
                                          [[maybe_unused]] std::uintmax_t maxCount) {
    if constexpr (kCapEnd) {
      if (maxCount < static_cast<std::uintmax_t>(last - first)) {
        last = first + static_cast<typename std::iterator_traits<It>::difference_type>(maxCount);
      }
    }
  }

  /// Whether another element remains in the range (skips 'maxCount' when 'last' was capped by CapEnd).
  template <bool kCapEnd, class It, class Sentinel>
  AMC_HASHTABLE_INLINE static bool HasMore([[maybe_unused]] std::uintmax_t maxCount, const It& it,
                                           const Sentinel& last) noexcept(noexcept(it != last)) {
    if constexpr (kCapEnd) {
      return it != last;
    } else {
      return maxCount != 0 && it != last;
    }
  }

  /// Whether the extra random-access iterator operations of insertBatchAheadLoop / insertBatchAheadSteadyRA cannot
  /// throw.
  template <bool kCapEnd, class It>
  static constexpr bool SteadyStepNothrow() noexcept {
    if constexpr (kCapEnd) {
      using Diff = typename std::iterator_traits<It>::difference_type;
      return noexcept(std::declval<It&>()[static_cast<Diff>(kIndexLookAhead)]) &&
             noexcept(std::declval<It&>() + static_cast<Diff>(kIndexLookAhead)) &&
             noexcept(std::declval<It&>() - static_cast<Diff>(kIndexLookAhead)) &&
             std::is_nothrow_move_assignable<It>::value;
    } else {
      return true;
    }
  }

  template <class Alloc>
  static bool AllocatorsEqual([[maybe_unused]] const Alloc& lhs, [[maybe_unused]] const Alloc& rhs) noexcept {
    if constexpr (std::allocator_traits<Alloc>::is_always_equal::value) {
      return true;
    } else {
      return lhs == rhs;
    }
  }
};

/// SizeType-dependent constants and sizing helpers shared across HashTable instantiations.
template <class SizeType>
class TableSizing {
  static_assert(std::is_unsigned<SizeType>::value && !std::is_same<SizeType, bool>::value,
                "SizeType must be an unsigned integer type");

 public:
  /// Dense bucket size (group header + 12 SizeType positions), rounded up to a power of two (64 B for 16/32-bit).
  static constexpr std::size_t BucketBytes() noexcept {
    std::size_t nbBytes = sizeof(Group);
    while (nbBytes < sizeof(Group) + kGroupLanes * sizeof(SizeType)) {
      nbBytes *= 2U;
    }
    return nbBytes;
  }

  static constexpr std::size_t kBucketBytes = BucketBytes();
  static constexpr SizeType kNone = std::numeric_limits<SizeType>::max();
  static constexpr SizeType kMaxPositions = static_cast<SizeType>(kNone - 1U);

  /// Largest byte budget for group headers and slots, leaving room for sentinel/alignment rounding and growth.
  static constexpr std::size_t kMaxIndexBytes = std::numeric_limits<std::size_t>::max() / 4U;

  /// Max power-of-two group count fitting in kMaxIndexBytes and SizeType index positions (0 if one group exceeds it).
  static constexpr std::size_t MaxGroupCountFor(std::size_t groupBytes) noexcept {
    if (groupBytes == 0 || groupBytes > kMaxIndexBytes) {
      return 0;
    }
    const std::size_t maxGroups = kMaxIndexBytes / groupBytes;
    unsigned int log2 = 0;
    while ((maxGroups >> (log2 + 1U)) != 0) {
      ++log2;
    }
    const unsigned int maxLog2 = std::min(log2, static_cast<unsigned int>(std::numeric_limits<SizeType>::digits - 5));
    return static_cast<std::size_t>(1) << maxLog2;
  }

  /// Max flat group count for slots of 'slotBytes' bytes, guarding against sizeof(Group) + kGroupLanes * slotBytes
  /// overflow.
  static constexpr std::size_t MaxFlatGroupCount(std::size_t slotBytes) noexcept {
    if (slotBytes > (kMaxIndexBytes - sizeof(Group)) / kGroupLanes) {
      return 0;
    }
    return MaxGroupCountFor(sizeof(Group) + kGroupLanes * slotBytes);
  }

  static constexpr std::size_t kDenseMaxGroupCount = MaxGroupCountFor(kBucketBytes);

  /// Built without braced initialization to avoid padding zero-init preventing SRA (see peekFreePosition).
  struct FreePosition {
    SizeType pos;
    SizeType next;
    bool isHole;
  };

  static SizeType MaxSizeFor(std::size_t nbGroups, std::uint16_t maxLoad) noexcept {
    return static_cast<SizeType>(TableBase::MaxSizeOfGroups(nbGroups, maxLoad));
  }

  static SizeType NextCapacity(SizeType cap) {
    const std::uintmax_t oldCap = cap;
    std::uintmax_t newCap = oldCap < 4U ? 4U : 2U * oldCap;
    newCap = std::min(newCap, static_cast<std::uintmax_t>(kMaxPositions));
    if (newCap <= oldCap) {
      ThrowMaxSizeExceeded();
    }
    return static_cast<SizeType>(newCap);
  }

  static constexpr SizeType SmallGrowthCapacity(std::uintmax_t inlineCap) noexcept {
    return static_cast<SizeType>(std::min(std::max(std::uintmax_t{2} * inlineCap, std::uintmax_t{4}),
                                          static_cast<std::uintmax_t>(kMaxPositions)));
  }

  /// Sizes the first heap index of a SmallHashMap/SmallHashSet for its new heap capacity to avoid an immediate rebuild.
  static std::size_t SmallGrowthGroupCount(std::uintmax_t inlineCap, std::uint16_t maxLoad) {
    const std::uintmax_t cap = std::min(static_cast<std::uintmax_t>(SmallGrowthCapacity(inlineCap)),
                                        static_cast<std::uintmax_t>(MaxSizeFor(kDenseMaxGroupCount, maxLoad)));
    return TableBase::GrowthGroupCountFor(std::max(cap, inlineCap + 1U), maxLoad, kDenseMaxGroupCount,
                                          TableBase::kMaxQuadrupledGroups);
  }

  static const SizeType* PositionsOf(const Group& group) noexcept {
    return reinterpret_cast<const SizeType*>(reinterpret_cast<const char*>(&group) + sizeof(Group));
  }

  static SizeType* PositionsOf(Group& group) noexcept {
    return reinterpret_cast<SizeType*>(reinterpret_cast<char*>(&group) + sizeof(Group));
  }

  static SizeType* PositionsOf(Group* pGroups, std::size_t g) noexcept {
    return reinterpret_cast<SizeType*>(reinterpret_cast<char*>(pGroups) + g * kBucketBytes + sizeof(Group));
  }

#ifdef AMC_ASAN_ANNOTATIONS
  /// Volatile prevents the optimizer from hoisting hole-link accesses into instrumented callers.
  template <class SlotT>
  AMC_HASHTABLE_NO_ASAN static SizeType LinkOf(const SlotT& s) noexcept {
    return static_cast<const volatile SizeType&>(s.e.nextFree);
  }

  template <class SlotT>
  AMC_HASHTABLE_NO_ASAN static void SetLink(SlotT& s, SizeType next) noexcept {
    static_cast<volatile SizeType&>(s.e.nextFree) = next;
  }
#endif

  /// Out-of-line dense overflow placement for room-bounded batch insertions: commits fingerprint, overflow counters,
  /// and element position 'pos' in a single pass.
  AMC_HASHTABLE_NOINLINE static void PlaceDenseOverflow(Group* pGroups, std::size_t mask, std::uint64_t h,
                                                        SizeType pos) noexcept {
    const TableBase::GroupLane at = TableBase::CommitFreeIndexPos<kBucketBytes, kGroupLanes, 1U>(pGroups, h, mask);
    PositionsOf(pGroups, at.g)[at.lane] = pos;
  }

  static std::size_t DenseIndexPosOf(const Group* pGroups, std::size_t mask, SizeType pos, std::uint64_t h) noexcept {
    const std::uint8_t fingerprint = FingerprintOf(h);
    std::size_t g = static_cast<std::size_t>(h) & mask;
    for (std::size_t nbProbed = 1;; g = NextGroup(g, nbProbed++, mask)) {
      // the probe sequence visits every group once: past them, the hash of the key changed since its insertion
      assert(nbProbed <= mask + 1U && "element not found under the hash of its key: did the hash of the key change?");
      const auto* const pBucket = reinterpret_cast<const char*>(pGroups) + g * kBucketBytes;
      const Group& group = *reinterpret_cast<const Group*>(pBucket);
      const SizeType* const pElemPositions = reinterpret_cast<const SizeType*>(pBucket + sizeof(Group));

      for (LaneMask m = group.matchFingerprint(fingerprint); m != 0; m &= m - 1U) {
        const unsigned int lane = FirstLane(m);
        if (pElemPositions[lane] == pos) {
          return g * kIndexPosStride + lane;
        }
      }
    }
  }

  static void ZeroAliveTail(std::uint8_t* pAlive, SizeType endPos, SizeType cap) noexcept {
    std::memset(pAlive + endPos + 1U, 0, TableBase::AliveByteCount(cap) - (static_cast<std::size_t>(endPos) + 1U));
  }

  static void FillCompactedAlive(std::uint8_t* pAlive, SizeType n, SizeType cap) noexcept {
    std::memset(pAlive, kAliveByte, static_cast<std::size_t>(n));
    pAlive[n] = kEndByte;
    ZeroAliveTail(pAlive, n, cap);
  }
};

/// Allocates an index of 'nbLines' cache lines; sets the flat sentinel group even when 'clear' is false.
template <bool kFlat, class LineAlloc>
inline Group* AllocateIndex(LineAlloc& lineAlloc, std::size_t nbGroups, std::size_t nbLines,
                            [[maybe_unused]] std::size_t bucketBytes, bool clear) {
  using LineAllocTraits = std::allocator_traits<LineAlloc>;
  CacheLine* const pLines = LineAllocTraits::allocate(lineAlloc, nbLines);
  Group* const pGroups = reinterpret_cast<Group*>(pLines);
  if constexpr (kFlat) {
    if (clear) {
      std::memset(static_cast<void*>(pGroups), 0, nbGroups * sizeof(Group));
    }
    std::memset(static_cast<void*>(pGroups + nbGroups), 0, sizeof(Group));
    pGroups[nbGroups].bytes[0] = kFlatEndByte;  // sentinel ending flat iteration
  } else if (clear) {
    std::memset(static_cast<void*>(pGroups), 0, nbGroups * bucketBytes);
  }
  return pGroups;
}

template <class LineAlloc>
inline void DeallocateIndex(LineAlloc& lineAlloc, Group* pGroups, std::size_t nbLines) noexcept {
  using LineAllocTraits = std::allocator_traits<LineAlloc>;
  LineAllocTraits::deallocate(lineAlloc, reinterpret_cast<CacheLine*>(pGroups), nbLines);
}

/// Fixed-size ring buffer of (item, hash) pairs for large-index prefetch loops. One counter and masked indexes: Clang
/// sees that the stores into the arrays leave the counter alone, which stays in a register.
template <class Item>
class LookAheadRing {
 public:
  static constexpr auto kCapacity = TableBase::kIndexLookAhead;

  template <class Fn>
  AMC_HASHTABLE_INLINE auto push(Item item, std::uint64_t h, Fn&& fn) {
    using Result = std::invoke_result_t<Fn&, Item, std::uint64_t>;
    const std::size_t k = _nbPushed & (kCapacity - 1U);
    if (_nbPushed++ < kCapacity) {
      _items[k] = item;
      _hashes[k] = h;
      if constexpr (!std::is_void<Result>::value) {
        return true;
      }
    } else {
      const Item oldItem = _items[k];
      const std::uint64_t oldHash = _hashes[k];

      _items[k] = item;
      _hashes[k] = h;
      return fn(oldItem, oldHash);
    }
  }

  template <class Fn>
  AMC_HASHTABLE_INLINE auto drain(Fn&& fn) {
    using Result = std::invoke_result_t<Fn&, Item, std::uint64_t>;
    for (std::size_t i = _nbPushed - std::min<std::size_t>(_nbPushed, kCapacity); i < _nbPushed; ++i) {
      const std::size_t k = i & (kCapacity - 1U);
      if constexpr (!std::is_void<Result>::value) {
        if (!fn(_items[k], _hashes[k])) {
          return false;
        }
      } else {
        fn(_items[k], _hashes[k]);
      }
    }
    if constexpr (!std::is_void<Result>::value) {
      return true;
    }
  }

 private:
  Item _items[kCapacity];
  std::uint64_t _hashes[kCapacity];
  std::size_t _nbPushed = 0;
};

/// Counts elements in [first, last) directly from the contiguous flat group headers.
template <class S, class V, bool kConst>
std::size_t FlatRangeSize(const HashIterator<S, V, true, kConst>& first,
                          const HashIterator<S, V, true, kConst>& last) noexcept {
  if (first == last) {
    return 0;
  }
  const auto firstLane =
      static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(first._pByte) & (sizeof(Group) - 1U));
  const auto lastLane = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(last._pByte) & (sizeof(Group) - 1U));
  const std::uint8_t* pGroup = first._pByte - firstLane;
  const std::uint8_t* const pLastGroup = last._pByte - lastLane;
  LaneMask full = reinterpret_cast<const Group*>(pGroup)->matchFull() & ~LanesMask(0, firstLane);
  std::size_t count = 0;
  while (pGroup != pLastGroup) {
    count += LaneCount(full);
    pGroup += sizeof(Group);
    full = reinterpret_cast<const Group*>(pGroup)->matchFull();
  }
  return count + LaneCount(full & LanesMask(0, lastLane));
}

}  // namespace hash_details

}  // namespace AMC_HASHTABLE_ABI_NAMESPACE

}  // namespace amc
