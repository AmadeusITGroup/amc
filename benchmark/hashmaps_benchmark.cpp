#include <benchmark/benchmark.h>

#include <algorithm>
#include <amc/hashmap.hpp>
#include <amc/hashset.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef AMC_BENCHMARK_ABSEIL
#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#endif

#include "benchhelpers.hpp"
#include "testhelpers.hpp"
#include "testtypes.hpp"

namespace amc {
TypeStats TypeStats::_stats;

namespace {

// Default hash functions and allocators: the types a program gets by replacing std::unordered_map by amc::HashMap.
using REFInt = std::unordered_map<uint32_t, uint32_t>;
using AMCInt = amc::HashMap<uint32_t, uint32_t>;
using REFString = std::unordered_map<std::string, uint32_t>;
using AMCString = amc::HashMap<std::string, uint32_t>;
using REFRelocType = std::unordered_map<uint32_t, ComplexTriviallyRelocatableType>;
using AMCRelocType = amc::HashMap<uint32_t, ComplexTriviallyRelocatableType>;
using REFIntSet = std::unordered_set<uint32_t>;
using AMCIntSet = amc::HashSet<uint32_t>;

// The flat storage, for the trivially relocatable elements only (not std::string with libstdc++)
using AMCFlatInt = amc::FlatHashMap<uint32_t, uint32_t>;
using AMCFlatRelocType = amc::FlatHashMap<uint32_t, ComplexTriviallyRelocatableType>;
using AMCFlatIntSet = amc::FlatHashSet<uint32_t>;

#ifdef AMC_BENCHMARK_ABSEIL
// absl::flat_hash_map of Abseil (https://github.com/abseil/abseil-cpp), Google's Swiss table, with its default hash
// function (absl::Hash): an open-addressing map storing elements in place beside per-slot control bytes.
// Built with the option AMC_BENCHMARK_ABSEIL (benchmark/run_benchmarks.py sets it).
using ABSLInt = absl::flat_hash_map<uint32_t, uint32_t>;
using ABSLString = absl::flat_hash_map<std::string, uint32_t>;
using ABSLRelocType = absl::flat_hash_map<uint32_t, ComplexTriviallyRelocatableType>;
using ABSLIntSet = absl::flat_hash_set<uint32_t>;
#endif

/// Number of elements of the maps of the SmallMaps benchmark, and inline capacity of the SmallHashMap.
constexpr uint32_t kSmallSize = 8;
using AMCSmallInt = amc::SmallHashMap<uint32_t, uint32_t, kSmallSize>;

/// Key of the 'i'-th element: spread over the whole uint32_t range, as consecutive values would be collision free with
/// the identity hash of libstdc++ and libc++.
uint32_t RandomKey(uint64_t i) { return static_cast<uint32_t>(HashValue64(i)); }

template <class K>
struct Keys;

template <>
struct Keys<uint32_t> {
  static uint32_t Make(uint64_t i) { return RandomKey(i); }
};

/// Strings of 20 to 30 characters plus the decimal digits of 'i', beyond std::string's small string optimization.
template <>
struct Keys<std::string> {
  static std::string Make(uint64_t i) {
    const uint64_t h = HashValue64(i);
    std::string s(20U + static_cast<std::size_t>(h % 11U), 'a');
    for (std::size_t c = 0; c < s.size(); ++c) {
      s[c] = static_cast<char>('a' + static_cast<char>((h >> (2U * c % 60U)) % 26U));
    }
    return s + std::to_string(i);
  }
};

template <class Map>
using KeyOf = typename Map::key_type;

template <class Map>
std::vector<KeyOf<Map>> MakeKeys(uint64_t first, uint32_t size) {
  std::vector<KeyOf<Map>> keys;
  keys.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    keys.push_back(Keys<KeyOf<Map>>::Make(first + i));
  }
  return keys;
}

template <class Map>
Map MakeMap(const std::vector<KeyOf<Map>>& keys) {
  Map m;
  for (std::size_t i = 0; i < keys.size(); ++i) {
    m[keys[i]] = static_cast<uint32_t>(i);
  }
  return m;
}

/// Bytes held by the maps of the memory measures (see SetMemoryCounters), as requested from their allocators, and their
/// number of blocks: without per-block malloc overhead, nor the characters of the std::string keys (allocated by the
/// strings themselves), nor the buffers of the complex values.
struct MemoryCount {
  static inline std::size_t live = 0;
  static inline std::size_t peak = 0;
  static inline std::size_t blocks = 0;

  static void Allocated(std::size_t nbBytes) {
    live += nbBytes;
    peak = std::max(peak, live);
    ++blocks;
  }

  static void Deallocated(std::size_t nbBytes) {
    live -= nbBytes;
    --blocks;
  }
};

/// std::allocator counting its bytes in MemoryCount.
template <class T>
struct CountingStdAllocator : std::allocator<T> {
  using value_type = T;

  template <class U>
  struct rebind {
    using other = CountingStdAllocator<U>;
  };

  CountingStdAllocator() = default;

  template <class U>
  CountingStdAllocator(const CountingStdAllocator<U>&) noexcept {}

  T* allocate(std::size_t n) {
    MemoryCount::Allocated(n * sizeof(T));
    return std::allocator<T>::allocate(n);
  }

  void deallocate(T* p, std::size_t n) noexcept {
    MemoryCount::Deallocated(n * sizeof(T));
    std::allocator<T>::deallocate(p, n);
  }
};

template <class T, class U>
bool operator==(const CountingStdAllocator<T>&, const CountingStdAllocator<U>&) noexcept {
  return true;
}

template <class T, class U>
bool operator!=(const CountingStdAllocator<T>&, const CountingStdAllocator<U>&) noexcept {
  return false;
}

/// amc::SimpleAllocator (the one of amc::allocator) counting its bytes in MemoryCount. A reallocation counts the old
/// and the new block at the same time, as when 'realloc' moves the block.
struct CountingSimpleAllocator : SimpleAllocator {
  void* allocate(std::size_t n) {
    MemoryCount::Allocated(n);
    return SimpleAllocator::allocate(n);
  }

  void* reallocate(void* p, std::size_t oldSz, std::size_t newSz) {
    MemoryCount::Allocated(newSz);
    void* newP = SimpleAllocator::reallocate(p, oldSz, newSz);
    if (p != nullptr) {
      MemoryCount::Deallocated(oldSz);
    }
    return newP;
  }

  void deallocate(void* p, std::size_t n) {
    MemoryCount::Deallocated(n);
    SimpleAllocator::deallocate(p, n);
  }
};

/// The map type 'Map' with an allocator counting its bytes in MemoryCount, of the same kind as its default one.
template <class Map>
struct Counted;

template <class K, class V, class H, class E, class A>
struct Counted<std::unordered_map<K, V, H, E, A>> {
  using type = std::unordered_map<K, V, H, E, CountingStdAllocator<std::pair<const K, V>>>;
};

#ifdef AMC_BENCHMARK_ABSEIL
template <class K, class V, class H, class E, class A>
struct Counted<absl::flat_hash_map<K, V, H, E, A>> {
  using type = absl::flat_hash_map<K, V, H, E, CountingStdAllocator<std::pair<const K, V>>>;
};
#endif

template <class K, class V, class H, class E, class A, class S, std::uintmax_t N, bool kFlat>
struct Counted<HashTable<K, V, H, E, A, S, N, kFlat>> {
  using type =
      HashTable<K, V, H, E, BasicAllocatorWrapper<typename A::value_type, CountingSimpleAllocator>, S, N, kFlat>;
};

/// Sets the counters of the memory of a map built from 'keys' like by Build, untimed: 'Bytes' per element at the end,
/// 'PeakBytes' per element at the peak of its growth (when it holds the old and the new storage), and 'Blocks' per
/// element at the end (the overhead of malloc is per block), with the allocator of Counted<Map> (see MemoryCount).
template <class Map>
void SetMemoryCounters(benchmark::State& state, const std::vector<KeyOf<Map>>& keys) {
  MemoryCount::live = 0;
  MemoryCount::peak = 0;
  MemoryCount::blocks = 0;
  {
    typename Counted<Map>::type m;
    for (std::size_t i = 0; i < keys.size(); ++i) {
      m[keys[i]] = static_cast<uint32_t>(i);
    }
    benchmark::DoNotOptimize(m);
    const auto nbElems = static_cast<double>(keys.size());
    state.counters["Bytes"] = static_cast<double>(MemoryCount::live) / nbElems;
    state.counters["PeakBytes"] = static_cast<double>(MemoryCount::peak) / nbElems;
    state.counters["Blocks"] = static_cast<double>(MemoryCount::blocks) / nbElems;
  }
}

/// Inserts state.range(0) random keys in an empty map, without reserving. Also reports the memory of the map (see
/// SetMemoryCounters), measured after the timed loop.
template <class Map>
void Build(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto keys = MakeKeys<Map>(0, size);
  TypeStats::_stats = TypeStats();
  TypeStats::_stats.start();
  for (auto _ : state) {
    Map m;
    for (uint32_t i = 0; i < size; ++i) {
      m[keys[i]] = i;
    }
    benchmark::DoNotOptimize(m);
  }
  TypeStats::_stats.end();
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * size);
  PrintStats(state);
  SetMemoryCounters<Map>(state, keys);
}

/// Builds a map of state.range(0) random keys with its constructor from the iterators of a std::vector of pairs: a
/// random access range, for which the amc maps reserve room for an estimate of its distinct keys.
template <class Map>
void BuildFromVector(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto keys = MakeKeys<Map>(0, size);
  std::vector<std::pair<KeyOf<Map>, uint32_t>> elems;
  elems.reserve(size);
  for (uint32_t i = 0; i < size; ++i) {
    elems.emplace_back(keys[i], i);
  }
  for (auto _ : state) {
    Map m(elems.begin(), elems.end());
    benchmark::DoNotOptimize(m);
  }
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * size);
}

/// Builds a map of state.range(0) random keys with its constructor from the iterators of an amc::FlatHashMap, which
/// gives its elements in the order of their home groups: a table placing them like it would pile them up while it
/// grows, if it did not have another salt (see the hash function of the hash tables in docs/containers.md).
template <class Map>
void BuildFromFlatMap(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto source = MakeMap<AMCFlatInt>(MakeKeys<AMCFlatInt>(0, size));
  for (auto _ : state) {
    Map m(source.begin(), source.end());
    benchmark::DoNotOptimize(m);
  }
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * size);
}

/// Looks up random keys in a map of state.range(0) elements: all present if 'Hit', all absent otherwise. The lookups
/// are independent from each other: the measured time is a throughput.
template <class Map, bool Hit>
void LookUpImpl(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto keys = MakeKeys<Map>(0, size);
  const Map m = MakeMap<Map>(keys);
  // shuffled hits, as the elements of a dense map are stored in insertion order
  auto lookups = Hit ? keys : MakeKeys<Map>(size, size);
  for (uint32_t i = size; i > 1; --i) {
    std::swap(lookups[i - 1], lookups[static_cast<std::size_t>(HashValue64(size + i) % i)]);
  }
  uint64_t sum = 0;
  std::size_t idx = 0;
  for (auto _ : state) {
    const auto it = m.find(lookups[idx]);
    sum += it == m.end() ? 1U : it->second;
    if (++idx == lookups.size()) {
      idx = 0;
    }
  }
  benchmark::DoNotOptimize(sum);
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
}

template <class Map>
void LookUpHit(benchmark::State& state) {
  LookUpImpl<Map, true>(state);
}

template <class Map>
void LookUpMiss(benchmark::State& state) {
  LookUpImpl<Map, false>(state);
}

/// Rounds of computation after each lookup of LookUpCompute.
constexpr int kComputeRounds = 16;

/// Looks up random keys in a map of state.range(0) elements, half of them present, each lookup followed by a
/// computation on its result (kComputeRounds rounds of a multiply-xorshift of an accumulator), like code using what it
/// finds: the computation bounds the number of lookups in flight, which the independent lookups of LookUpHit and
/// LookUpMiss do not.
template <class Map>
void LookUpCompute(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto keys = MakeKeys<Map>(0, size);
  const Map m = MakeMap<Map>(keys);
  // the present keys at the even positions, absent ones at the odd positions, then shuffled
  auto lookups = MakeKeys<Map>(size, size);
  for (uint32_t i = 0; i < size; i += 2) {
    lookups[i] = keys[i];
  }
  for (uint32_t i = size; i > 1; --i) {
    std::swap(lookups[i - 1], lookups[static_cast<std::size_t>(HashValue64(size + i) % i)]);
  }
  uint64_t acc = 0;
  std::size_t idx = 0;
  for (auto _ : state) {
    const auto it = m.find(lookups[idx]);
    acc += it == m.end() ? 1U : it->second;
    for (int round = 0; round < kComputeRounds; ++round) {
      acc = (acc ^ (acc >> 29U)) * 0xBF58476D1CE4E5B9ULL;
    }
    if (++idx == lookups.size()) {
      idx = 0;
    }
  }
  benchmark::DoNotOptimize(acc);
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
}

/// Erases the oldest key and inserts a new one, at constant size state.range(0).
template <class Map>
void Churn(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto keys = MakeKeys<Map>(0, 2 * size);
  Map m = MakeMap<Map>(std::vector<KeyOf<Map>>(keys.begin(), keys.begin() + size));
  std::size_t head = 0;
  TypeStats::_stats = TypeStats();
  TypeStats::_stats.start();
  for (auto _ : state) {
    m.erase(keys[head]);
    std::size_t inserted = head + size;
    if (inserted >= keys.size()) {
      inserted -= keys.size();
    }
    m[keys[inserted]] = static_cast<uint32_t>(inserted);
    if (++head == keys.size()) {
      head = 0;
    }
  }
  TypeStats::_stats.end();
  benchmark::DoNotOptimize(m);
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
  PrintStats(state);
}

/// Generations of churn of the maps of LookUpHitChurned and LookUpMissChurned: each erases the oldest key and inserts
/// a new one as many times as the map has elements. By 20 generations, amc miss times have stabilized and
/// absl::flat_hash_map is roughly mid-way through its cycle between in-place rehashes.
constexpr uint32_t kChurnGenerations = 20;

/// A map of 'size' random keys, after 'generations' generations of churn (see kChurnGenerations): it holds the keys
/// RandomKey(i) for i from generations * size to (generations + 1) * size - 1. Built once per map type and arguments in
/// a process, as Google Benchmark calls a benchmark function several times, and churning a std::unordered_map of a
/// million elements takes seconds.
template <class Map>
const Map& ChurnedMap(uint32_t size, uint32_t generations) {
  static std::map<std::pair<uint32_t, uint32_t>, std::unique_ptr<Map>> maps;
  std::unique_ptr<Map>& pMap = maps[std::make_pair(size, generations)];
  if (pMap == nullptr) {
    pMap = std::make_unique<Map>();
    Map& m = *pMap;
    for (uint64_t i = 0; i < size; ++i) {
      m[RandomKey(i)] = static_cast<uint32_t>(i);
    }
    const uint64_t end = static_cast<uint64_t>(generations + 1U) * size;
    for (uint64_t i = size; i < end; ++i) {
      m.erase(RandomKey(i - size));
      m[RandomKey(i)] = static_cast<uint32_t>(i);
    }
  }
  return *pMap;
}

/// Looks up random keys, all present if 'Hit', all absent otherwise, in a map of state.range(0) uint32_t keys and
/// values after state.range(1) generations of churn (see ChurnedMap), like LookUpHit and LookUpMiss. Churn moves no
/// element back: the elements inserted while their home group was full stay where they went, which the overflow
/// counters of the amc maps keep counting, and absl::flat_hash_map leaves tombstones in the slots it frees, until it
/// rehashes. The counter LoadFactor gives the load of each map.
template <class Map, bool Hit>
void LookUpChurnedImpl(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const auto generations = static_cast<uint32_t>(state.range(1));
  const Map& m = ChurnedMap<Map>(size, generations);
  // At least 65 536 lookups, so that the branch predictor cannot learn their cycle: the longer probes of a churned map
  // cost mostly mispredictions in the caches
  const std::size_t nbLookups = std::max<std::size_t>(size, 65536);
  std::vector<uint32_t> lookups;
  lookups.reserve(nbLookups);
  if constexpr (Hit) {
    std::vector<uint32_t> present;
    present.reserve(m.size());
    for (const auto& kv : m) {
      present.push_back(kv.first);
    }
    for (std::size_t i = 0; i < nbLookups; ++i) {
      lookups.push_back(present[static_cast<std::size_t>(HashValue64(size + i) % present.size())]);
    }
  } else {
    const uint64_t first = static_cast<uint64_t>(generations + 1U) * size;
    for (std::size_t i = 0; i < nbLookups; ++i) {
      lookups.push_back(RandomKey(first + i));
    }
  }
  uint64_t sum = 0;
  std::size_t idx = 0;
  for (auto _ : state) {
    const auto it = m.find(lookups[idx]);
    sum += it == m.end() ? 1U : it->second;
    if (++idx == lookups.size()) {
      idx = 0;
    }
  }
  benchmark::DoNotOptimize(sum);
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
  state.counters["LoadFactor"] = static_cast<double>(m.load_factor());
}

template <class Map>
void LookUpHitChurned(benchmark::State& state) {
  LookUpChurnedImpl<Map, true>(state);
}

template <class Map>
void LookUpMissChurned(benchmark::State& state) {
  LookUpChurnedImpl<Map, false>(state);
}

/// The arguments of LookUpHitChurned and LookUpMissChurned: new and churned maps of 36 400 and 1 165 000 elements, 74 %
/// of the slots of the index of the amc maps (4 096 and 131 072 groups: fitting in L2 cache, and beyond L3 cache), near
/// their maximum load of 75 %, where churn lengthens probes the most. absl::flat_hash_map (87.5 % max load) is at 56 %
/// there.
void ChurnedArgs(benchmark::Benchmark* b) {
  for (int64_t size : {36400, 1165000}) {
    b->Args({size, 0})->Args({size, kChurnGenerations});
  }
}

/// Sums the values of a map of state.range(0) elements.
template <class Map>
void Iterate(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  const Map m = MakeMap<Map>(MakeKeys<Map>(0, size));
  for (auto _ : state) {
    uint64_t sum = 0;
    for (const auto& kv : m) {
      sum += static_cast<uint32_t>(kv.second);
    }
    benchmark::DoNotOptimize(sum);
  }
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * size);
}

/// Inserts random values in a set, of which a fifth are duplicates, and erases half of them.
template <class Set>
void SetInsertErase(benchmark::State& state) {
  const auto size = static_cast<uint32_t>(state.range(0));
  std::vector<uint32_t> values;
  for (uint32_t i = 0; i < size; ++i) {
    values.push_back(RandomKey(i % (size - size / 5)));
  }
  for (auto _ : state) {
    Set s;
    for (uint32_t v : values) {
      s.insert(v);
    }
    for (uint32_t i = 0; i < size; i += 2) {
      s.erase(values[i]);
    }
    benchmark::DoNotOptimize(s);
  }
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * size);
}

/// Many short-lived maps: each one gets up to kSmallSize elements (some keys inserted twice), is looked up and
/// iterated. state.range(0) percent of them have kSmallSize elements, the other ones 4 times more.
template <class Map>
void SmallMaps(benchmark::State& state) {
  const auto percentSmall = static_cast<uint32_t>(state.range(0));
  uint64_t s = 0;
  uint64_t out = 0;
  for (auto _ : state) {
    const uint32_t size = HashValue64(++s) % 100U < percentSmall ? kSmallSize : 4U * kSmallSize;
    Map m;
    for (uint32_t i = 0; i < size + size / 2; ++i) {
      ++m[RandomKey(s + i % size)];
    }
    for (uint32_t i = 0; i < size; ++i) {
      const auto it = m.find(RandomKey(s + 2 * i));
      out += it == m.end() ? 1U : it->second;
    }
    for (const auto& kv : m) {
      out += kv.second;
    }
  }
  benchmark::DoNotOptimize(out);
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
}

}  // namespace

// From maps fitting in the L1 cache to maps much bigger than the L3 cache
BENCHMARK_TEMPLATE(Build, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, REFString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, AMCString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, REFRelocType)->Arg(100000);
BENCHMARK_TEMPLATE(Build, AMCRelocType)->Arg(100000);
BENCHMARK_TEMPLATE(Build, AMCFlatRelocType)->Arg(100000);

// From the iterators of a vector and of a FlatHashMap. The SmallHashMap, not charted, checks that its construction
// beyond its inline capacity stays close to HashMap.
BENCHMARK_TEMPLATE(BuildFromVector, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromVector, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromVector, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromVector, AMCSmallInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromFlatMap, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromFlatMap, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromFlatMap, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);

BENCHMARK_TEMPLATE(LookUpHit, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpHit, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpHit, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpHit, REFString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpHit, AMCString)->RangeMultiplier(100)->Range(100, 1000000);

BENCHMARK_TEMPLATE(LookUpMiss, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpMiss, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpMiss, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpMiss, REFString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpMiss, AMCString)->RangeMultiplier(100)->Range(100, 1000000);

BENCHMARK_TEMPLATE(LookUpCompute, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpCompute, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpCompute, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);

BENCHMARK_TEMPLATE(Churn, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Churn, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Churn, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Churn, REFString)->Arg(100000);
BENCHMARK_TEMPLATE(Churn, AMCString)->Arg(100000);
BENCHMARK_TEMPLATE(Churn, REFRelocType)->Arg(100000);
BENCHMARK_TEMPLATE(Churn, AMCRelocType)->Arg(100000);
BENCHMARK_TEMPLATE(Churn, AMCFlatRelocType)->Arg(100000);

// Near the maximum load of the amc maps, new and churned (see ChurnedArgs)
BENCHMARK_TEMPLATE(LookUpHitChurned, REFInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(LookUpHitChurned, AMCInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(LookUpHitChurned, AMCFlatInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(LookUpMissChurned, REFInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(LookUpMissChurned, AMCInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(LookUpMissChurned, AMCFlatInt)->Apply(ChurnedArgs);

BENCHMARK_TEMPLATE(Iterate, REFInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Iterate, AMCInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Iterate, AMCFlatInt)->RangeMultiplier(100)->Range(100, 1000000);

BENCHMARK_TEMPLATE(SetInsertErase, REFIntSet)->Arg(1000)->Arg(100000);
BENCHMARK_TEMPLATE(SetInsertErase, AMCIntSet)->Arg(1000)->Arg(100000);
BENCHMARK_TEMPLATE(SetInsertErase, AMCFlatIntSet)->Arg(1000)->Arg(100000);

// 90 % and 50 % of small maps
BENCHMARK_TEMPLATE(SmallMaps, REFInt)->Arg(90)->Arg(50);
BENCHMARK_TEMPLATE(SmallMaps, AMCInt)->Arg(90)->Arg(50);
BENCHMARK_TEMPLATE(SmallMaps, AMCFlatInt)->Arg(90)->Arg(50);
BENCHMARK_TEMPLATE(SmallMaps, AMCSmallInt)->Arg(90)->Arg(50);

// absl::flat_hash_map (the Swiss tables of Abseil), with the option AMC_BENCHMARK_ABSEIL
#ifdef AMC_BENCHMARK_ABSEIL
BENCHMARK_TEMPLATE(Build, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, ABSLString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Build, ABSLRelocType)->Arg(100000);
BENCHMARK_TEMPLATE(BuildFromVector, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(BuildFromFlatMap, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpHit, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpHit, ABSLString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpMiss, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpMiss, ABSLString)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(LookUpCompute, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Churn, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(Churn, ABSLString)->Arg(100000);
BENCHMARK_TEMPLATE(Churn, ABSLRelocType)->Arg(100000);
BENCHMARK_TEMPLATE(LookUpHitChurned, ABSLInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(LookUpMissChurned, ABSLInt)->Apply(ChurnedArgs);
BENCHMARK_TEMPLATE(Iterate, ABSLInt)->RangeMultiplier(100)->Range(100, 1000000);
BENCHMARK_TEMPLATE(SetInsertErase, ABSLIntSet)->Arg(1000)->Arg(100000);
BENCHMARK_TEMPLATE(SmallMaps, ABSLInt)->Arg(90)->Arg(50);
#endif
}  // namespace amc

BENCHMARK_MAIN();
