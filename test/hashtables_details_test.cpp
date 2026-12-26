// Tests of the internals of the hash tables (hash_details): fingerprint matching, overflow counters, probe sequence,
// hash mixing, sizes of the types and noexcept specifications.

#include <array>

#include "hashtablestestcommon.hpp"

namespace amc {

namespace {

// The unmasked matches of the lookups and insertions for a hash of high byte 'topByte', in a group whose empty lanes
// are 'empties', and the header stored by an insertion in each of them
template <bool kFlat>
void CheckTopByte(const hash_details::Group& group, std::uint8_t topByte, unsigned int empties) {
  const auto toBits = [](hash_details::LaneMask m) {
    unsigned int bits = 0;
    for (; hash_details::AnyLane(m); m = hash_details::NextLanes(m)) {
      bits |= 1U << hash_details::FirstLane(m);
    }
    return bits;
  };
  const std::uint8_t fingerprint = hash_details::FingerprintOf<kFlat>(std::uint64_t{topByte} << 56U);
  unsigned int expected = 0;
  for (unsigned int lane = 0; lane < hash_details::kGroupLanes; ++lane) {
    expected |= static_cast<unsigned int>(group.bytes[lane] == fingerprint) << lane;
  }
  hash_details::Group::Loaded loaded;
  ASSERT_EQ(toBits(group.matchTopByte<kFlat>(topByte)), expected);
  ASSERT_EQ(toBits(group.loadAndMatch<kFlat>(topByte, loaded)), expected);
  ASSERT_EQ(toBits(group.matchEmpty(loaded)), empties);
  for (unsigned int lane = 0; lane < hash_details::kGroupLanes; ++lane) {
    if (group.bytes[lane] == 0) {
      hash_details::Group stored = group;
      stored.setLane(loaded, lane);
      hash_details::Group reference = group;
      reference.bytes[lane] = fingerprint;
      ASSERT_TRUE(std::equal(std::begin(stored.bytes), std::end(stored.bytes), std::begin(reference.bytes)));
    }
  }
}

}  // namespace

// Fingerprint matching, with and without SIMD instructions, against a byte by byte comparison
TEST(HashTableDetailsTest, MatchBytes) {
  std::mt19937 rng(3);
  hash_details::Group group;
  // the unknown lanes of a flat iterator
  volatile hash_details::LaneMask none = 0;
  ASSERT_EQ(hash_details::WithoutFirstLane(none), 0U);
  const auto toBits = [](hash_details::LaneMask lanes) {
    unsigned bits = 0;
    for (; lanes != 0; lanes &= lanes - 1U) {
      bits |= 1U << hash_details::FirstLane(lanes);
    }
    return bits;
  };
  for (int iter = 0; iter < 20000; ++iter) {
    // few distinct values, so that bytes of value b, b + 1 and 0 are next to each other
    for (auto& b : group.bytes) {
      b = static_cast<std::uint8_t>(iter % 2 == 0 ? rng() % 4 : rng());
    }
    const auto b = static_cast<std::uint8_t>(iter % 3 == 0 ? rng() % 4 : rng());
    unsigned expected = 0;
    unsigned empties = 0;
    for (unsigned i = 0; i < 16; ++i) {
      expected |= static_cast<unsigned>(group.bytes[i] == b) << i;
      empties |= static_cast<unsigned>(i < hash_details::kGroupLanes && group.bytes[i] == 0) << i;
    }
    ASSERT_EQ(hash_details::MatchByteWords(group.bytes, b), expected);
    ASSERT_EQ(toBits(group.matchBytes(b)), expected);
    // the counters bytes are not slots
    ASSERT_EQ(toBits(group.matchEmpty()), empties);
    ASSERT_EQ(toBits(group.matchFull()), ~empties & 0x0FFFU);
    CheckTopByte<false>(group, b, empties);
    CheckTopByte<true>(group, b, empties);
  }
  for (unsigned zeros = 0; zeros < 256; ++zeros) {
    std::uint64_t x = 0;
    for (unsigned i = 0; i < 8; ++i) {
      x |= static_cast<std::uint64_t>((zeros >> i) & 1U ? 0U : 0x80U + i) << (8U * i);
    }
    ASSERT_EQ(hash_details::MatchZeroBytes(x), zeros);
  }
  EXPECT_EQ(toBits(hash_details::LanesMask(4, 4)), 0x00F0U);
  EXPECT_EQ(toBits(hash_details::LanesMask(0, 12)), 0x0FFFU);
  EXPECT_EQ(toBits(hash_details::LanesMask(10, 2)), 0x0C00U);
}

// The 8 overflow counters of a group, one per class of fingerprints (their 3 low bits), saturating at 15
TEST(HashTableDetailsTest, OverflowCounters) {
  hash_details::Group group{};
  for (unsigned i = 1; i <= 20; ++i) {
    group.incrementCounter(11);  // class 3
    ASSERT_EQ(group.counter(3), std::min(i, 15U));
  }
  for (std::uint8_t c = 0; c < 8; ++c) {
    EXPECT_EQ(group.counter(c), c == 3 ? 15U : 0U);  // no carry into the neighbors
  }
  EXPECT_FALSE(group.decrementCounter(3));  // saturated: it does not know how many elements overflowed
  EXPECT_EQ(group.counter(3), 15U);
  group.incrementCounter(7);
  group.incrementCounter(15);
  EXPECT_EQ(group.counter(7), 2U);
  EXPECT_TRUE(group.decrementCounter(255));
  EXPECT_EQ(group.counter(7), 1U);
  for (std::uint8_t c = 0; c < 8; ++c) {
    EXPECT_EQ(group.counterFromMemory(c), group.counter(c));  // read by a scalar load with NEON and Clang
  }
  for (unsigned i = 0; i < hash_details::kGroupLanes; ++i) {
    EXPECT_EQ(group.bytes[i], 0U);  // the slots are untouched
  }
  // the fingerprints are the high byte of the hash, never 0 (an empty slot), nor 1 in flat storage (the end sentinel),
  // keeping their class (3 low bits)
  EXPECT_EQ(hash_details::FingerprintOf(0x12ULL << 56U), 0x12U);
  EXPECT_EQ(hash_details::FingerprintOf(0x00FFFFFFFFFFFFFFULL), 8U);
  EXPECT_EQ(hash_details::FingerprintOf(0x01FFFFFFFFFFFFFFULL), 1U);
  EXPECT_EQ(hash_details::FingerprintOf<true>(0x12ULL << 56U), 0x12U);
  EXPECT_EQ(hash_details::FingerprintOf<true>(0x00FFFFFFFFFFFFFFULL), 8U);
  EXPECT_EQ(hash_details::FingerprintOf<true>(0x01FFFFFFFFFFFFFFULL), 9U);
}

namespace {
/// Overflows into the group after the home group, of both storages: an index of a single group counts none (the
/// search past the home group visits the next group without testing the bound), one of several groups counts them.
template <class MapType>
void CheckOverflowsPastHome() {
  using hash_details::TestAccess;
  // keys of home group 0 in an index of up to 256 groups, of fingerprint 0x11 (class 1)
  const auto keyOf = [](std::uint64_t i) { return (std::uint64_t{0x11} << 56U) | (i << 8U); };
  MapType single;
  single.reserve(9);
  ASSERT_EQ(single.bucket_count(), hash_details::kGroupLanes);
  for (std::uint64_t i = 0; i < 9; ++i) {
    ASSERT_TRUE(single.emplace(keyOf(i), static_cast<int>(i)).second);
  }
  ASSERT_EQ(single.bucket_count(), hash_details::kGroupLanes);
  EXPECT_EQ(TestAccess::CountersOf(single, 0), 0U);
  EXPECT_TRUE(single.find(keyOf(100)) == single.end());

  MapType several;
  several.reserve(13);
  ASSERT_GE(several.bucket_count(), 2U * hash_details::kGroupLanes);
  for (std::uint64_t i = 0; i < 13; ++i) {
    ASSERT_TRUE(several.emplace(keyOf(i), static_cast<int>(i)).second);
  }
  EXPECT_EQ(TestAccess::CountersOf(several, 0), 1U << 4U);  // the 13th key, in group 1
  for (std::uint64_t i = 0; i < 13; ++i) {
    const auto it = several.find(keyOf(i));
    ASSERT_TRUE(it != several.end());
    EXPECT_EQ(it->second, static_cast<int>(i));
  }
  EXPECT_TRUE(several.find(keyOf(100)) == several.end());  // searched in group 1 too
  EXPECT_EQ(several.erase(keyOf(0)), 1U);
  EXPECT_EQ(several.erase(keyOf(100)), 0U);
  EXPECT_EQ(several.size(), 12U);
  CheckLookups(several);
}
}  // namespace

TEST(HashTableDetailsTest, OverflowsPastHome) {
  CheckOverflowsPastHome<HashMap<std::uint64_t, int, IdentityHash>>();
  CheckOverflowsPastHome<FlatHashMap<std::uint64_t, int, IdentityHash>>();
}

// The probe sequence between groups: steps of 1, 2, 3... groups, which visit every group of a power-of-two index once
TEST(HashTableDetailsTest, NextGroupVisitsAllGroups) {
  for (std::size_t nbGroups = 1; nbGroups <= 4096U; nbGroups *= 2U) {
    const std::size_t mask = nbGroups - 1U;
    for (const std::size_t home : {std::size_t{0}, nbGroups / 2U, mask}) {
      std::vector<bool> visited(nbGroups);
      std::size_t g = home;
      for (std::size_t nbProbed = 1; nbProbed <= nbGroups; ++nbProbed) {
        ASSERT_FALSE(visited[g]) << nbGroups << " groups, home group " << home << ", probed group " << nbProbed;
        visited[g] = true;
        g = hash_details::NextGroup(g, nbProbed, mask);
      }
    }
  }
  EXPECT_EQ(hash_details::NextGroup(5, 1, 15), 6U);  // the first step is the next group
  EXPECT_EQ(hash_details::NextGroup(6, 2, 15), 8U);
  EXPECT_EQ(hash_details::NextGroup(8, 3, 15), 11U);
  EXPECT_EQ(hash_details::NextGroup(15, 1, 15), 0U);
}

namespace {
/// Keys of a single home group overflow along the probe sequence: the 13th one goes to the next group, the 25th to the
/// third group after the home group (the second one with linear probing), and the counters count them along it.
template <class MapType>
void CheckOverflowsAlongTheProbeSequence() {
  using hash_details::TestAccess;
  // keys of home group 0 in an index of 4 groups, of fingerprint 0x11 (class 1)
  const auto keyOf = [](std::uint64_t i) { return (std::uint64_t{0x11} << 56U) | (i << 8U); };
  MapType m;
  m.reserve(30);
  ASSERT_EQ(m.bucket_count(), 4U * hash_details::kGroupLanes);
  for (std::uint64_t i = 0; i < 25; ++i) {
    ASSERT_TRUE(m.emplace(keyOf(i), static_cast<int>(i)).second);
  }
  ASSERT_EQ(m.bucket_count(), 4U * hash_details::kGroupLanes);
  EXPECT_EQ(TestAccess::IndexGroupOf(m, keyOf(11)), 0U);
  EXPECT_EQ(TestAccess::IndexGroupOf(m, keyOf(12)), 1U);
  EXPECT_EQ(TestAccess::IndexGroupOf(m, keyOf(24)), 3U);
  EXPECT_EQ(TestAccess::CountersOf(m, 0), 13U << 4U);  // the 13 keys past group 0
  EXPECT_EQ(TestAccess::CountersOf(m, 1), 1U << 4U);   // the 25th key, past group 1
  EXPECT_EQ(TestAccess::CountersOf(m, 2), 0U);
  EXPECT_EQ(TestAccess::CountersOf(m, 3), 0U);
  EXPECT_TRUE(TestAccess::CountersMatch(m));
  for (std::uint64_t i = 0; i < 25; ++i) {
    const auto it = m.find(keyOf(i));
    ASSERT_TRUE(it != m.end());
    EXPECT_EQ(it->second, static_cast<int>(i));
  }
  EXPECT_TRUE(m.find(keyOf(100)) == m.end());  // searched in groups 0, 1 and 3
  EXPECT_EQ(m.erase(keyOf(24)), 1U);
  EXPECT_EQ(TestAccess::CountersOf(m, 0), 12U << 4U);
  EXPECT_EQ(TestAccess::CountersOf(m, 1), 0U);
  EXPECT_TRUE(TestAccess::CountersMatch(m));
  CheckLookups(m);
}
}  // namespace

TEST(HashTableDetailsTest, OverflowsAlongTheProbeSequence) {
  CheckOverflowsAlongTheProbeSequence<HashMap<std::uint64_t, int, IdentityHash>>();
  CheckOverflowsAlongTheProbeSequence<FlatHashMap<std::uint64_t, int, IdentityHash>>();
}

namespace {
/// Misses which visit all the groups of the index: the search past the home group stops at its bound, as each group
/// counts an overflow of the class of the key (the two loops of HashTable::findPastHome, whose choice depends on the
/// compiler). Each group gets this overflow from an element of class 1, inserted while the group was
/// full of elements of class 2 of the same home group, then erased: in their home group, they change no counter.
template <class MapType>
void CheckMissesVisitingAllGroups() {
  using hash_details::TestAccess;
  constexpr std::uint64_t kNbGroups = 4;
  // key 'i' of home group 'g' and fingerprint 'fingerprint' (class: its 3 low bits)
  const auto keyOf = [](std::uint64_t fingerprint, std::uint64_t g, std::uint64_t i) {
    return (fingerprint << 56U) | (i << 8U) | g;
  };
  MapType m;
  m.reserve(30);
  ASSERT_EQ(m.bucket_count(), kNbGroups * hash_details::kGroupLanes);
  for (std::uint64_t g = 0; g < kNbGroups; ++g) {
    // group 'g' already holds the overflow of the previous group, except the first one
    const std::uint64_t nbFillers = hash_details::kGroupLanes - (g == 0 ? 0U : 1U);
    for (std::uint64_t i = 0; i < nbFillers; ++i) {
      ASSERT_TRUE(m.emplace(keyOf(0x12, g, i), 0).second);
    }
    ASSERT_TRUE(m.emplace(keyOf(0x11, g, 0), static_cast<int>(g)).second);  // overflows into the next group
    for (std::uint64_t i = 0; i < nbFillers; ++i) {
      ASSERT_EQ(m.erase(keyOf(0x12, g, i)), 1U);
    }
  }
  ASSERT_EQ(m.bucket_count(), kNbGroups * hash_details::kGroupLanes);
  ASSERT_EQ(m.size(), kNbGroups);
  for (std::uint64_t g = 0; g < kNbGroups; ++g) {
    EXPECT_EQ(TestAccess::CountersOf(m, static_cast<std::size_t>(g)), 1U << 4U);
    const auto it = m.find(keyOf(0x11, g, 0));  // in the next group
    ASSERT_TRUE(it != m.end());
    EXPECT_EQ(it->second, static_cast<int>(g));
    EXPECT_TRUE(m.find(keyOf(0x11, g, 1)) == m.end());  // all the groups searched
    EXPECT_EQ(m.erase(keyOf(0x11, g, 1)), 0U);
  }
  CheckLookups(m);
}
}  // namespace

TEST(HashTableDetailsTest, MissesVisitingAllGroups) {
  CheckMissesVisitingAllGroups<HashMap<std::uint64_t, int, IdentityHash>>();
  CheckMissesVisitingAllGroups<FlatHashMap<std::uint64_t, int, IdentityHash>>();
}

namespace {
/// Identity hash, mixed by the tables.
struct MixedIdentityHash {
  std::uint64_t operator()(std::uint64_t k) const noexcept { return k; }
};

/// Hash declaring that its results are already mixed, like those of ankerl::unordered_dense and Boost.Unordered.
struct VoidAvalanchingHash {
  using is_avalanching = void;
  std::uint64_t operator()(std::uint64_t k) const noexcept { return k; }
};

struct TrueAvalanchingHash {
  using is_avalanching = std::true_type;
  std::uint64_t operator()(std::uint64_t k) const noexcept { return k; }
};
}  // namespace

TEST(HashTableDetailsTest, MixHash) {
  // the mixing spreads close values to all the bits
  EXPECT_NE((hash_details::MixHash<std::hash<int>, false>(static_cast<std::size_t>(1), 0)) >> 32U, 0U);
  EXPECT_NE((hash_details::MixHash<std::hash<int>, false>(static_cast<std::size_t>(1), 0)),
            (hash_details::MixHash<std::hash<int>, false>(std::size_t{2}, 0)));
  // the same key in tables of different salts, also with constant 16 low bits (a salt xored as is would not change
  // the low bits of the product)
  for (const std::uint64_t k : {std::uint64_t{1}, std::uint64_t{1} << 16U, std::uint64_t{1} << 32U}) {
    const std::uint64_t h = hash_details::MixHash<MixedIdentityHash, true>(k, hash_details::SpreadSalt(1));
    EXPECT_NE(h, (hash_details::MixHash<MixedIdentityHash, true>(k, hash_details::SpreadSalt(2))));
    EXPECT_NE(h & 0xFFFFU,
              (hash_details::MixHash<MixedIdentityHash, true>(k, hash_details::SpreadSalt(0x100))) & 0xFFFFU);
  }
  // in flat storage, a 64-bit 'is_avalanching' hash is still salted (multiplied by an odd number drawn from the spread
  // salt, then rotated by 32 bits), while a non-avalanching or 32-bit hash goes through the full 128-bit mix
  const std::uint64_t salt7 = hash_details::SpreadSalt(7);
  const std::uint64_t mixed = hash_details::MixHash<MixedIdentityHash, true>(std::uint64_t{12345}, salt7);
  const std::uint64_t flatAval = hash_details::MixHash<VoidAvalanchingHash, true>(std::uint64_t{12345}, salt7);
  EXPECT_EQ((hash_details::MixHash<TrueAvalanchingHash, true>(std::uint64_t{12345}, salt7)), flatAval);
  const std::uint64_t product = 12345U * (2U * salt7 + hash_details::kMixMultiplier);
  EXPECT_EQ(flatAval, (product >> 32U) | (product << 32U));
  EXPECT_NE(flatAval,
            (hash_details::MixHash<VoidAvalanchingHash, true>(std::uint64_t{12345}, hash_details::SpreadSalt(8))));
  EXPECT_NE(
      (hash_details::MixHash<VoidAvalanchingHash, true>(std::uint64_t{12345}, hash_details::SpreadSalt(1))) & 0xFFFFU,
      (hash_details::MixHash<VoidAvalanchingHash, true>(std::uint64_t{12345}, hash_details::SpreadSalt(0x100))) &
          0xFFFFU);
  EXPECT_EQ((hash_details::MixHash<FalseAvalanchingHash, true>(std::uint64_t{12345}, salt7)), mixed);
  EXPECT_EQ((hash_details::MixHash<VoidAvalanchingHash, true>(std::uint32_t{0x12345}, salt7)),
            (hash_details::MixHash<MixedIdentityHash, true>(std::uint32_t{0x12345}, salt7)));
  // in dense storage, an 'is_avalanching' hash (void or true_type) is rotated right by 24 bits without salt nor second
  // mix, while is_avalanching = false_type is still salted and mixed
  constexpr std::uint64_t kSample = 0x1122334455667788ULL;
  constexpr std::uint64_t kRotated = (kSample >> 24U) | (kSample << 40U);
  EXPECT_EQ((hash_details::MixHash<VoidAvalanchingHash, false>(kSample, salt7)), kRotated);
  EXPECT_EQ((hash_details::MixHash<TrueAvalanchingHash, false>(kSample, salt7)), kRotated);
  EXPECT_EQ((hash_details::MixHash<FalseAvalanchingHash, false>(std::uint64_t{12345}, salt7)), mixed);
  // the hash functions of the tests deriving from HashUsedAsIs are used as is in both storages, whatever the salt
  EXPECT_EQ((hash_details::MixHash<IdentityHash, false>(std::uint64_t{12345}, 0)), 12345U);
  EXPECT_EQ((hash_details::MixHash<IdentityHash, true>(std::uint64_t{12345}, hash_details::SpreadSalt(0xABCD))),
            12345U);
  // a result of 32 bits used as is is spread to the high byte (the fingerprint), and the low bits of the result (the
  // home group) only depend on its low bits
  const std::uint64_t spread = hash_details::MixHash<IdentityHash, true>(std::uint32_t{0x12345}, 0);
  EXPECT_EQ(spread, std::uint64_t{0x12345} * hash_details::kSpreadMultiplier);
  EXPECT_EQ((spread ^ hash_details::MixHash<IdentityHash, true>(std::uint32_t{0xABC12345}, 0)) & 0xFFFFFU, 0U);
  // while the home group of an 'is_avalanching' hash of 32 bits depends on all its bits
  EXPECT_EQ((hash_details::MixHash<VoidAvalanchingHash, false>(std::uint32_t{0x12345}, salt7)),
            (spread >> 32U) | (spread << 32U));
}

namespace {
/// Places the keys keyOf(0..nb - 1), 9 per group (the default maximum load), in 2^log2Groups groups, and checks what
/// slows their lookups down, mean of a few salts: the keys which find the 12 lanes of their home group full, and the
/// pairs of keys of the same home group and fingerprint. Both add up to 5 per 100 random keys.
template <class KeyOf>
void ExpectWellSpread(KeyOf keyOf, unsigned int log2Groups) {
  constexpr std::uint16_t kSalts[] = {1, 0x3A7D, 0x9746, 0xE51B};
  const std::uint64_t nbGroups = std::uint64_t{1} << log2Groups;
  const std::uint64_t nb = 9U * nbGroups;
  std::uint64_t nbSlow = 0;
  for (const std::uint16_t salt : kSalts) {
    const std::uint64_t spread = hash_details::SpreadSalt(salt);
    std::vector<std::uint8_t> nbInGroup(static_cast<std::size_t>(nbGroups));
    std::vector<std::uint16_t> nbOfFingerprint(static_cast<std::size_t>(nbGroups * 256U));
    for (std::uint64_t i = 0; i < nb; ++i) {
      const std::uint64_t h = hash_details::MixHash<MixedIdentityHash, true>(keyOf(i), spread);
      const std::uint64_t home = h & (nbGroups - 1U);
      std::uint8_t& nbKeys = nbInGroup[static_cast<std::size_t>(home)];
      if (nbKeys == hash_details::kGroupLanes) {
        ++nbSlow;
      } else {
        ++nbKeys;
      }
      nbSlow += nbOfFingerprint[static_cast<std::size_t>(home * 256U + (h >> 56U))]++;
    }
  }
  EXPECT_LE(100.0 * static_cast<double>(nbSlow) / static_cast<double>(nb * std::size(kSalts)), 12.0)
      << nb << " keys, 2^" << log2Groups << " groups";
}
}  // namespace

// Regular keys must not pile up in a part of the groups, nor share their fingerprints: with the usual multiplier
// 0x9E3779B97F4A7C15, 37 % of the keys i << 32 were away from home in 16 384 groups.
TEST(HashTableDetailsTest, MixHashSpreadsMultiplesOfPowersOfTwo) {
  for (unsigned int log2Groups = 2; log2Groups <= 12U; log2Groups += 2U) {
    for (unsigned int shift = 0; shift + log2Groups <= 60U; ++shift) {
      SCOPED_TRACE(::testing::Message() << "keys i << " << shift);
      ExpectWellSpread([shift](std::uint64_t i) { return i << shift; }, log2Groups);
    }
  }
}

// Two fields packed in a key: Snowflake identifiers (milliseconds << 22 | worker << 12), 4 KiB pages of 2 MiB regions,
// fields of 8, 10, 16 and 32 bits
TEST(HashTableDetailsTest, MixHashSpreadsPackedFields) {
  constexpr unsigned int kShifts[][2] = {{22U, 12U}, {21U, 12U}, {32U, 16U}, {32U, 0U}, {16U, 0U},
                                         {10U, 0U},  {20U, 10U}, {24U, 16U}, {16U, 8U}};
  for (const auto& shifts : kShifts) {
    for (const std::uint64_t nbLow : {2U, 3U, 5U, 8U, 10U, 16U, 30U, 64U, 100U, 256U, 500U}) {
      if ((nbLow - 1U) >> (shifts[0] - shifts[1]) != 0) {
        continue;
      }
      SCOPED_TRACE(::testing::Message() << "keys a << " << shifts[0] << " | b << " << shifts[1] << ", b < " << nbLow);
      for (unsigned int log2Groups = 1; log2Groups <= 12U; ++log2Groups) {
        ExpectWellSpread(
            [&shifts, nbLow](std::uint64_t i) { return (i / nbLow) << shifts[0] | (i % nbLow) << shifts[1]; },
            log2Groups);
      }
    }
  }
}

// A few low values below any other field, in small tables: a multiplier close to 2^64 * p / (2^10 + 3) gave the same
// group and the same fingerprint to a third of the keys a << 10 | b
TEST(HashTableDetailsTest, MixHashSpreadsSmallLowFields) {
  for (unsigned int shift = 4; shift <= 40U; ++shift) {
    for (const std::uint64_t nbLow : {2U, 3U, 5U, 8U, 10U, 16U}) {
      SCOPED_TRACE(::testing::Message() << "keys a << " << shift << " | b, b < " << nbLow);
      for (unsigned int log2Groups = 1; log2Groups <= 4U; ++log2Groups) {
        ExpectWellSpread([shift, nbLow](std::uint64_t i) { return (i / nbLow) << shift | (i % nbLow); }, log2Groups);
      }
    }
  }
}

// Signed integers around 0, as std::hash<int> gives them
TEST(HashTableDetailsTest, MixHashSpreadsKeysAroundZero) {
  for (unsigned int log2Groups = 1; log2Groups <= 13U; ++log2Groups) {
    const std::uint64_t half = (9U * (std::uint64_t{1} << log2Groups)) / 2U;
    for (const std::uint64_t step : {1U, 2U, 10U, 100U}) {
      SCOPED_TRACE(::testing::Message() << "steps of " << step);
      ExpectWellSpread([half, step](std::uint64_t i) { return (i - half) * step; }, log2Groups);
    }
  }
}

// Consecutive integers, addresses of nodes, and numbers written with 8 digits ("00000123" read as an integer)
TEST(HashTableDetailsTest, MixHashSpreadsUsualKeys) {
  for (unsigned int log2Groups = 1; log2Groups <= 13U; ++log2Groups) {
    for (const std::uint64_t step : {1U, 10U, 16U, 24U, 32U, 40U, 48U, 64U, 96U, 128U, 1000U}) {
      SCOPED_TRACE(::testing::Message() << "steps of " << step);
      ExpectWellSpread([step](std::uint64_t i) { return 0x7F3A40000010U + i * step; }, log2Groups);
    }
    SCOPED_TRACE("text numbers");
    ExpectWellSpread(
        [](std::uint64_t i) {
          std::uint64_t key = 0;
          for (unsigned int shift = 64U; shift != 0; i /= 10U) {
            shift -= 8U;
            key |= (std::uint64_t{'0'} + (i % 10U)) << shift;
          }
          return key;
        },
        log2Groups);
  }
}

TEST(HashTableTest, Sizes) {
  // with the invalidation checks, the size reserved by the user (see HashTable::movesForChecks), padded to the
  // alignment of the tables
  constexpr std::size_t kChecksBytes = hash_details::kInvalidationChecks ? sizeof(void*) : 0U;
  // flat storage: the index, the slots, the size, the growth threshold, the mask and the maximum load factor
  static_assert(sizeof(FlatHashMap<uint64_t, uint64_t>) == 2 * sizeof(void*) + 16 + kChecksBytes, "");
  static_assert(sizeof(FlatHashSet<uint32_t>) == 2 * sizeof(void*) + 16 + kChecksBytes, "");
  // dense storage: and the end, the capacity and the first hole of the array of the elements
  static_assert(sizeof(HashMap<uint64_t, uint64_t>) <= 2 * sizeof(void*) + 32 + kChecksBytes, "");
  static_assert(sizeof(HashSet<std::string>) <= 2 * sizeof(void*) + 32 + kChecksBytes, "");
  static_assert(is_trivially_relocatable<HashMap<uint64_t, std::string>>::value, "");
  static_assert(is_trivially_relocatable<FlatHashMap<uint64_t, uint64_t>>::value, "");
  static_assert(is_trivially_relocatable<SmallHashMap<uint64_t, uint64_t, 4>>::value, "");
  static_assert(!is_trivially_relocatable<SmallHashMap<uint64_t, ComplexNonTriviallyRelocatableType, 4>>::value, "");
  static_assert(is_trivially_relocatable<HashMap<uint64_t, ComplexNonTriviallyRelocatableType>>::value, "");
  static_assert(!is_trivially_relocatable<HashMap<uint64_t, uint64_t, ConvHash, std::equal_to<uint64_t>,
                                                  SelfAddressAllocator<std::pair<const uint64_t, uint64_t>>>>::value,
                "");
  using SmallMap = SmallHashMap<uint32_t, uint32_t, 5>;
  using Map = HashMap<uint32_t, uint32_t>;
  EXPECT_EQ(SmallMap::kInlineCapacity, 5U);
  EXPECT_EQ(Map::kInlineCapacity, 0U);
  // the inline elements of a SmallHashMap take the place of the members of its heap storage: one cache line here
  static_assert(sizeof(void*) != 8 || sizeof(SmallHashMap<uint32_t, uint32_t, 4>) == 64 + kChecksBytes, "");
  static_assert(sizeof(SmallHashSet<uint32_t, 4>) < sizeof(HashSet<uint32_t>) + 4 * sizeof(uint32_t), "");

  // storage chosen by the name of the type, whatever the elements
  static_assert(kFlatStorage<FlatHashMap<uint64_t, uint64_t>>, "");
  static_assert(kFlatStorage<FlatHashSet<uint32_t>>, "");
  static_assert(kFlatStorage<FlatHashMap<int, ComplexTriviallyRelocatableType>>, "trivially relocatable is enough");
  static_assert(kFlatStorage<FlatHashMap<int, std::array<int, 16>>>, "");
  static_assert(!kFlatStorage<HashMap<uint64_t, uint64_t>>, "");
  static_assert(!kFlatStorage<HashSet<uint32_t>>, "");
  static_assert(!kFlatStorage<HashMap<std::string, int>>, "");
  static_assert(!kFlatStorage<SmallHashMap<int, int, 4>>, "");
}

// The hash tables, their aliases and their details are declared in the inline namespace of their layout, which is in
// the names of their symbols (see AMC_HASHTABLE_ABI_NAMESPACE): another one with the invalidation checks, which add a
// member, so that code built with and without them does not exchange tables
TEST(HashTableTest, AbiNamespace) {
#ifdef AMC_HASHTABLE_INVALIDATION_CHECKS
  namespace abi = hv2_checked;
  constexpr bool kChecks = true;
#else
  namespace abi = hv2;
  constexpr bool kChecks = false;
#endif
  static_assert(
      std::is_same<HashMap<int, int>, abi::HashTable<int, int, std::hash<int>, std::equal_to<int>,
                                                     allocator<std::pair<const int, int>>, uint32_t, 0>>::value,
      "");
  static_assert(std::is_same<FlatHashSet<int>, abi::FlatHashSet<int>>::value, "");
  static_assert(std::is_same<SmallHashMap<int, int, 4>, abi::SmallHashMap<int, int, 4>>::value, "");
  static_assert(abi::hash_details::kInvalidationChecks == kChecks, "");
}

// The move constructors and assignments do not throw, unless they have to copy hash functions, key equality
// predicates or inline elements which may throw
TEST(HashTableTest, NoexceptSpecifications) {
  static_assert(std::is_nothrow_move_constructible<HashMap<int, int>>::value, "");
  static_assert(std::is_nothrow_move_constructible<FlatHashMap<int, int>>::value, "");
  static_assert(std::is_nothrow_move_constructible<HashMap<std::string, std::string>>::value, "");
  static_assert(std::is_nothrow_move_constructible<HashMap<int, ThrowingMoveType>>::value, "");
  static_assert(std::is_nothrow_move_constructible<SmallHashMap<int, std::string, 4>>::value, "");
  static_assert(!std::is_nothrow_move_constructible<SmallHashMap<int, ThrowingMoveType, 4>>::value, "");
  static_assert(!std::is_nothrow_move_constructible<HashMap<int, int, ThrowingCopyHash>>::value, "");
  static_assert(std::is_nothrow_move_assignable<HashMap<int, int>>::value, "");
  static_assert(!std::is_nothrow_move_assignable<HashMap<int, int, ThrowingCopyHash>>::value, "");
  static_assert(std::is_nothrow_swappable<HashSet<std::string>>::value, "");
  static_assert(!std::is_nothrow_swappable<HashMap<int, int, ThrowingCopyHash>>::value, "");
  static_assert(std::is_nothrow_default_constructible<HashMap<int, int>>::value, "");
}

}  // namespace amc
