# Benchmarks

How the amc containers compare to the standard ones, as measured by the benchmarks of [benchmark/](../benchmark), trade-offs included.

- [Method](#method)
- [Vectors](#vectors)
- [SmallVector](#smallvector)
- [FlatSet](#flatset)
- [SmallSet](#smallset)
- [Hash maps](#hash-maps)
- [Re-running the benchmarks](#re-running-the-benchmarks)
- [Numbers](#numbers)

## Method

The charts are drawn by [benchmark/plot_benchmarks.py](../benchmark/plot_benchmarks.py) from the results stored in [docs/benchmarks](benchmarks), which [one command](#re-running-the-benchmarks) refreshes. Each benchmark runs in its own process, pinned to one core of an idle machine, and keeps the median of its repetitions (9 for the stored results of GCC 13 and Clang 23, 5 for the other ones and by default). The standard library of GCC 13 and Clang 23 is libstdc++ 13. The benchmarks are built in C++17, except the `SmallSet` ones, built in C++20 for their single comparison per element (see [SmallSet](#smallset)).

Beyond the L3 cache, results vary by 15 to 25 % between runs. Now and then, a process measures about 10 % more than the others (once 45 %), whatever the size of the data, which its repetitions do not reveal.

The "complex" types are 16 byte structures owning a heap buffer: copying one allocates, moving one steals the buffer. The first one is declared trivially relocatable, the second one is not.

The [tables](#numbers) of MSVC 19.51 and of Clang 23 for Windows (`clang++` with the standard library of MSVC) come from an Intel Core i7-6700 under Windows 10, measured on 12 December 2026 with the version of amc of that day (the vectors on 4 December), without pinning: compare them with each other rather than with the other results. On this Skylake, the microcode fix of the JCC erratum makes times depend on the placement of the code (up to 48 % for `Iterate<AMCInt>` with MSVC), which `/QIntel-jcc-erratum` removes. The small sets are noisy: between two runs, on 8 and 12 December, the times of the standard ones differ by 5 % with Clang and 12 % with MSVC (medians), and by up to 3.3 times.

There, the lookups of integers in the amc maps are 1.15 to 2.3 times slower than the ones of `absl::flat_hash_map` with Clang, and from 1.45 times slower to 1.1 times faster with MSVC (from 1.45 times slower to 1.4 times faster on Zen 5). In a map of 100 integers, they are 1.8 to 2.7 times slower than the ones of `std::unordered_map`. Part of it comes from `std::hash` of the standard library of MSVC, FNV-1a over the bytes of the integer, which the amc maps use and `absl::flat_hash_map` does not: on Zen 5, FNV-1a makes the lookups in an `amc::HashMap` of 100 integers twice as slow. After churn, their misses slow down less than the ones of Abseil (1.2 to 1.5 times as long as in a new map, against 1.5 to 2.4 times): those of `amc::FlatHashMap` then take 0.82 to 0.97 times as long as the ones of Abseil, those of `amc::HashMap` 0.98 to 1.33 times.

The tables of GCC 15 and Clang 21 come from virtual machines, whose hash map results are described in [Intel Xeon](#intel-xeon) and [aarch64](#aarch64), and the ones of Apple Clang 21 from an Apple M5 Pro (see [aarch64](#aarch64)).

## Vectors

![amc::vector vs std::vector](bench_vectors.svg)

The gains come from trivially relocatable types, whose elements are shifted with one `memmove` instead of one move per element. `std::vector` already does this for trivially copyable types like `uint32_t`. Other types get the same algorithms as with `std::vector`.

`amc::vector` doubles its capacity up to 4 KiB, then grows it by 1.5 to save memory, like the MSVC standard library. Beyond 1 KiB, trivially relocatable types grow with `realloc`, which can extend a block without copying it: growing a `uint32_t` vector to 1 million elements is 2.1 to 2.2 times faster than with `std::vector`. For the other types, the smaller factor costs time in large vectors.

For the complex types, inserting at the end and erasing at the front is slower than with `std::vector`, an effect of glibc: each iteration allocates and frees about 2 400 element buffers, and the temporary copy which libstdc++ makes before inserting happens to keep glibc from returning the top of the heap to the system (`M_TRIM_THRESHOLD`). `amc::vector` takes about 34 page faults per iteration, `std::vector` about 1. With the trimming disabled (`GLIBC_TUNABLES=glibc.malloc.trim_threshold=1073741824`), `amc::vector` is 1.2 times faster for the trivially relocatable type, and as fast for the other one.

## SmallVector

![amc::SmallVector vs std::vector](bench_smallvector.svg)

`amc::SmallVector<T, N>` stores up to `N` elements in the object itself, without allocating. Here, vectors are filled by `emplace_back`, read and destroyed: a given share of them stays within the inline capacity of 16 elements, the others grow to 17 to 64 elements, on the heap. The more vectors stay small, the bigger the gain: up to 3.5 to 3.9 times for `uint32_t`, and 1.5 to 1.6 times for the complex types. When all of them outgrow the inline storage, `SmallVector` is still 1.01 to 1.2 times faster than `std::vector` for the complex types.

`amc::vector` is 1.03 to 1.37 times faster than `std::vector` here, except for the complex type which is not trivially relocatable with Clang (from 7 % slower to 10 % faster).

## FlatSet

![amc::FlatSet and the hash sets vs std::set and std::unordered_set](bench_sets.svg)

`amc::FlatSet` is a sorted vector: an insertion or an erasure shifts the following elements. This is fast for small sets of trivially relocatable types, but its cost grows with the size: erasing all the elements of a `uint32_t` set in random order is competitive with `std::set` up to 10 000 elements, and 4.4 to 4.55 times slower with 100 000. For types which are not trivially relocatable, `std::set` inserts and erases faster.

When the order does not matter, `amc::HashSet` and `amc::FlatHashSet` (see [Hash maps](#hash-maps)) insert 200 values 2.0 to 2.5 times faster than `amc::FlatSet`, and erase all the elements 2.3 to 130 times faster (100 to 100 000 elements), `amc::FlatHashSet` 1.1 to 1.85 times faster than `amc::HashSet`.

![uint32_t set lookups by number of elements](bench_set_lookups.svg)

Lookup time mostly depends on where the set fits in the cache hierarchy: per element, `amc::FlatSet<uint32_t>` takes 4 bytes, `std::set` and `std::unordered_set` 40 to 50 bytes. The values are pseudo random (consecutive integers never collide with the identity hash of libstdc++). **Independent** lookups measure a throughput, as the CPU overlaps their cache misses; in **chained** lookups, each value depends on the previous result, which gives the latency of one lookup.

- With 1 000 000 elements, `amc::FlatSet` (4 MB) still fits in the L3 cache, the node based sets (40 to 50 MB) do not: its lookup latency is 6.1 times lower than the one of `std::unordered_set`.
- The hash sets are 1.6 to 5.2 times faster than `amc::FlatSet` for independent lookups, and up to 2.25 times faster for chained ones, up to 1 000 000 elements. Beyond the L3 cache (10 000 000 elements), a chained lookup of `amc::HashSet` waits for two cache misses (index, then element) and takes 1.35 times as long as one of `amc::FlatSet`, while `amc::FlatHashSet`, whose elements are in its index, is 1.2 to 1.3 times faster than `amc::FlatSet`.
- For scalar types ordered by `std::less` or `std::greater`, the binary search of `amc::FlatSet` is branchless: a conditional move, never mispredicted, selects the next half, and beyond the L1 cache each step prefetches the 4 elements which the next two steps may compare. With costlier comparisons (strings, comparators dereferencing pointers), it keeps `std::lower_bound`.
- GCC compiles the tree search of `std::set` with branches, Clang with conditional moves: with GCC, mispredictions serialize the independent lookups of `std::set`, barely faster than chained ones.

## SmallSet

![amc::SmallSet vs std::set](bench_smallset.svg)

`amc::SmallSet<T, N>` keeps up to `N` elements unsorted in an inline vector: an insertion is a linear search and a `push_back`, without allocation. Beyond `N`, it moves them to its set type, `std::set` by default. The charts compare `N = 16` to the other sets, among them `amc::FlatHashSet` (not for strings, which are not trivially relocatable with libstdc++) and `amc::SmallHashSet<T, 16>`, which searches up to 16 elements inline like `SmallSet`, then indexes them like a `HashSet`.

For `uint32_t`:

- **Mostly small sets**: filling a `SmallSet` of up to 16 elements costs 1.4 to 2.7 ns per element, 3.4 to 10.1 times less than `std::set`, `amc::FlatSet` and `amc::HashSet`. With 10 % of large sets though, the default `SmallSet<T, 16>`, which then allocates a `std::set` node per element, is already 2.15 to 2.5 times slower than a `SmallSet` whose set type is an `amc::FlatSet`.
- **`SmallSet<T, N, std::less<T>, amc::allocator<T>, amc::FlatSet<T>>`** is the fastest from 99 % (GCC) or 100 % (Clang) of small sets: 6.5 to 7.9 times faster than `std::set` when all the sets are small, 2.9 to 3.4 times when all are large.
- **`amc::SmallHashSet<T, 16>`** is the fastest below this share: 1.3 to 2.5 times faster than a `SmallSet` with an `amc::FlatSet` up to 90 % of small sets, and 1.14 to 1.7 times faster than `amc::HashSet`. When all the sets are small, it is as fast as `SmallSet` with Clang, 1.37 times slower with GCC.
- **`amc::HashSet`** is 2.0 to 2.2 times faster than a `SmallSet` with an `amc::FlatSet` when all the sets are large, and 2.5 to 3.6 times faster than `std::unordered_set`. `amc::FlatHashSet` is within 1.2 times of it.
- **Lookups**: up to 16 elements, `amc::SmallHashSet` compares the keys without branches, 1.5 to 4.5 times faster than the linear search of `SmallSet`. With GCC, the one of `SmallSet` is up to 1.9 times faster than `std::set` and 1.15 to 1.45 times faster than `amc::HashSet` and `amc::FlatHashSet`, but the branchless binary search of `amc::FlatSet` is 1.55 to 2.2 times faster from 4 elements. With Clang, these three are within 1.5 times of each other.

For short `std::string`:

- From C++20, the linear search compares the key once per element, with `operator<=>`, instead of twice with the comparator (conditions in [SmallSet](containers.md#smallset)): in C++17, lookups are about twice as slow with Clang 23.
- Filling a `SmallSet` of up to 16 strings costs 2.9 to 3.6 times less per element than a `std::set`, and its lookups are up to 1.6 times faster (10 % slower at 2 elements with GCC). It is faster than `std::set` from 50 % of small sets, and 2.2 to 2.6 times faster when all are small (then also 1.6 times faster than `std::unordered_set`). Strings are not trivially relocatable, though: a large `SmallSet` with an `amc::FlatSet` fills 1.7 to 2.2 times slower than with a `std::set` at 256 elements, and 10 to 17 times at 4096.
- **`amc::HashSet<std::string>`** is the fastest whatever the share of small sets: 1.3 times faster than `SmallSet` when all the sets are small, 4.9 to 5.4 times when all are large, 2.0 to 2.35 times faster than `std::unordered_set` and 1.09 to 1.3 times faster than `amc::SmallHashSet`. Its lookups take 12.5 to 15 ns at any size, against 8.8 to 22 ns for the linear searches of `SmallSet` and `SmallHashSet` up to 16 elements, but its fills cost 1.04 to 3.9 times as much per element there.

![Sets by number of elements](bench_smallset_sizes.svg)

In short, for integers, enumerations, pointers or small trivially relocatable types, choose `amc::SmallHashSet<T, N>` when the sets need no ordered iteration, and a `SmallSet` with an `amc::FlatSet` when nearly all of them are small (99 to 100 % here). Like for `SmallVector`, choose `N` to cover most of them. For strings, choose `amc::HashSet`, or the default `SmallSet` for ordered sets which are mostly small. Keep `std::set` for ordered sets of strings which are mostly large, and for other types with costly comparisons.

## Hash maps

![amc::HashMap and FlatHashMap vs std::unordered_map and absl::flat_hash_map](bench_hashmaps.svg)

[benchmark/hashmaps_benchmark.cpp](../benchmark/hashmaps_benchmark.cpp) compares `amc::HashMap` and `amc::FlatHashMap` with `std::unordered_map` and [`absl::flat_hash_map`](https://abseil.io/docs/cpp/guides/container) ("Abseil" below), the Swiss table of [Abseil](https://github.com/abseil/abseil-cpp) 20260817, each with its default hash function: `std::hash` for `std::unordered_map` and the amc maps (the identity for integers in libstdc++, which the amc maps mix), `absl::Hash` for Abseil. Abseil keeps its elements in its slots, beside one control byte per slot, and grows when 87.5 % full. `amc::FlatHashMap` only takes trivially relocatable elements (not `std::string` with libstdc++). Their design is described in [hashtables.md](hashtables.md).

The keys are pseudo random. Build inserts them one by one, without reserving. Build from a vector and Build from a FlatHashMap call the constructor from the iterators of a `std::vector` of pairs or of an `amc::FlatHashMap`. Hits and misses are independent lookups (a throughput). Lookup then compute follows each lookup, half of them hits, by 16 multiply-xorshifts of its result (about 80 cycles), like code using what it finds. The new and churned maps hold 36 400 or 1 165 000 elements, 74 % of the index of the amc maps, near their maximum load: churned ones after 20 generations of churn, each erasing the oldest key and inserting a new one as many times as the map has elements. With both compilers:

- **Large maps** (1 million `uint32_t`): `amc::HashMap` builds 14 to 14.5 times faster than `std::unordered_map`, and erases and inserts at constant size 15 to 15.5 times faster; against Abseil, 1.25 and 2.8 to 3.1 times faster. Its misses usually stop at the home group: 9.4 to 10.6 times faster than `std::unordered_map`, from 1.1 times slower (Clang) to 1.17 times faster than Abseil. Its hits read the index, then the element: 2.2 times faster than `std::unordered_map`, but 1.15 to 1.45 times slower than Abseil. `amc::FlatHashMap` hits 1.4 to 1.5 times faster than `amc::HashMap` (as fast as Abseil with Clang, 1.23 times faster with GCC), but erases and inserts 1.4 times slower.
- **Small maps** (up to 10 000 `uint32_t`): the lookups of `amc::HashMap` are 1.15 to 1.55 times faster than the ones of `std::unordered_map` when they succeed, 1.85 to 2.3 times when they fail. Against Abseil, they take 0.92 to 1.29 times its time when they succeed, 0.73 to 1.15 times when they fail. Building 10 000 elements is 2.9 to 3.4 times faster than with `std::unordered_map`, and within 8 % of Abseil (1.4 to 1.5 times faster for 100), and erasing and inserting is 4.6 to 4.8 times faster than with Abseil (1.25 to 1.35 times for 100).
- **Construction from a vector** of pairs, for which the amc maps and Abseil reserve room: it is 2.0 to 3.1 times faster than inserting one by one for `amc::HashMap`, 1.75 to 5.1 times for `amc::FlatHashMap` and 1.4 to 3.1 times for Abseil, and changes `std::unordered_map` by less than 10 %. `amc::HashMap` is then 5.1 to 5.4 times (100 elements) to 29 to 30 times (a million) faster than `std::unordered_map`, and from 1.02 times slower to 2.2 times faster than Abseil. The elements of an `amc::FlatHashMap` come in the order of their home groups, but the salt of each table and the reserved room keep them from piling up: `amc::HashMap` builds from one within 1.36 times of its time from a vector.
- **Lookup then compute**: up to 10 000 elements, all the maps take 16 ns per lookup, the computation hiding the lookups. At a million, `amc::FlatHashMap`, which asks for the cache line of the element with the one of the fingerprints, takes 21 to 22 ns: 1.55 to 1.65 times less than `amc::HashMap` (index, then element), 1.35 times less than Abseil and 5.9 to 6.0 times less than `std::unordered_map`.
- **Churn near the maximum load**: after 20 generations, the misses of `amc::HashMap` take 1.7 to 2.0 times as long as in a new map in the L2 cache (36 400 elements), 1.7 times beyond the L3 cache (1 165 000), and slow down no more. The ones of Abseil, at 56 % load, take 3.5 to 3.6 times as long in the L2 cache, 2.1 to 2.2 times beyond the L3 cache: it marks the slots it frees as deleted, which lengthens its misses until it rehashes in place, every 45 generations here (from 1.5 to 12 ns with Clang in the L2 cache). The churned misses of `amc::HashMap` are then 1.95 to 2.3 times as fast as the ones of Abseil in the L2 cache, 1.1 to 1.4 times beyond the L3 cache. Hits change less: up to 1.28 times as long for the amc maps, up to 1.02 times for Abseil.
- **Iteration**: `amc::HashMap` reads its array of elements, 0.21 to 0.29 ns per element at any size: 2.8 to 216 times faster than `std::unordered_map` (100 to 1 million elements), and from as fast (100 elements with Clang) to 25 times faster than Abseil. `amc::FlatHashMap` visits all the slots of its index, 3.1 to 6.0 times slower than `amc::HashMap`.
- **Strings** of 20 to 30 characters (`amc::HashMap` only): building a million is 8.6 times faster than with `std::unordered_map` and 3.7 to 3.75 times faster than with Abseil, which hashes the keys again when it grows (`amc::HashMap` stores the hashes). Erasing and inserting at constant size (100 000 strings) is 2.45 to 2.6 and 2.1 to 2.15 times faster. The lookups are 1.5 to 1.95 times slower than the ones of Abseil, because `std::hash` of libstdc++ is slower than `absl::Hash` for such strings: with a common hash function ([below](#against-other-hash-maps)), the hits are within 1.25 times of the ones of Abseil, and the misses faster.
- **Complex values**, trivially relocatable: `amc::HashMap` builds within 4 % of Abseil and 1.2 times faster than `std::unordered_map`, and erases and inserts 1.45 to 1.7 times faster than Abseil, 1.8 to 2.15 times faster than `std::unordered_map`.
- **Sets** of `uint32_t` (insertions, a fifth of them duplicates, then erasure of half of the values): `amc::HashSet` is 3.3 to 4.4 times faster than `std::unordered_set`, 1.3 to 1.35 times faster than `absl::flat_hash_set` with 1 000 values and 1.2 times slower with 100 000. `amc::FlatHashSet` is 1.2 times slower than `amc::HashSet` with 1 000 values, and 1.07 times faster with 100 000.

### Memory

The `Build` benchmarks also report the bytes per element that each map requests from its allocator, at the end and at the peak of its growth, when it holds its old and its new storage (counters `Bytes` and `PeakBytes`). They count neither the overhead of `malloc`, which matters for the nodes of `std::unordered_map` (a 16 bytes node takes 32 bytes with glibc), nor the characters of the strings. With libstdc++ 13, end / peak:

| Bytes per element      | `std::unordered_map` | `absl::flat_hash_map`  | `amc::HashMap` | `amc::FlatHashMap` |
| ---------------------- | -------------------: | ---------------------: | -------------: | -----------------: |
| 100 `uint32_t`         | 26.2 / 26.2          | 11.6 / 17.4            | 22.6 / 28.6    | 19.3 / 25.1        |
| 10 000 `uint32_t`      | 24.2 / 24.2          | 14.7 / 22.1            | 27.9 / 34.4    | 23.0 / 34.4        |
| 1 000 000 `uint32_t`   | 27.6 / 28.7          | 18.9 / 28.3            | 17.8 / 22.0    | 14.7 / 22.0        |
| 100 strings            | 66.2 / 66.2          | 52.2 / 78.2            | 73.8 / 105.5   |                    |
| 10 000 strings         | 64.2 / 64.2          | 67.2 / 100.8           | 93.4 / 127.0   |                    |
| 1 000 000 strings      | 67.6 / 67.6          | 86.0 / 129.0           | 59.8 / 81.3    |                    |

The index of the amc maps has a power of two of groups, and the array of the dense storage a power of two of places: they take more memory just above a power of two, like at 10 000 elements, and less at a million, where their peak is 22 bytes per element against 28 to 29 for the other maps. `amc::HashMap` stores the hash of each string beside it (8 bytes per element), never to hash a key again.

### SmallHashMap

![amc::SmallHashMap vs std::unordered_map](bench_smallhashmap.svg)

`amc::SmallHashMap<K, V, N>` neither hashes nor allocates up to `N` elements. For short-lived maps, filled, looked up and iterated, 90 % of them with 8 keys and the others 32, `SmallHashMap<uint32_t, uint32_t, 8>` takes 64 to 71 ns per map: 4.6 to 4.7 times less than `std::unordered_map`, 1.7 to 2.1 times less than `amc::HashMap` and `amc::FlatHashMap`, and 2.5 to 2.55 times less than Abseil.

### Against other hash maps

A separate program (not in this repository) compares the hash tables of this version of amc with Boost 1.92 (`boost::unordered_flat_map`, "Boost" below, and `boost::unordered_node_map`), Abseil 20260817, `ankerl::unordered_dense` 5.3.3, emhash8 1.3.0, `tsl::robin_map` 1.4.1, `ska::bytell_hash_map` (Malte Skarupke, 2018) and `std::unordered_map`:

- `uint64_t` values, and the hash function of `ankerl::unordered_dense` (wyhash), declared avalanching: Boost, `ankerl::unordered_dense` and `amc::HashMap` use its results as they are, while `amc::FlatHashMap` still salts them, with one 64-bit multiplication by an odd number drawn from its salt.
- Random `uint64_t` keys (1 000, 100 000 and 10 million elements), or strings of 20 to 30 characters (1 000, 100 000 and 1 million, without `amc::FlatHashMap`).
- The workloads above, plus Churn, which erases the oldest key and inserts a new one, and Iterate, which sums the values.
- GCC 13 and Clang 23, `-O3 -march=x86-64-v3`, Zen 5, pinned to one core, all the benchmarks in one process in a random order, median of 9 repetitions: those of half of the cells are within 3.9 % of each other, the builds vary the most.

Geometric mean of the time divided by the one of the fastest map, for each workload, key type and size, with GCC 13 (lower is better; `amc::FlatHashMap` over the `uint64_t` keys only):

| Map                         | All  | `uint64_t` | Strings | All but Iterate | Build | Build from a vector | FindHit | FindMiss | Lookup then compute | Churn | Iterate |
| --------------------------- | ---: | ---------: | ------: | --------------: | ----: | ------------------: | ------: | -------: | ------------------: | ----: | ------: |
| `amc::HashMap`              | 1.18 | 1.25       | 1.12    | 1.14            | 1.11  | 1.00                | 1.35    | 1.14     | 1.19                | 1.11  | 1.44    |
| `ankerl::unordered_dense`   | 1.36 | 1.55       | 1.20    | 1.44            | 1.21  | 2.01                | 1.42    | 1.39     | 1.18                | 1.55  | 1.00    |
| `emhash8::HashMap`          | 1.71 | 1.81       | 1.62    | 1.86            | 1.99  | 2.51                | 1.43    | 2.37     | 1.19                | 2.03  | 1.04    |
| `amc::FlatHashMap`          | 1.72 | 1.72       |         | 1.31            | 1.46  | 1.40                | 1.45    | 1.40     | 1.01                | 1.23  | 8.76    |
| `boost::unordered_flat_map` | 1.82 | 1.94       | 1.71    | 1.51            | 1.69  | 3.32                | 1.25    | 1.07     | 1.02                | 1.58  | 5.55    |
| `absl::flat_hash_map`       | 1.95 | 1.97       | 1.92    | 1.58            | 1.65  | 2.15                | 1.26    | 1.55     | 1.03                | 2.22  | 6.70    |
| `tsl::robin_map`            | 2.44 | 2.39       | 2.50    | 1.90            | 2.38  | 2.47                | 1.14    | 3.36     | 1.11                | 1.86  | 11.23   |
| `boost::unordered_node_map` | 2.73 | 3.53       | 2.12    | 2.25            | 3.65  | 7.25                | 1.48    | 1.26     | 1.23                | 2.12  | 8.80    |
| `ska::bytell_hash_map`      | 3.03 | 3.44       | 2.67    | 2.52            | 3.50  | 6.37                | 1.35    | 3.39     | 1.09                | 2.31  | 9.08    |
| `std::unordered_map`        | 6.41 | 7.97       | 5.16    | 4.62            | 6.08  | 12.05               | 2.19    | 7.45     | 1.67                | 4.87  | 45.92   |

With Clang 23, the means are within 0.11 of these (`amc::HashMap` 1.20, `ankerl::unordered_dense` 1.33, emhash8 1.71, `amc::FlatHashMap` 1.75, Boost 1.81, Abseil 1.89). Times of some cells, with GCC 13:

| ns per operation                           | `amc::HashMap` | `amc::FlatHashMap` | `ankerl::unordered_dense` | `boost::unordered_flat_map` | `absl::flat_hash_map` | `std::unordered_map` |
| ------------------------------------------ | -------------: | -----------------: | ------------------------: | --------------------------: | --------------------: | -------------------: |
| Build, 1 000 `uint64_t`                    | 5.07           | 7.24               | 8.81                      | 11.3                        | 7.63                  | 29.8                 |
| Build, 10 000 000 `uint64_t`               | 52.5           | 50.1               | 50.2                      | 33.7                        | 40.0                  | 468                  |
| Build from a vector, 10 000 000 `uint64_t` | 17.0           | 21.4               | 32.3                      | 31.5                        | 38.7                  | 469                  |
| FindHit, 1 000 `uint64_t`                  | 1.32           | 1.62               | 1.70                      | 1.62                        | 1.42                  | 2.93                 |
| FindHit, 10 000 000 `uint64_t`             | 32.1           | 28.3               | 37.0                      | 28.3                        | 27.1                  | 52.4                 |
| FindMiss, 1 000 `uint64_t`                 | 1.37           | 1.55               | 1.49                      | 1.28                        | 1.81                  | 12.0                 |
| FindMiss, 10 000 000 `uint64_t`            | 17.2           | 21.4               | 17.8                      | 11.7                        | 15.7                  | 63.6                 |
| Lookup then compute, 10 000 000 `uint64_t` | 143            | 81.8               | 145                       | 88.0                        | 84.6                  | 234                  |
| Churn, 1 000 `uint64_t`                    | 6.79           | 6.30               | 13.0                      | 4.71                        | 7.95                  | 25.1                 |
| Churn, 100 000 `uint64_t`                  | 8.67           | 9.65               | 17.8                      | 26.6                        | 45.1                  | 48.2                 |
| Churn, 10 000 000 `uint64_t`               | 67.8           | 81.0               | 86.5                      | 65.3                        | 108                   | 429                  |
| Iterate, 10 000 000 `uint64_t`             | 0.38           | 1.98               | 0.35                      | 1.23                        | 3.62                  | 80.5                 |
| Build, 1 000 000 strings                   | 69.4           |                    | 68.5                      | 265                         | 286                   | 682                  |
| FindHit, 1 000 000 strings                 | 110            |                    | 115                       | 94.9                        | 116                   | 144                  |
| FindMiss, 1 000 000 strings                | 8.61           |                    | 13.3                      | 7.01                        | 12.4                  | 124                  |
| Churn, 100 000 strings                     | 47.9           |                    | 56.9                      | 97.7                        | 87.5                  | 119                  |
| Churn, 1 000 000 strings                   | 59.7           |                    | 74.7                      | 147                         | 176                   | 554                  |

`amc::HashMap` is the fastest of these maps on average: 1.1 to 1.15 times faster than `ankerl::unordered_dense`, 1.5 times faster than Boost, 1.6 to 1.65 times faster than Abseil and 2.5 to 2.55 times faster than `ska::bytell_hash_map` (geometric means of the ratios of their times, GCC 13 and Clang 23).

- **Churn**, the usual pattern of long-lived maps, is what it is built for: 1.35 to 1.4 times faster than `ankerl::unordered_dense`, 1.4 to 1.65 times faster than Boost and 2.0 to 2.15 times faster than Abseil, thanks to its overflow counters (no tombstones) and to the reuse of the holes of its dense storage.
- **Build**: from a vector of pairs, 1.85 to 3.3 times faster than these three maps. Key by key, 1.1 to 1.15 times faster than `ankerl::unordered_dense` and 1.5 to 1.6 times faster than Boost and Abseil, but 1.2 to 1.55 times slower than them for 10 million `uint64_t`, and 3.5 to 4.1 times faster for a million strings, which they hash again when they grow.
- **Lookups**: its hits, which read the index and then the element, are 1.07 to 1.23 times slower than the ones of Boost and Abseil; `ankerl::unordered_dense`, which also keeps its elements in an array apart from its index, hits from 1.05 times slower to 1.02 times faster. Its misses are 1.06 to 1.15 times slower than the ones of Boost, the fastest, and 1.3 to 1.35 times faster than the ones of Abseil.
- **Iteration**: 1.4 to 1.5 times slower than `ankerl::unordered_dense` and emhash8 (0.20 to 0.38 ns per element), 3.8 to 4.65 times faster than Boost and Abseil.
- `ska::bytell_hash_map`, which follows a chain of slots without SIMD, hits within 2 % of `amc::HashMap`, but misses 2.8 to 3.0 times slower and builds 3.0 to 3.15 times slower.

`amc::FlatHashMap`, whose elements are in the slots of its index, is slower than `amc::HashMap` in the caches, as it mixes the hashes (1.62 against 1.32 ns per hit at 1 000 elements), and faster beyond (28.3 against 32.1 ns at 10 million). When a computation depends on each lookup, its hits wait for one memory access instead of two: 82 ns at 10 million elements, 1.75 to 1.8 times less than `amc::HashMap` and `ankerl::unordered_dense`, within 8 % of Boost and Abseil. Its iteration visits all the slots: 5.1 to 5.3 times slower than `amc::HashMap`.

At a million `uint64_t` keys and values, `amc::HashMap` takes 26.2 bytes per element, `amc::FlatHashMap` 27.3, `ankerl::unordered_dense` 28.3, Boost 33.6, Abseil and `ska::bytell_hash_map` 35.7, emhash8 and `std::unordered_map` 43.6, `tsl::robin_map` 50.3.

**Structured keys**: the same program builds maps of a million `uint64_t` keys chosen, or inserted in an order, which some tables handle badly, and looks them up. The table gives the times with random keys (the ones of Build), then the time of each scenario divided by the one with random keys for the same map (GCC 13), and the worst of these ratios with each compiler:

- From a map: the constructor from the iterators of a map of the same type holding the random keys, or a loop of insertions in their order.
- Grouped: the random keys sorted by the 12 low bits of their hash, or by its 12 high bits (about sorted by hash).
- Low shard: other random keys, those whose hash is a multiple of 16, like a shard of a partitioning by the low bits of the same hash. High shard: those whose hash is below 2^60 (a partitioning by its 4 high bits).

| Map                         | Random keys, ns: build / hit | From a map: constructor / insertions | Grouped: low / high bits | Low shard: build / hits | High shard: build / hits | Worst: GCC 13 / Clang 23 |
| --------------------------- | ---------------------------: | -----------------------------------: | -----------------------: | ----------------------: | -----------------------: | -----------------------: |
| `amc::HashMap`              | 15.1 / 21.4                  | 0.84 / 0.95                          | 1.00 / 1.00              | 0.93 / 0.99             | 0.98 / 1.00              | 1.00 / 1.02              |
| `amc::FlatHashMap`          | 14.0 / 19.8                  | 0.63 / 1.00                          | 1.00 / 1.00              | 0.99 / 1.01             | 0.99 / 1.00              | 1.01 / 1.03              |
| `std::unordered_map`        | 240 / 43.1                   | 0.84 / 0.57                          | 1.02 / 1.03              | 1.02 / 1.00             | 1.01 / 1.00              | 1.03 / 1.02              |
| `ska::bytell_hash_map`      | 61.0 / 18.0                  | 1.28 / 1.19                          | 1.00 / 0.99              | 0.98 / 1.00             | 0.99 / 1.00              | 1.28 / 1.34              |
| `emhash8::HashMap`          | 50.0 / 27.9                  | 0.75 / 1.00                          | 0.88 / 1.00              | 1.43 / 1.86             | 1.02 / 0.99              | 1.86 / 1.85              |
| `absl::flat_hash_map`       | 16.5 / 19.1                  | 1.18 / 0.98                          | 2.16 / 1.01              | 1.17 / 1.07             | 1.79 / 1.12              | 2.16 / 2.33              |
| `tsl::robin_map`            | 46.4 / 18.3                  | 0.36 / 0.42                          | 3.71 / 1.00              | 1.43 / 2.92             | 1.00 / 1.02              | 3.71 / 4.37              |
| `boost::unordered_flat_map` | 18.4 / 16.1                  | 8.02 / 8.28                          | 0.99 / 8.45              | 1.44 / 1.16             | 36.7 / 28.0              | 36.7 / 37.0              |
| `boost::unordered_node_map` | 170 / 29.7                   | 1.81 / 1.12                          | 1.00 / 1.27              | 1.15 / 1.31             | 7.58 / 40.3              | 40.3 / 37.5              |
| `ankerl::unordered_dense`   | 17.8 / 25.9                  | 0.76 / 1.01                          | 0.98 / 7.84              | 1.73 / 1.23             | 50.1 / 23.4              | 50.1 / 52.9              |

Boost and `ankerl::unordered_dense` take the home group from the high bits of an avalanching hash, as it is: a high shard fills only the first sixteenth of the groups, and keys sorted by hash, like the elements of a Boost map, pile up in the first groups of a new map which grows. `tsl::robin_map`, emhash8 and Abseil take the bucket or the position from the low bits (and Abseil the fingerprint from the 7 high bits), `ska::bytell_hash_map` from the high bits of the product of the hash with 2^64 / φ. `amc::HashMap` takes the home group and the fingerprint of an avalanching hash from its bits 16 to 43, and iterates in allocation order; `amc::FlatHashMap` salts and mixes the hashes. Builds of large maps also depend on the state of `malloc`: in a new process, those of Boost, Abseil, emhash8 and `tsl::robin_map` took up to 1.4 times longer.

**Relocation** matters less than in a vector: the dense storage moves its elements only when its array doubles, never when its index grows. With 48 byte values owning memory (a string and a `std::vector`), declaring them trivially relocatable makes the builds of `amc::HashMap` take 9 to 18 % less time, and changes nothing when it erases and inserts, where it is 1.5 to 1.9 times faster than `ankerl::unordered_dense` and 2.7 to 4.9 times faster than Boost and Abseil. `amc::FlatHashMap`, whose slots hold these 56 byte elements, builds 1.3 to 2.7 times slower than `amc::HashMap`, and erases and inserts 1.4 to 4.1 times slower: it is meant for small elements.

### Intel Xeon

![amc::HashMap and FlatHashMap vs std::unordered_map and absl::flat_hash_map, GCC 15 on Intel Xeon Platinum 8581C](bench_hashmaps_gcc15.svg)

On a Google Cloud `c4-standard-2` virtual machine (Intel Xeon Platinum 8581C, one core of two hardware threads), with GCC 15 and Clang 21 of Ubuntu 26.04 and libstdc++ 15, measured on 12 December 2026 (medians of 5 repetitions). Against `absl::flat_hash_map`, with `uint32_t` keys and values and 100 to a million elements:

- **Lookups**: the hits of `amc::HashMap` take 0.9 to 1.35 times as long with GCC, 1.15 to 1.75 times with Clang, and its misses 0.84 to 1 times with GCC, 1 to 1.16 times with Clang. The hits of `amc::FlatHashMap` take 1 to 1.6 times as long, its misses 0.62 to 1.28 times.
- **Builds and churn**: inserting one by one, `amc::HashMap` goes from 1.55 times faster (100 elements) to 1.15 times slower (a million) with GCC, from 1.2 times faster to 1.35 times slower with Clang. Built from a `std::vector`, it is 1.3 to 2.5 times faster. It erases and inserts at constant size 4.2 times faster with 10 000 elements, 1.35 to 1.75 times faster with 100 or a million.
- **Churned lookups**: after 20 generations, the misses of the amc maps take 1.4 to 2 times as long as in a new map, against 2.2 to 3 times for Abseil, and 0.6 to 0.87 times as long as the ones of Abseil. Their churned hits take 1.6 to 2.1 times as long as the ones of Abseil, which do not slow down.
- **Strings**: building a million is 2.3 to 2.9 times faster than with Abseil, erasing and inserting at constant size (100 000 strings) 1.9 to 2 times faster, but the hits take 1.3 to 1.9 times as long, and the misses 0.9 to 1.7 times.

### aarch64

![amc::HashMap and FlatHashMap vs std::unordered_map and absl::flat_hash_map, GCC 15 on Google Axion](bench_hashmaps_gccarm15.svg)

NEON has no equivalent of the `movemask` of SSE2, so the lookups of the amc maps take a few more instructions than on x86-64. Reading the overflow counters with a scalar load rather than from the vector register, and dropping a bound test which Clang kept in every miss, made the misses of a `HashMap` of 100 to 10 000 `uint32_t` take 14 to 24 % less time on an Apple M5 Pro (Apple Clang 21, libc++) and on Neoverse V2 (Google Axion, Clang 23), and telling Clang that the bit of a NEON lane is a multiple of 4 made the hits 3 to 5 % faster on Neoverse V2. Since 23 December 2026, an insertion writes the header of its group with a single 16-byte store instead of a byte, and the lanes are tested without masking their bits first: on Neoverse V2 (GCC 16 and Clang 23), erasing and inserting at constant size among 100 `uint32_t` takes 24 to 32 % less time, building a map of 100 elements from a vector 46 to 59 % less, and the hits take 5 to 10 % less.

On Neoverse V2 (a Google Cloud `c4a-standard-2` virtual machine, GCC 15 and Clang 21 of Ubuntu 26.04 and libstdc++ 15, 12 December 2026, medians of 5 repetitions), against `absl::flat_hash_map` with `uint32_t` keys and values:

- **Lookups**: the hits of `amc::HashMap` take 1.1 to 1.3 times as long with 100 and 10 000 elements, 1.7 to 1.9 times with a million, and the ones of `amc::FlatHashMap` 1.1 to 1.5 times. Up to 10 000 elements, their misses take 0.67 to 1 times as long. With a million, those of `amc::HashMap` take 2 to 2.3 times as long, those of `amc::FlatHashMap` 1.4 times. Beyond the private caches, these ratios depend on the virtual machine: in another one, on the same day, the hits of `amc::HashMap` with a million elements took 1.9 to 2 times as long as the ones of Abseil, and its misses 2.3 to 2.6 times.
- **Builds and churn**: inserting one by one, `amc::HashMap` builds within 1.2 times of Abseil. It erases and inserts at constant size 3.8 to 4.2 times faster with 10 000 elements, 1.4 to 1.5 times faster with a million. Built from a `std::vector` of 10 000 or a million pairs, it is 1.5 to 3 times faster.
- **Churned lookups**: after 20 generations, the misses of `amc::HashMap` take 0.91 to 0.97 times as long as the ones of Abseil with 36 400 elements, 1.6 times with 1 165 000, and its hits 1.8 to 2.1 times as long.
- **Strings**: building a million is 2.2 times faster than with Abseil and 5 times faster than with `std::unordered_map`, erasing and inserting at constant size (100 000 strings) 3.7 to 3.9 times faster than with Abseil, but the lookups take 1.4 to 1.95 times as long.

The [tables](#numbers) of Apple Clang 21 (libc++) come from an Apple M5 Pro under macOS 26.7, with 5 super cores (16 MiB of L2 cache) and 10 performance cores (8 MiB), measured on 12 December 2026: medians of 3 runs of [benchmark/hashmaps_benchmark.cpp](../benchmark/hashmaps_benchmark.cpp), without pinning. The hash map tables of the other machines come from the same version of amc as the ones of Zen 5, except the ones of the M5 Pro, measured before the increment of the iterators was forced inline. Against the version of 8 December, run on another M5 Pro, the lookups in an `amc::HashMap` of `uint32_t` take 4 to 16 % less time, the ones of `amc::FlatHashMap` 1 to 7 %, the builds and the churn of both 2 to 18 % (35 % for a build of 100 elements in an `amc::FlatHashMap`), and the constructions of an `amc::HashMap` from a `std::vector` 22 to 43 %. Against `absl::flat_hash_map`:

- **Lookups** of `uint32_t`: the hits of `amc::HashMap` and `amc::FlatHashMap` take 1.2 to 1.4 times as long, their misses 0.70 to 1.04 times. With 100 elements, `std::unordered_map`, whose hash of an integer is the identity, hits 1.14 times faster than `amc::HashMap`, and misses 1.08 times slower.
- **Builds and churn** of `uint32_t`: from 10 000 elements, `amc::HashMap` builds 1.3 to 1.6 times faster (1.1 times slower with 100), and erases and inserts at constant size 3.0 to 6.0 times faster (1.07 times faster with 100). Built from a `std::vector` of 100 to a million pairs, it is 1.4 to 2.6 times faster.
- **Churned lookups**: after 20 generations, the misses of `amc::HashMap` take 1.1 times as long as in a new map of 36 400 elements, against 1.4 times for Abseil in this run (up to 1.8 in others), which then misses 1.3 times slower. With 1 165 000 elements, both take 1.85 to 1.95 times as long, and the hits of the amc maps 1.3 to 1.5 times (Abseil 1.1 times).
- **Strings**, with `std::hash` of libc++: building a million is 2.2 times faster than with Abseil and 5.8 times faster than with `std::unordered_map`, erasing and inserting at constant size (100 000 strings) 2.1 times faster than both, but the lookups take 1.3 to 1.6 times as long as the ones of Abseil.

## Re-running the benchmarks

```bash
python3 benchmark/run_benchmarks.py
```

builds the benchmarks with each compiler, runs them as described in [Method](#method), then redraws the charts (`docs/bench_*.svg`) and rewrites the [tables](#numbers) of this page. It requires Python 3, CMake 3.21 or later, the compilers (`g++` and `clang++-23` by default, MSVC on Windows) and `taskset` to pin the benchmarks (Linux; on Windows they are not pinned). It uses Ninja if installed. CMake downloads Google Benchmark unless it is installed, and [Abseil](https://github.com/abseil/abseil-cpp), which it compiles for the hash map benchmarks (option `AMC_BENCHMARK_ABSEIL`). About 1 000 benchmarks run for each compiler, 5 repetitions each: leave the machine idle for tens of minutes per compiler.

1. It builds the benchmarks of every compiler before running any, so that a compilation error or a missing network stops it within minutes. Each build goes to a temporary directory in `$XDG_RUNTIME_DIR` (a RAM disk on most Linux desktops), removed once the executables are copied. The dependencies are downloaded once.
2. It runs each benchmark in its own process, pinned to one of the fastest cores, picked from the frequencies and the L3 caches of the CPUs (on a hybrid CPU, a big core): core 2 on the machine of the stored results.
3. `benchmark/plot_benchmarks.py --import` stores the medians in [docs/benchmarks](benchmarks), one file per benchmark and compiler, and generates the charts and the tables.

A run which stops after the builds (Ctrl-C, a failed benchmark, a killed process...) keeps its outputs and prints the command which continues it, `--resume DIR`: it only runs the missing benchmarks, then imports the results. The default outputs directory is in `$XDG_RUNTIME_DIR`, though, which a reboot wipes.

| Option               | Effect                                                                                                                                       |
| -------------------- | -------------------------------------------------------------------------------------------------------------------------------------------- |
| `--cxx COMPILER`     | Compiler to benchmark, repeatable (default: `g++` and `clang++-23`, MSVC on Windows)                                                         |
| `--kind KIND`        | Only build and run `vectors`, `sets`, `smallsets` or `hashmaps`, repeatable: the import keeps the stored results of the other ones           |
| `--cpu CPUS`         | `auto` (default) picks one of the fastest cores. A list like `2,3` runs a benchmark on each of these cores at the same time                  |
| `--jobs N`           | With `--cpu auto`, run `N` benchmarks at the same time, each on its own fast core (default: 1). See [below](#running-benchmarks-in-parallel) |
| `--repetitions N`    | Repetitions of each benchmark, whose median is kept (default: 5)                                                                             |
| `--min-time SECONDS` | Minimum time of a repetition of the benchmarks without a fixed number of iterations (default: 0.5 s). `0.01` for quick checks                |
| `--out DIR`          | Keep the JSON outputs in `DIR` (default: a temporary directory, removed after the import)                                                    |
| `--resume DIR`       | Continue the stopped run of the outputs directory `DIR`, with its executables and options (no other option)                                  |
| `--no-import`        | Only run the benchmarks and keep their outputs: import them later with `plot_benchmarks.py --import DIR`                                     |
| `--filter REGEX`     | Only run the benchmarks matching `REGEX`, for a quick check. Implies `--no-import`                                                           |
| `--main TAG`         | Compiler of the charts (default: `gcc13`)                                                                                                    |

To try it in a minute, without touching `docs/`: `python3 benchmark/run_benchmarks.py --cxx g++ --filter '^Growing<' --repetitions 1`.

Afterwards:

- Check `git diff docs/`: results vary between runs (see [Method](#method)), so rerun the benchmarks whose unchanged series moved.
- The figures quoted in the prose of this page (like "2.2 times faster") are not generated: update those which changed.
- Results are stored by compiler tag, taken from the version of the compiler (`gcc13`, `clang23`, on Windows `msvc1951`, `clangcl23` or `clangwin23`, and `appleclang21` for Apple Clang): a new major version adds results next to the old ones. Delete the old `docs/benchmarks/*-gcc13.json` files to replace them, and pass `--main` for the charts to use another compiler.
- To redraw without running anything: `python3 benchmark/plot_benchmarks.py`.

### Running benchmarks in parallel

`--jobs 4` runs four benchmarks at once, each pinned to its own fast core (never two threads of a core), in about a quarter of the time: 41 s instead of 155 to 159 s for 58 of the benchmarks. The cores share the L3 cache and the memory bandwidth, though. In that run (GCC 13, 3 repetitions), lookups in sets of up to 10 000 elements and the vector benchmarks did not move beyond the noise (0.4 to 5 % at the median), but lookups in sets of 1 million elements and more were 8 % slower at the median (2.8 % of noise) and up to 28 %, and one lookup in a set of 100 000 elements was 2.1 times slower.

So `--jobs` (and a list of CPUs) does not import its results into `docs/`, it prints the command to do so: use it for quick checks and before / after comparisons with the same number of jobs, and a single job for the numbers of this page. Whatever the number of jobs, leave the machine idle: another benchmark on a core of the same L3 cache disturbs the results too.

## Numbers

The numbers behind the charts and those of the other compilers, generated by [benchmark/plot_benchmarks.py](../benchmark/plot_benchmarks.py): do not edit them by hand, [re-run the benchmarks](#re-running-the-benchmarks) instead.

<!-- BEGIN benchmark tables, generated by benchmark/plot_benchmarks.py -->

<details><summary>Vectors, GCC 13</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     6.87 µs |     6.88 µs |        same |
| Complex trivially relocatable type: Construct and swap                |      293 ns |      283 ns |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |     46.8 µs |     57.9 µs | 1.2× slower |
| Complex trivially relocatable type: Insert N copies                   |     2.17 µs |      173 ns |  13× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     19.8 µs |     13.4 µs | 1.5× faster |
| Complex trivially relocatable type: Insert a std::set range           |     28.2 µs |     18.7 µs | 1.5× faster |
| uint32_t: Assign a count or a range                                   |     11.9 ns |     13.9 ns | 1.2× slower |
| uint32_t: Construct and swap                                          |     9.68 ns |     9.45 ns |        same |
| uint32_t: Insert at end, erase at front                               |      221 ns |      210 ns | 1.1× faster |
| uint32_t: Insert N copies                                             |     27.9 ns |     30.1 ns | 1.1× slower |
| uint32_t: Insert a range of pointers                                  |     85.8 ns |     80.2 ns | 1.1× faster |
| uint32_t: Insert a std::set range                                     |     4.38 µs |     4.35 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     2.25 ms |     1.06 ms | 2.1× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     6.62 µs |     6.78 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |      307 ns |      295 ns |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |     46.2 µs |     61.9 µs | 1.3× slower |
| Complex non trivially relocatable type: Insert N copies               |     2.92 µs |     1.49 µs | 2.0× faster |
| Complex non trivially relocatable type: Insert a range of pointers    |     18.7 µs |     17.1 µs | 1.1× faster |
| Complex non trivially relocatable type: Insert a std::set range       |     28.7 µs |     24.3 µs | 1.2× faster |

</details>

<details><summary>Vectors, Clang 23</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     6.46 µs |     6.48 µs |        same |
| Complex trivially relocatable type: Construct and swap                |      275 ns |      263 ns |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |     48.4 µs |     56.2 µs | 1.2× slower |
| Complex trivially relocatable type: Insert N copies                   |     1.65 µs |      170 ns | 9.7× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     19.3 µs |     14.1 µs | 1.4× faster |
| Complex trivially relocatable type: Insert a std::set range           |     28.9 µs |       19 µs | 1.5× faster |
| uint32_t: Assign a count or a range                                   |     11.8 ns |       10 ns | 1.2× faster |
| uint32_t: Construct and swap                                          |      8.2 ns |     9.18 ns | 1.1× slower |
| uint32_t: Insert at end, erase at front                               |      218 ns |      211 ns |        same |
| uint32_t: Insert N copies                                             |     30.1 ns |     29.4 ns |        same |
| uint32_t: Insert a range of pointers                                  |     80.3 ns |     78.6 ns |        same |
| uint32_t: Insert a std::set range                                     |     4.54 µs |      4.4 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     2.28 ms |     1.02 ms | 2.2× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     6.64 µs |     6.57 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |      293 ns |      277 ns | 1.1× faster |
| Complex non trivially relocatable type: Insert at end, erase at front |     49.1 µs |     65.3 µs | 1.3× slower |
| Complex non trivially relocatable type: Insert N copies               |     1.67 µs |     1.53 µs | 1.1× faster |
| Complex non trivially relocatable type: Insert a range of pointers    |       19 µs |       19 µs |        same |
| Complex non trivially relocatable type: Insert a std::set range       |     29.1 µs |     25.6 µs | 1.1× faster |

</details>

<details><summary>Vectors, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     28.4 µs |     25.6 µs | 1.1× faster |
| Complex trivially relocatable type: Construct and swap                |     2.84 µs |     2.81 µs |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |      207 µs |      209 µs |        same |
| Complex trivially relocatable type: Insert N copies                   |     3.23 µs |      964 ns | 3.4× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     64.7 µs |     44.1 µs | 1.5× faster |
| Complex trivially relocatable type: Insert a std::set range           |      107 µs |     77.2 µs | 1.4× faster |
| uint32_t: Assign a count or a range                                   |     23.8 ns |     20.4 ns | 1.2× faster |
| uint32_t: Construct and swap                                          |       72 ns |     64.8 ns | 1.1× faster |
| uint32_t: Insert at end, erase at front                               |      552 ns |      596 ns | 1.1× slower |
| uint32_t: Insert N copies                                             |      108 ns |     93.2 ns | 1.2× faster |
| uint32_t: Insert a range of pointers                                  |      264 ns |      253 ns |        same |
| uint32_t: Insert a std::set range                                     |     9.22 µs |      9.2 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     5.11 ms |     3.67 ms | 1.4× faster |
| Complex non trivially relocatable type: Assign a count or a range     |       26 µs |     26.8 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |     2.84 µs |     2.71 µs |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |      211 µs |      233 µs | 1.1× slower |
| Complex non trivially relocatable type: Insert N copies               |      3.1 µs |     6.92 µs | 2.2× slower |
| Complex non trivially relocatable type: Insert a range of pointers    |     62.7 µs |     61.9 µs |        same |
| Complex non trivially relocatable type: Insert a std::set range       |     99.8 µs |      101 µs |        same |

</details>

<details><summary>Vectors, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |       27 µs |     26.6 µs |        same |
| Complex trivially relocatable type: Construct and swap                |     2.55 µs |     2.99 µs | 1.2× slower |
| Complex trivially relocatable type: Insert at end, erase at front     |      239 µs |      215 µs | 1.1× faster |
| Complex trivially relocatable type: Insert N copies                   |     9.18 µs |      932 ns | 9.9× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     55.6 µs |     44.5 µs | 1.2× faster |
| Complex trivially relocatable type: Insert a std::set range           |     94.1 µs |     76.8 µs | 1.2× faster |
| uint32_t: Assign a count or a range                                   |       33 ns |     20.4 ns | 1.6× faster |
| uint32_t: Construct and swap                                          |     73.5 ns |       76 ns |        same |
| uint32_t: Insert at end, erase at front                               |      480 ns |     1.03 µs | 2.1× slower |
| uint32_t: Insert N copies                                             |      129 ns |      117 ns | 1.1× faster |
| uint32_t: Insert a range of pointers                                  |      272 ns |      286 ns | 1.1× slower |
| uint32_t: Insert a std::set range                                     |     8.93 µs |     8.99 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     5.34 ms |     4.12 ms | 1.3× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     27.4 µs |       28 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |     2.83 µs |     3.07 µs | 1.1× slower |
| Complex non trivially relocatable type: Insert at end, erase at front |      228 µs |      231 µs |        same |
| Complex non trivially relocatable type: Insert N copies               |     3.19 µs |     9.18 µs | 2.9× slower |
| Complex non trivially relocatable type: Insert a range of pointers    |     54.7 µs |       63 µs | 1.2× slower |
| Complex non trivially relocatable type: Insert a std::set range       |      108 µs |      118 µs | 1.1× slower |

</details>

<details><summary>SmallVector, GCC 13</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |      375 ns |      339 ns |                  317 ns |                1.2× faster |
| Complex trivially relocatable type: 50 % small     |      243 ns |      220 ns |                  194 ns |                1.3× faster |
| Complex trivially relocatable type: 80 % small     |      154 ns |      139 ns |                  122 ns |                1.3× faster |
| Complex trivially relocatable type: 90 % small     |      124 ns |      111 ns |                 91.3 ns |                1.4× faster |
| Complex trivially relocatable type: 95 % small     |      110 ns |     98.8 ns |                 75.6 ns |                1.5× faster |
| Complex trivially relocatable type: 99 % small     |      100 ns |     87.4 ns |                 66.6 ns |                1.5× faster |
| Complex trivially relocatable type: All small      |     95.4 ns |       83 ns |                 60.7 ns |                1.6× faster |
| uint32_t: All large                                |     73.4 ns |     56.4 ns |                   35 ns |                2.1× faster |
| uint32_t: 50 % small                               |     63.8 ns |     49.7 ns |                   27 ns |                2.4× faster |
| uint32_t: 80 % small                               |     50.8 ns |     38.1 ns |                 17.8 ns |                2.9× faster |
| uint32_t: 90 % small                               |     46.7 ns |     34.7 ns |                 14.2 ns |                3.3× faster |
| uint32_t: 95 % small                               |     44.5 ns |       33 ns |                 12.6 ns |                3.5× faster |
| uint32_t: 99 % small                               |     42.5 ns |     31.5 ns |                 11.1 ns |                3.8× faster |
| uint32_t: All small                                |     42.4 ns |     30.9 ns |                 10.9 ns |                3.9× faster |
| Complex non trivially relocatable type: All large  |      374 ns |      345 ns |                  333 ns |                1.1× faster |
| Complex non trivially relocatable type: 50 % small |      242 ns |      224 ns |                  204 ns |                1.2× faster |
| Complex non trivially relocatable type: 80 % small |      157 ns |      142 ns |                  124 ns |                1.3× faster |
| Complex non trivially relocatable type: 90 % small |      126 ns |      113 ns |                 91.8 ns |                1.4× faster |
| Complex non trivially relocatable type: 95 % small |      111 ns |      102 ns |                 83.9 ns |                1.3× faster |
| Complex non trivially relocatable type: 99 % small |     99.2 ns |     88.2 ns |                 67.1 ns |                1.5× faster |
| Complex non trivially relocatable type: All small  |     95.7 ns |       85 ns |                 63.4 ns |                1.5× faster |

</details>

<details><summary>SmallVector, Clang 23</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |      377 ns |      360 ns |                  372 ns |                       same |
| Complex trivially relocatable type: 50 % small     |      245 ns |      237 ns |                  210 ns |                1.2× faster |
| Complex trivially relocatable type: 80 % small     |      157 ns |      146 ns |                  123 ns |                1.3× faster |
| Complex trivially relocatable type: 90 % small     |      127 ns |      112 ns |                 94.5 ns |                1.3× faster |
| Complex trivially relocatable type: 95 % small     |      113 ns |     98.3 ns |                 79.8 ns |                1.4× faster |
| Complex trivially relocatable type: 99 % small     |     99.9 ns |     95.8 ns |                   71 ns |                1.4× faster |
| Complex trivially relocatable type: All small      |     98.3 ns |       88 ns |                 66.4 ns |                1.5× faster |
| uint32_t: All large                                |     69.2 ns |     62.8 ns |                   43 ns |                1.6× faster |
| uint32_t: 50 % small                               |     62.3 ns |     53.1 ns |                 32.7 ns |                1.9× faster |
| uint32_t: 80 % small                               |     49.7 ns |     43.2 ns |                 21.5 ns |                2.3× faster |
| uint32_t: 90 % small                               |     46.9 ns |     37.4 ns |                 16.9 ns |                2.8× faster |
| uint32_t: 95 % small                               |     43.7 ns |     37.1 ns |                 14.5 ns |                3.0× faster |
| uint32_t: 99 % small                               |       41 ns |     36.9 ns |                 12.6 ns |                3.3× faster |
| uint32_t: All small                                |     40.5 ns |     36.4 ns |                 11.7 ns |                3.5× faster |
| Complex non trivially relocatable type: All large  |      385 ns |      396 ns |                  357 ns |                1.1× faster |
| Complex non trivially relocatable type: 50 % small |      238 ns |      256 ns |                  214 ns |                1.1× faster |
| Complex non trivially relocatable type: 80 % small |      155 ns |      158 ns |                  126 ns |                1.2× faster |
| Complex non trivially relocatable type: 90 % small |      126 ns |      125 ns |                 96.8 ns |                1.3× faster |
| Complex non trivially relocatable type: 95 % small |      119 ns |      111 ns |                 81.7 ns |                1.5× faster |
| Complex non trivially relocatable type: 99 % small |      104 ns |     95.2 ns |                 67.1 ns |                1.5× faster |
| Complex non trivially relocatable type: All small  |      102 ns |     92.3 ns |                 63.2 ns |                1.6× faster |

</details>

<details><summary>SmallVector, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |     3.92 µs |     3.09 µs |                 3.01 µs |                1.3× faster |
| Complex trivially relocatable type: 50 % small     |      2.2 µs |     2.02 µs |                  1.8 µs |                1.2× faster |
| Complex trivially relocatable type: 80 % small     |     1.42 µs |     1.35 µs |                    1 µs |                1.4× faster |
| Complex trivially relocatable type: 90 % small     |     1.41 µs |     1.06 µs |                  654 ns |                2.2× faster |
| Complex trivially relocatable type: 95 % small     |     1.15 µs |      875 ns |                  566 ns |                2.0× faster |
| Complex trivially relocatable type: 99 % small     |      993 ns |      726 ns |                  487 ns |                2.0× faster |
| Complex trivially relocatable type: All small      |      898 ns |      786 ns |                  514 ns |                1.7× faster |
| uint32_t: All large                                |      681 ns |      451 ns |                  157 ns |                4.3× faster |
| uint32_t: 50 % small                               |      630 ns |      356 ns |                 90.8 ns |                6.9× faster |
| uint32_t: 80 % small                               |      390 ns |      320 ns |                 52.6 ns |                7.4× faster |
| uint32_t: 90 % small                               |      421 ns |      231 ns |                   42 ns |                 10× faster |
| uint32_t: 95 % small                               |      441 ns |      300 ns |                 33.8 ns |                 13× faster |
| uint32_t: 99 % small                               |      425 ns |      209 ns |                 26.8 ns |                 16× faster |
| uint32_t: All small                                |      419 ns |      235 ns |                 24.2 ns |                 17× faster |
| Complex non trivially relocatable type: All large  |     4.56 µs |     3.58 µs |                 2.87 µs |                1.6× faster |
| Complex non trivially relocatable type: 50 % small |     2.17 µs |     2.33 µs |                 1.44 µs |                1.5× faster |
| Complex non trivially relocatable type: 80 % small |     1.62 µs |     1.41 µs |                  962 ns |                1.7× faster |
| Complex non trivially relocatable type: 90 % small |     1.09 µs |     1.12 µs |                  776 ns |                1.4× faster |
| Complex non trivially relocatable type: 95 % small |     1.14 µs |      886 ns |                  600 ns |                1.9× faster |
| Complex non trivially relocatable type: 99 % small |     1.04 µs |      792 ns |                  496 ns |                2.1× faster |
| Complex non trivially relocatable type: All small  |      986 ns |      828 ns |                  436 ns |                2.3× faster |

</details>

<details><summary>SmallVector, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |      4.5 µs |     4.11 µs |                 2.82 µs |                1.6× faster |
| Complex trivially relocatable type: 50 % small     |      2.3 µs |      2.4 µs |                 1.83 µs |                1.3× faster |
| Complex trivially relocatable type: 80 % small     |      1.8 µs |     1.69 µs |                 1.04 µs |                1.7× faster |
| Complex trivially relocatable type: 90 % small     |      1.2 µs |     1.27 µs |                  684 ns |                1.8× faster |
| Complex trivially relocatable type: 95 % small     |     1.09 µs |     1.21 µs |                  577 ns |                1.9× faster |
| Complex trivially relocatable type: 99 % small     |     1.06 µs |      986 ns |                  483 ns |                2.2× faster |
| Complex trivially relocatable type: All small      |      957 ns |      967 ns |                  540 ns |                1.8× faster |
| uint32_t: All large                                |        1 µs |      725 ns |                  523 ns |                1.9× faster |
| uint32_t: 50 % small                               |      694 ns |      561 ns |                  276 ns |                2.5× faster |
| uint32_t: 80 % small                               |      447 ns |      317 ns |                 59.2 ns |                7.5× faster |
| uint32_t: 90 % small                               |      482 ns |      276 ns |                 77.6 ns |                6.2× faster |
| uint32_t: 95 % small                               |      412 ns |      262 ns |                 51.5 ns |                8.0× faster |
| uint32_t: 99 % small                               |      348 ns |      288 ns |                   28 ns |                 12× faster |
| uint32_t: All small                                |      409 ns |      241 ns |                 25.4 ns |                 16× faster |
| Complex non trivially relocatable type: All large  |     4.66 µs |     4.48 µs |                 2.35 µs |                2.0× faster |
| Complex non trivially relocatable type: 50 % small |     2.33 µs |     2.58 µs |                 1.83 µs |                1.3× faster |
| Complex non trivially relocatable type: 80 % small |     1.53 µs |     1.75 µs |                 1.12 µs |                1.4× faster |
| Complex non trivially relocatable type: 90 % small |     1.14 µs |     1.39 µs |                  839 ns |                1.4× faster |
| Complex non trivially relocatable type: 95 % small |     1.07 µs |     1.24 µs |                  651 ns |                1.6× faster |
| Complex non trivially relocatable type: 99 % small |      933 ns |     1.16 µs |                  515 ns |                1.8× faster |
| Complex non trivially relocatable type: All small  |      882 ns |      998 ns |                  490 ns |                1.8× faster |

</details>

<details><summary>Sets, GCC 13</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |  4.61 µs |                    |              |                  |      3.11 µs |         1.5× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   109 µs |                    |              |                  |      64.8 µs |         1.7× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |  1.02 µs |                    |              |                  |       180 ns |         5.7× faster |                               |
| uint32_t: Insert 200 random values                               |  2.87 µs |             3.5 µs |      1.54 µs |          1.48 µs |      3.14 µs |         1.1× slower |                   2.3× faster |
| uint32_t: Copy, erase all of 100                                 |  1.33 µs |            1.24 µs |       556 ns |           409 ns |      1.27 µs |         1.1× faster |                   2.2× faster |
| uint32_t: Copy, erase all of 1 000                               |  16.7 µs |            24.2 µs |      3.08 µs |          2.32 µs |      21.3 µs |         1.3× slower |                   7.9× faster |
| uint32_t: Copy, erase all of 10 000                              |   784 µs |             284 µs |        31 µs |          21.3 µs |       708 µs |         1.1× faster |                   9.2× faster |
| uint32_t: Copy, erase all of 100 000                             |  14.6 ms |             4.6 ms |       508 µs |           284 µs |        66 ms |         4.5× slower |                   9.0× faster |
| Complex non trivially relocatable type: Insert 200 random values |  4.46 µs |                    |              |                  |      18.9 µs |         4.3× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   108 µs |                    |              |                  |       378 µs |         3.5× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |   228 ns |                    |              |                  |      94.8 ns |         2.4× faster |                               |

</details>

<details><summary>Sets, Clang 23</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |  4.74 µs |                    |              |                  |      3.03 µs |         1.6× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   111 µs |                    |              |                  |        64 µs |         1.7× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |   444 ns |                    |              |                  |       125 ns |         3.6× faster |                               |
| uint32_t: Insert 200 random values                               |  3.39 µs |            3.14 µs |      1.25 µs |           1.5 µs |      3.11 µs |         1.1× faster |                   2.5× faster |
| uint32_t: Copy, erase all of 100                                 |  1.39 µs |            1.16 µs |       489 ns |           443 ns |      1.29 µs |         1.1× faster |                   2.4× faster |
| uint32_t: Copy, erase all of 1 000                               |  17.7 µs |            22.9 µs |      3.05 µs |          2.55 µs |      21.5 µs |         1.2× slower |                   7.5× faster |
| uint32_t: Copy, erase all of 10 000                              |   821 µs |             271 µs |      31.1 µs |          21.2 µs |       709 µs |         1.2× faster |                   8.7× faster |
| uint32_t: Copy, erase all of 100 000                             |    15 ms |            4.47 ms |       516 µs |           281 µs |      66.1 ms |         4.4× slower |                   8.7× faster |
| Complex non trivially relocatable type: Insert 200 random values |  4.93 µs |                    |              |                  |      22.2 µs |         4.5× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   109 µs |                    |              |                  |       194 µs |         1.8× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |  92.7 ns |                    |              |                  |      76.3 ns |         1.2× faster |                               |

</details>

<details><summary>Sets, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |    64 µs |                    |              |                  |        44 µs |         1.5× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   337 µs |                    |              |                  |       261 µs |         1.3× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |   502 ns |                    |              |                  |       208 ns |         2.4× faster |                               |
| uint32_t: Insert 200 random values                               |    20 µs |            16.1 µs |      4.32 µs |          4.23 µs |      5.19 µs |         3.9× faster |                   3.7× faster |
| uint32_t: Copy, erase all of 100                                 |  9.26 µs |            7.92 µs |       960 ns |           668 ns |      2.33 µs |         4.0× faster |                   8.3× faster |
| uint32_t: Copy, erase all of 1 000                               |   163 µs |              74 µs |      7.86 µs |          6.12 µs |      36.9 µs |         4.4× faster |                   9.4× faster |
| uint32_t: Copy, erase all of 10 000                              |  2.45 ms |            1.02 ms |      84.5 µs |          63.4 µs |      1.19 ms |         2.1× faster |                    12× faster |
| uint32_t: Copy, erase all of 100 000                             |    37 ms |            14.3 ms |       1.6 ms |          1.15 ms |       145 ms |         3.9× slower |                   8.9× faster |
| Complex non trivially relocatable type: Insert 200 random values |  60.5 µs |                    |              |                  |       105 µs |         1.7× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   395 µs |                    |              |                  |      1.93 ms |         4.9× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |   144 ns |                    |              |                  |       105 ns |         1.4× faster |                               |

</details>

<details><summary>Sets, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |    64 µs |                    |              |                  |      51.2 µs |         1.2× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   331 µs |                    |              |                  |       251 µs |         1.3× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |   794 ns |                    |              |                  |       303 ns |         2.6× faster |                               |
| uint32_t: Insert 200 random values                               |  20.8 µs |            16.9 µs |      5.11 µs |          5.08 µs |      5.93 µs |         3.5× faster |                   3.3× faster |
| uint32_t: Copy, erase all of 100                                 |  10.7 µs |            8.79 µs |      1.14 µs |           714 ns |      2.81 µs |         3.8× faster |                   7.7× faster |
| uint32_t: Copy, erase all of 1 000                               |   177 µs |            83.9 µs |      9.13 µs |          6.29 µs |      40.1 µs |         4.4× faster |                   9.2× faster |
| uint32_t: Copy, erase all of 10 000                              |  2.59 ms |            1.06 ms |       103 µs |            63 µs |      1.23 ms |         2.1× faster |                    10× faster |
| uint32_t: Copy, erase all of 100 000                             |  37.2 ms |            14.6 ms |      1.71 ms |          1.17 ms |       146 ms |         3.9× slower |                   8.6× faster |
| Complex non trivially relocatable type: Insert 200 random values |    60 µs |                    |              |                  |      92.6 µs |         1.5× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   342 µs |                    |              |                  |      2.81 ms |         8.2× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |   291 ns |                    |              |                  |       198 ns |         1.5× faster |                               |

</details>

<details><summary>uint32_t lookups (independent / chained), GCC 13</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 22.9 ns / 23.8 ns |  7.04 ns / 13.9 ns |  2.8 ns / 13.2 ns | 2.88 ns / 17.7 ns | 5.05 ns / 17.2 ns |
| 1 000      | 34.3 ns / 33.9 ns |  7.73 ns / 14.3 ns |  2.9 ns / 13.3 ns | 3.15 ns / 17.8 ns |    7 ns / 21.9 ns |
| 10 000     | 58.2 ns / 57.5 ns |  9.39 ns / 20.3 ns | 2.97 ns / 15.1 ns | 3.21 ns / 19.5 ns | 10.2 ns / 28.2 ns |
| 100 000    |   110 ns / 110 ns |   9.4 ns / 39.1 ns | 4.32 ns / 21.2 ns | 3.95 ns / 20.4 ns | 18.2 ns / 33.1 ns |
| 1 000 000  |   494 ns / 514 ns |   55.2 ns / 295 ns |  8.7 ns / 34.6 ns | 5.34 ns / 26.8 ns | 27.7 ns / 48.6 ns |
| 10 000 000 | 1.15 µs / 1.17 µs |   74.9 ns / 460 ns |  50.9 ns / 259 ns |  34.7 ns / 154 ns |   160 ns / 192 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), Clang 23</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 13.8 ns / 22.5 ns |  7.52 ns / 14.2 ns | 3.09 ns / 13.5 ns | 3.05 ns / 12.7 ns | 5.01 ns / 17.2 ns |
| 1 000      | 21.8 ns / 30.8 ns |  8.54 ns / 14.5 ns |  3.3 ns / 13.7 ns | 3.33 ns / 12.7 ns | 6.85 ns / 21.9 ns |
| 10 000     | 32.6 ns / 51.6 ns |    10 ns / 20.6 ns | 3.41 ns / 15.4 ns | 3.36 ns / 14.3 ns | 9.82 ns / 28.2 ns |
| 100 000    |  57.5 ns / 103 ns |  9.62 ns / 39.2 ns | 4.78 ns / 21.6 ns |    4.3 ns / 15 ns | 16.5 ns / 32.9 ns |
| 1 000 000  |   236 ns / 513 ns |   55.2 ns / 292 ns | 8.61 ns / 34.9 ns | 5.64 ns / 21.4 ns |   26.6 ns / 48 ns |
| 10 000 000 |  565 ns / 1.17 µs |   75.8 ns / 459 ns |  58.6 ns / 257 ns |  40.6 ns / 148 ns |   148 ns / 189 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 23.4 ns / 34.3 ns |  5.39 ns / 16.7 ns | 8.08 ns / 22.8 ns | 8.77 ns / 21.2 ns |  9.3 ns / 23.3 ns |
| 1 000      | 38.2 ns / 49.8 ns |  12.2 ns / 21.4 ns |  8.4 ns / 22.9 ns | 9.07 ns / 21.4 ns | 12.5 ns / 29.5 ns |
| 10 000     |   72 ns / 95.4 ns |    13 ns / 32.8 ns | 8.43 ns / 24.6 ns | 8.95 ns / 23.3 ns | 17.9 ns / 38.3 ns |
| 100 000    |   115 ns / 164 ns |    16.8 ns / 43 ns | 12.4 ns / 38.4 ns | 11.5 ns / 28.9 ns | 32.2 ns / 52.5 ns |
| 1 000 000  |   344 ns / 547 ns |   58.1 ns / 183 ns | 33.6 ns / 83.7 ns | 17.5 ns / 41.9 ns | 50.6 ns / 79.6 ns |
| 10 000 000 |   562 ns / 957 ns |   64.5 ns / 223 ns |  58.9 ns / 176 ns |  38.1 ns / 103 ns |   197 ns / 236 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 38.9 ns / 40.9 ns |  6.52 ns / 18.7 ns | 9.58 ns / 22.9 ns | 10.7 ns / 22.2 ns | 10.8 ns / 27.3 ns |
| 1 000      | 58.9 ns / 61.6 ns |  12.8 ns / 23.9 ns | 9.94 ns / 23.3 ns | 11.1 ns / 22.8 ns |   14.7 ns / 33 ns |
| 10 000     |   104 ns / 107 ns |  14.2 ns / 36.8 ns | 10.3 ns / 25.7 ns |   11.3 ns / 25 ns |   23 ns / 43.4 ns |
| 100 000    |   173 ns / 175 ns |  18.5 ns / 51.5 ns | 15.2 ns / 39.5 ns | 13.3 ns / 31.6 ns | 35.4 ns / 58.9 ns |
| 1 000 000  |   547 ns / 559 ns |   62.2 ns / 195 ns |  41.7 ns / 103 ns | 24.6 ns / 71.2 ns | 58.4 ns / 90.9 ns |
| 10 000 000 |  937 ns / 1.21 µs |   68.1 ns / 272 ns |  63.8 ns / 182 ns |  39.9 ns / 107 ns |   205 ns / 250 ns |

</details>

<details><summary>SmallSet, GCC 13</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  3.08 µs |            1.51 µs |       418 ns |           498 ns |       914 ns |                      868 ns |         2.94 µs |                   911 ns |              367 ns |                       3.4× faster |
| uint32_t: 50 % small                     |  1.81 µs |             904 ns |       271 ns |           315 ns |       549 ns |                      510 ns |         1.51 µs |                   489 ns |              221 ns |                       3.7× faster |
| uint32_t: 80 % small                     |  1.01 µs |             531 ns |       177 ns |           199 ns |       328 ns |                      292 ns |          633 ns |                   231 ns |              134 ns |                       4.4× faster |
| uint32_t: 90 % small                     |   744 ns |             409 ns |       145 ns |           159 ns |       254 ns |                      219 ns |          350 ns |                   141 ns |              109 ns |                       5.3× faster |
| uint32_t: 95 % small                     |   602 ns |             349 ns |       129 ns |           138 ns |       219 ns |                      182 ns |          200 ns |                   101 ns |               88 ns |                       6.0× faster |
| uint32_t: 99 % small                     |   478 ns |             292 ns |       116 ns |           121 ns |       186 ns |                      152 ns |         83.1 ns |                  63.8 ns |             75.9 ns |                       7.5× faster |
| uint32_t: All small                      |   442 ns |             283 ns |       112 ns |           116 ns |       181 ns |                      145 ns |         52.6 ns |                  56.1 ns |             71.8 ns |                       7.9× faster |
| std::string of 12 characters: All large  |  5.68 µs |            2.41 µs |      1.02 µs |                  |      5.02 µs |                     4.99 µs |         5.49 µs |                   5.2 µs |             1.15 µs |                       1.1× faster |
| std::string of 12 characters: 50 % small |  3.28 µs |            1.47 µs |       632 ns |                  |      2.89 µs |                     2.87 µs |         2.91 µs |                  2.78 µs |              731 ns |                       1.2× faster |
| std::string of 12 characters: 80 % small |  1.82 µs |             894 ns |       393 ns |                  |      1.57 µs |                     1.56 µs |         1.36 µs |                   1.3 µs |              482 ns |                       1.4× faster |
| std::string of 12 characters: 90 % small |  1.31 µs |             688 ns |       315 ns |                  |      1.11 µs |                      1.1 µs |          818 ns |                   800 ns |              394 ns |                       1.6× faster |
| std::string of 12 characters: 95 % small |  1.05 µs |             587 ns |       274 ns |                  |       874 ns |                      859 ns |          565 ns |                   563 ns |              353 ns |                       1.9× faster |
| std::string of 12 characters: 99 % small |   835 ns |             506 ns |       242 ns |                  |       681 ns |                      663 ns |          360 ns |                   365 ns |              313 ns |                       2.3× faster |
| std::string of 12 characters: All small  |   775 ns |             478 ns |       234 ns |                  |       626 ns |                      606 ns |          296 ns |                   313 ns |              308 ns |                       2.5× faster |

</details>

<details><summary>SmallSet, Clang 23</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  2.46 µs |            1.55 µs |       433 ns |           506 ns |       868 ns |                      871 ns |         2.34 µs |                   855 ns |              359 ns |                       2.9× faster |
| uint32_t: 50 % small                     |  1.42 µs |             917 ns |       283 ns |           320 ns |       518 ns |                      513 ns |          1.2 µs |                   460 ns |              214 ns |                       3.1× faster |
| uint32_t: 80 % small                     |   782 ns |             549 ns |       188 ns |           203 ns |       301 ns |                      294 ns |          518 ns |                   217 ns |              119 ns |                       3.6× faster |
| uint32_t: 90 % small                     |   578 ns |             415 ns |       150 ns |           162 ns |       229 ns |                      220 ns |          287 ns |                   134 ns |             87.6 ns |                       4.3× faster |
| uint32_t: 95 % small                     |   473 ns |             352 ns |       133 ns |           141 ns |       192 ns |                      184 ns |          171 ns |                  94.4 ns |             71.6 ns |                       5.0× faster |
| uint32_t: 99 % small                     |   381 ns |             296 ns |       119 ns |           124 ns |       164 ns |                      154 ns |         78.8 ns |                  60.2 ns |             58.4 ns |                       6.3× faster |
| uint32_t: All small                      |   347 ns |             290 ns |       116 ns |           119 ns |       161 ns |                      146 ns |         54.3 ns |                  53.6 ns |               55 ns |                       6.5× faster |
| std::string of 12 characters: All large  |   5.3 µs |            2.47 µs |      1.08 µs |                  |      5.25 µs |                     5.24 µs |         5.34 µs |                  5.38 µs |             1.18 µs |                              same |
| std::string of 12 characters: 50 % small |  3.05 µs |             1.5 µs |       674 ns |                  |      3.09 µs |                     2.99 µs |         2.83 µs |                  2.97 µs |              747 ns |                              same |
| std::string of 12 characters: 80 % small |  1.66 µs |             911 ns |       421 ns |                  |      1.64 µs |                     1.64 µs |         1.32 µs |                  1.39 µs |              479 ns |                       1.2× faster |
| std::string of 12 characters: 90 % small |   1.2 µs |             721 ns |       332 ns |                  |      1.19 µs |                     1.15 µs |          818 ns |                   862 ns |              392 ns |                       1.4× faster |
| std::string of 12 characters: 95 % small |   958 ns |             593 ns |       290 ns |                  |       907 ns |                      899 ns |          574 ns |                   625 ns |              347 ns |                       1.5× faster |
| std::string of 12 characters: 99 % small |   760 ns |             516 ns |       257 ns |                  |       713 ns |                      689 ns |          372 ns |                   426 ns |              307 ns |                       1.8× faster |
| std::string of 12 characters: All small  |   716 ns |             512 ns |       244 ns |                  |       653 ns |                      619 ns |          319 ns |                   360 ns |              299 ns |                       2.0× faster |

</details>

<details><summary>SmallSet, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  6.41 µs |            4.19 µs |      1.62 µs |           1.3 µs |      1.86 µs |                     1.54 µs |         6.64 µs |                  1.62 µs |             1.19 µs |                       4.0× faster |
| uint32_t: 50 % small                     |  4.19 µs |            2.44 µs |       907 ns |           826 ns |       1.2 µs |                      902 ns |         3.13 µs |                   871 ns |              677 ns |                       4.8× faster |
| uint32_t: 80 % small                     |  2.15 µs |            1.52 µs |       681 ns |           495 ns |       784 ns |                      479 ns |         1.37 µs |                   425 ns |              331 ns |                       5.1× faster |
| uint32_t: 90 % small                     |  2.17 µs |            1.21 µs |       646 ns |           398 ns |       595 ns |                      371 ns |          807 ns |                   267 ns |              232 ns |                       8.1× faster |
| uint32_t: 95 % small                     |  1.75 µs |             975 ns |       466 ns |           350 ns |       479 ns |                      301 ns |          458 ns |                   187 ns |              181 ns |                       9.4× faster |
| uint32_t: 99 % small                     |  1.35 µs |             945 ns |       426 ns |           343 ns |       507 ns |                      237 ns |          212 ns |                   122 ns |              140 ns |                        11× faster |
| uint32_t: All small                      |  1.55 µs |             894 ns |       418 ns |           331 ns |       497 ns |                      220 ns |          150 ns |                   105 ns |              129 ns |                        15× faster |
| std::string of 12 characters: All large  |  9.33 µs |            5.66 µs |      3.07 µs |                  |      7.81 µs |                     11.7 µs |         9.98 µs |                    13 µs |             3.87 µs |                       1.4× slower |
| std::string of 12 characters: 50 % small |  7.38 µs |            3.88 µs |      1.73 µs |                  |      4.59 µs |                     4.62 µs |         5.46 µs |                  4.56 µs |              1.9 µs |                       1.6× faster |
| std::string of 12 characters: 80 % small |  3.09 µs |            2.49 µs |      1.12 µs |                  |      3.89 µs |                     3.64 µs |         4.44 µs |                  2.41 µs |             2.31 µs |                       1.3× faster |
| std::string of 12 characters: 90 % small |  2.29 µs |            1.94 µs |       911 ns |                  |      2.09 µs |                     2.61 µs |         3.17 µs |                  3.19 µs |             1.31 µs |                       1.4× slower |
| std::string of 12 characters: 95 % small |   2.6 µs |            1.48 µs |       816 ns |                  |      2.17 µs |                     1.37 µs |         1.68 µs |                  2.65 µs |              964 ns |                              same |
| std::string of 12 characters: 99 % small |  2.03 µs |            1.32 µs |       727 ns |                  |      1.28 µs |                     1.06 µs |         2.06 µs |                   996 ns |              897 ns |                       2.0× faster |
| std::string of 12 characters: All small  |  1.48 µs |            1.45 µs |       741 ns |                  |      1.21 µs |                     1.55 µs |          924 ns |                     2 µs |              876 ns |                       1.3× slower |

</details>

<details><summary>SmallSet, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  8.15 µs |            4.23 µs |      1.79 µs |          1.53 µs |      1.98 µs |                     1.94 µs |          8.2 µs |                  1.95 µs |             1.43 µs |                       4.2× faster |
| uint32_t: 50 % small                     |  5.05 µs |            2.75 µs |       1.2 µs |           964 ns |       1.3 µs |                     1.14 µs |         4.22 µs |                  1.05 µs |              747 ns |                       4.8× faster |
| uint32_t: 80 % small                     |   2.8 µs |            1.56 µs |       679 ns |           616 ns |       853 ns |                      599 ns |         1.72 µs |                   481 ns |              426 ns |                       5.8× faster |
| uint32_t: 90 % small                     |  2.49 µs |            1.11 µs |       698 ns |           489 ns |       591 ns |                      471 ns |          999 ns |                   304 ns |              291 ns |                       8.2× faster |
| uint32_t: 95 % small                     |  2.16 µs |            1.07 µs |       634 ns |           447 ns |       613 ns |                      387 ns |          598 ns |                   218 ns |              224 ns |                       9.9× faster |
| uint32_t: 99 % small                     |  1.54 µs |             967 ns |       589 ns |           393 ns |       553 ns |                      317 ns |          269 ns |                   141 ns |              172 ns |                        11× faster |
| uint32_t: All small                      |   1.4 µs |             870 ns |       552 ns |           380 ns |       542 ns |                      298 ns |          184 ns |                   121 ns |              158 ns |                        12× faster |
| std::string of 12 characters: All large  |  15.9 µs |               7 µs |      3.17 µs |                  |      12.3 µs |                     13.7 µs |         18.8 µs |                  14.6 µs |             4.41 µs |                       1.1× faster |
| std::string of 12 characters: 50 % small |   8.8 µs |            4.23 µs |      2.25 µs |                  |      8.07 µs |                     6.87 µs |         9.81 µs |                   7.6 µs |             3.24 µs |                       1.2× faster |
| std::string of 12 characters: 80 % small |  4.94 µs |             2.7 µs |      1.48 µs |                  |      4.11 µs |                     3.54 µs |         5.09 µs |                  4.07 µs |             2.07 µs |                       1.2× faster |
| std::string of 12 characters: 90 % small |  3.16 µs |            2.09 µs |      1.13 µs |                  |       3.2 µs |                     3.04 µs |          3.3 µs |                   3.6 µs |             2.29 µs |                       1.1× slower |
| std::string of 12 characters: 95 % small |  3.02 µs |            1.87 µs |      1.08 µs |                  |      2.91 µs |                     2.17 µs |         3.19 µs |                  2.61 µs |             2.14 µs |                       1.2× faster |
| std::string of 12 characters: 99 % small |  2.58 µs |            1.57 µs |       993 ns |                  |      2.31 µs |                     1.82 µs |         2.48 µs |                  2.09 µs |             2.07 µs |                       1.2× faster |
| std::string of 12 characters: All small  |  2.46 µs |            1.53 µs |       952 ns |                  |      2.11 µs |                     1.67 µs |         2.02 µs |                  2.17 µs |             2.07 µs |                       1.1× faster |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), GCC 13</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         | 10.4 ns / 5.24 ns |  19.1 ns / 6.91 ns | 12.8 ns / 7.28 ns | 12.3 ns / 7.42 ns | 9.99 ns / 6.47 ns |           4.26 ns / 6.49 ns | 1.51 ns / 5.19 ns |        1.56 ns / 5.31 ns |   1.27 ns / 1.34 ns |
| uint32_t: 4                         | 13.7 ns / 8.21 ns |  14.9 ns / 6.92 ns | 8.97 ns / 7.31 ns | 8.48 ns / 7.43 ns |  12.9 ns / 3.5 ns |           7.01 ns / 8.17 ns | 1.43 ns / 5.43 ns |        1.45 ns / 5.29 ns |   1.28 ns / 1.75 ns |
| uint32_t: 8                         | 17.4 ns / 8.97 ns |  14.7 ns / 9.23 ns | 8.59 ns / 7.31 ns | 7.17 ns / 7.43 ns | 13.2 ns / 2.71 ns |           9.17 ns / 8.71 ns | 1.73 ns / 5.94 ns |        1.77 ns / 5.58 ns |   1.54 ns / 2.54 ns |
| uint32_t: 16                        | 25.7 ns / 12.1 ns |  20.2 ns / 12.7 ns | 9.06 ns / 7.31 ns | 7.73 ns / 7.44 ns |    14.3 ns / 4 ns |           11.7 ns / 10.1 ns | 2.65 ns / 6.34 ns |        2.72 ns / 6.19 ns |   2.29 ns / 4.23 ns |
| uint32_t: 32                        |   31 ns / 14.6 ns |  24.3 ns / 11.7 ns | 6.64 ns / 7.48 ns | 5.44 ns / 7.58 ns | 15.2 ns / 3.94 ns |           14.1 ns / 10.9 ns |   28 ns / 14.3 ns |          14 ns / 3.93 ns |   4.77 ns / 7.66 ns |
| uint32_t: 64                        |   35 ns / 17.7 ns |  25.1 ns / 12.2 ns | 6.19 ns / 7.64 ns |  6.1 ns / 7.77 ns | 16.6 ns / 4.41 ns |           16.1 ns / 11.8 ns | 33.1 ns / 17.9 ns |        16.1 ns / 4.39 ns |   5.22 ns / 7.81 ns |
| uint32_t: 128                       | 37.7 ns / 20.9 ns |    25.8 ns / 12 ns | 4.89 ns / 7.81 ns | 4.56 ns / 7.92 ns | 18.4 ns / 5.25 ns |           18.4 ns / 12.8 ns | 37.2 ns / 20.4 ns |        18.5 ns / 5.03 ns |   4.39 ns / 8.05 ns |
| uint32_t: 256                       | 39.5 ns / 23.9 ns |  27.6 ns / 14.1 ns |  5.19 ns / 7.8 ns | 5.63 ns / 7.92 ns | 20.8 ns / 5.52 ns |           20.9 ns / 13.6 ns | 40.2 ns / 23.5 ns |        20.1 ns / 5.53 ns |    4.9 ns / 7.99 ns |
| uint32_t: 512                       | 41.4 ns / 27.6 ns |  30.7 ns / 14.1 ns | 5.17 ns / 7.74 ns | 6.08 ns / 7.87 ns | 22.8 ns / 6.38 ns |             22.9 ns / 15 ns | 42.1 ns / 26.8 ns |        22.7 ns / 6.34 ns |   4.93 ns / 7.94 ns |
| uint32_t: 1 024                     | 43.3 ns / 32.8 ns |  31.7 ns / 14.4 ns |    5 ns / 7.76 ns | 6.31 ns / 7.88 ns | 26.2 ns / 6.97 ns |             26.4 ns / 16 ns | 44.5 ns / 31.8 ns |        26.2 ns / 6.91 ns |   4.83 ns / 7.97 ns |
| uint32_t: 2 048                     | 47.4 ns / 40.5 ns |    32.5 ns / 15 ns | 4.93 ns / 7.79 ns | 6.37 ns / 7.91 ns | 31.8 ns / 7.69 ns |             32 ns / 16.9 ns | 48.5 ns / 38.7 ns |        31.8 ns / 7.87 ns |   4.71 ns / 7.98 ns |
| uint32_t: 4 096                     | 51.3 ns / 48.3 ns |    33.2 ns / 15 ns | 4.79 ns / 7.96 ns | 6.38 ns / 7.98 ns | 41.6 ns / 8.45 ns |           41.9 ns / 18.2 ns | 52.3 ns / 46.3 ns |        41.6 ns / 8.63 ns |   4.67 ns / 8.18 ns |
| std::string of 12 characters: 2     | 16.5 ns / 10.1 ns |  24.2 ns / 8.42 ns | 20.2 ns / 12.5 ns |                   | 14.2 ns / 10.6 ns |           9.35 ns / 10.8 ns | 5.56 ns / 11.1 ns |        5.47 ns / 11.1 ns |   5.95 ns / 8.75 ns |
| std::string of 12 characters: 4     | 20.8 ns / 17.5 ns |  21.1 ns / 9.85 ns | 14.2 ns / 12.5 ns |                   | 17.7 ns / 16.3 ns |           14.5 ns / 16.5 ns |  7.1 ns / 10.7 ns |        7.29 ns / 10.9 ns |   6.83 ns / 10.2 ns |
| std::string of 12 characters: 8     |   27.1 ns / 20 ns |    22 ns / 13.8 ns | 13.2 ns / 13.3 ns |                   |   22.1 ns / 19 ns |             20 ns / 19.2 ns | 8.81 ns / 13.3 ns |        8.75 ns / 13.5 ns |    8.3 ns / 13.5 ns |
| std::string of 12 characters: 16    |   39.3 ns / 26 ns |  34.4 ns / 20.7 ns |   14 ns / 12.9 ns |                   | 29.7 ns / 26.5 ns |           28.3 ns / 26.6 ns | 13.3 ns / 19.6 ns |        12.8 ns / 19.6 ns |   13.4 ns / 20.5 ns |
| std::string of 12 characters: 32    | 49.7 ns / 30.2 ns |    37.1 ns / 17 ns | 12.9 ns / 12.9 ns |                   | 41.6 ns / 30.8 ns |           40.6 ns / 30.9 ns | 51.1 ns / 29.1 ns |        43.5 ns / 31.9 ns |   15.9 ns / 13.1 ns |
| std::string of 12 characters: 64    |   58.7 ns / 39 ns |  35.9 ns / 16.2 ns | 12.8 ns / 12.8 ns |                   |   58.9 ns / 38 ns |           58.4 ns / 38.2 ns | 59.1 ns / 36.2 ns |        59.1 ns / 39.1 ns |   14.5 ns / 13.1 ns |
| std::string of 12 characters: 128   | 66.4 ns / 47.5 ns |  35.6 ns / 16.6 ns |   11.5 ns / 13 ns |                   | 83.2 ns / 45.3 ns |           81.8 ns / 45.3 ns | 66.2 ns / 42.1 ns |          83.7 ns / 46 ns |   12.6 ns / 13.2 ns |
| std::string of 12 characters: 256   |   73 ns / 54.2 ns |  35.9 ns / 20.8 ns | 11.8 ns / 13.1 ns |                   |    122 ns / 52 ns |            123 ns / 51.6 ns | 73.5 ns / 48.6 ns |         123 ns / 52.9 ns |   12.2 ns / 13.2 ns |
| std::string of 12 characters: 512   |   79.4 ns / 63 ns |  38.8 ns / 21.1 ns | 11.6 ns / 13.3 ns |                   |  195 ns / 58.3 ns |            193 ns / 57.9 ns | 80.6 ns / 57.4 ns |         196 ns / 59.5 ns |   11.8 ns / 13.4 ns |
| std::string of 12 characters: 1 024 | 89.2 ns / 72.2 ns |  40.8 ns / 22.2 ns | 11.5 ns / 13.6 ns |                   |  372 ns / 69.1 ns |            374 ns / 69.8 ns | 89.4 ns / 67.9 ns |         333 ns / 70.3 ns |   11.6 ns / 13.7 ns |
| std::string of 12 characters: 2 048 |     98 ns / 82 ns |  40.8 ns / 22.6 ns |   11.4 ns / 14 ns |                   |  600 ns / 79.2 ns |            684 ns / 81.5 ns | 99.3 ns / 78.4 ns |         600 ns / 81.2 ns |   11.5 ns / 14.2 ns |
| std::string of 12 characters: 4 096 |  108 ns / 92.7 ns |  41.2 ns / 23.2 ns | 11.5 ns / 14.4 ns |                   | 1.13 µs / 95.2 ns |           1.14 µs / 95.6 ns |  109 ns / 90.2 ns |          1.13 µs / 94 ns |   11.5 ns / 14.6 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), Clang 23</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         |    11 ns / 6.7 ns |  17.6 ns / 6.45 ns | 12.9 ns / 7.84 ns |    10.8 ns / 8 ns | 9.31 ns / 6.52 ns |           6.75 ns / 6.68 ns | 1.68 ns / 6.42 ns |        1.71 ns / 6.54 ns |   1.18 ns / 1.43 ns |
| uint32_t: 4                         | 14.1 ns / 5.44 ns |     14.1 ns / 7 ns | 9.07 ns / 7.83 ns |    8.18 ns / 8 ns | 10.4 ns / 8.06 ns |           8.99 ns / 8.18 ns | 1.56 ns / 6.48 ns |        1.63 ns / 6.76 ns |   1.17 ns / 1.77 ns |
| uint32_t: 8                         | 18.6 ns / 6.84 ns |    14 ns / 10.1 ns | 9.15 ns / 8.33 ns |    7.14 ns / 8 ns | 11.3 ns / 8.87 ns |           10.5 ns / 8.94 ns | 1.91 ns / 6.76 ns |        1.98 ns / 6.91 ns |   1.41 ns / 2.55 ns |
| uint32_t: 16                        | 26.9 ns / 11.1 ns |    20.2 ns / 13 ns | 9.05 ns / 7.72 ns | 7.42 ns / 8.03 ns |   13 ns / 9.99 ns |           12.4 ns / 10.1 ns | 2.66 ns / 7.32 ns |        2.77 ns / 7.68 ns |   1.88 ns / 4.01 ns |
| uint32_t: 32                        | 33.4 ns / 12.6 ns |  24.5 ns / 11.7 ns | 6.81 ns / 7.87 ns | 5.35 ns / 8.15 ns | 14.6 ns / 10.8 ns |           14.8 ns / 10.9 ns | 29.8 ns / 10.5 ns |        13.9 ns / 11.8 ns |   4.45 ns / 7.93 ns |
| uint32_t: 64                        | 38.5 ns / 12.4 ns |  25.7 ns / 12.5 ns | 6.26 ns / 8.06 ns | 6.21 ns / 8.34 ns | 16.1 ns / 11.7 ns |           16.4 ns / 11.8 ns | 35.3 ns / 14.2 ns |        15.8 ns / 12.7 ns |   5.09 ns / 8.07 ns |
| uint32_t: 128                       |   42 ns / 13.4 ns |  25.5 ns / 12.3 ns | 4.77 ns / 8.25 ns | 4.64 ns / 8.55 ns | 17.8 ns / 12.8 ns |           18.6 ns / 12.9 ns | 39.9 ns / 14.9 ns |        17.6 ns / 13.8 ns |   4.15 ns / 8.28 ns |
| uint32_t: 256                       | 45.5 ns / 16.5 ns |  26.9 ns / 14.4 ns |    5 ns / 8.23 ns |   5.7 ns / 8.5 ns | 20.6 ns / 13.8 ns |           20.9 ns / 13.9 ns |   43.8 ns / 18 ns |        19.8 ns / 14.7 ns |    4.7 ns / 8.23 ns |
| uint32_t: 512                       | 48.5 ns / 20.3 ns |  30.5 ns / 14.4 ns | 4.92 ns / 8.16 ns | 6.09 ns / 8.44 ns | 22.7 ns / 14.8 ns |           23.2 ns / 14.9 ns |   46.6 ns / 20 ns |        22.7 ns / 15.9 ns |    4.81 ns / 8.2 ns |
| uint32_t: 1 024                     |   51 ns / 22.2 ns |  31.2 ns / 14.7 ns | 4.75 ns / 8.18 ns | 6.21 ns / 8.45 ns | 26.2 ns / 15.8 ns |           26.5 ns / 15.9 ns | 50.3 ns / 21.5 ns |        26.2 ns / 16.9 ns |   4.73 ns / 8.22 ns |
| uint32_t: 2 048                     |   56 ns / 25.9 ns |  32.1 ns / 15.3 ns |  4.6 ns / 8.21 ns | 6.29 ns / 8.49 ns | 31.8 ns / 16.9 ns |           32.1 ns / 17.1 ns | 54.6 ns / 25.6 ns |          32 ns / 18.1 ns |   4.71 ns / 8.23 ns |
| uint32_t: 4 096                     | 60.6 ns / 29.5 ns |  32.3 ns / 15.3 ns | 4.58 ns / 8.37 ns |  6.3 ns / 8.57 ns |   41.7 ns / 18 ns |           41.9 ns / 18.3 ns | 59.4 ns / 29.2 ns |        41.9 ns / 19.3 ns |    4.7 ns / 8.39 ns |
| std::string of 12 characters: 2     | 16.7 ns / 12.4 ns |  24.9 ns / 9.69 ns | 21.4 ns / 13.1 ns |                   |   15.5 ns / 11 ns |           9.58 ns / 11.3 ns | 5.51 ns / 10.6 ns |        5.42 ns / 9.98 ns |   5.52 ns / 9.21 ns |
| std::string of 12 characters: 4     | 22.2 ns / 18.5 ns |    21.7 ns / 11 ns | 14.8 ns / 13.1 ns |                   | 18.8 ns / 16.4 ns |           14.6 ns / 16.7 ns | 6.89 ns / 12.2 ns |        6.95 ns / 11.2 ns |   6.44 ns / 10.4 ns |
| std::string of 12 characters: 8     | 30.2 ns / 24.5 ns |  23.2 ns / 14.3 ns | 13.8 ns / 13.8 ns |                   | 23.3 ns / 18.7 ns |           20.7 ns / 19.2 ns |   8.45 ns / 15 ns |        8.44 ns / 14.6 ns |   8.06 ns / 13.2 ns |
| std::string of 12 characters: 16    | 43.2 ns / 30.8 ns |  34.2 ns / 21.7 ns | 14.5 ns / 13.6 ns |                   | 32.3 ns / 25.9 ns |             31 ns / 26.6 ns | 12.7 ns / 22.3 ns |        13.7 ns / 22.6 ns |   12.8 ns / 19.9 ns |
| std::string of 12 characters: 32    | 54.9 ns / 37.5 ns |  37.6 ns / 18.1 ns |   13 ns / 13.5 ns |                   | 46.9 ns / 30.2 ns |           46.4 ns / 31.1 ns | 53.4 ns / 35.3 ns |        46.4 ns / 30.3 ns |   16.1 ns / 13.7 ns |
| std::string of 12 characters: 64    |   64.3 ns / 43 ns |  37.1 ns / 17.2 ns | 13.4 ns / 13.5 ns |                   | 69.1 ns / 37.3 ns |           69.7 ns / 38.2 ns |   61.4 ns / 45 ns |          68 ns / 37.4 ns |   14.8 ns / 13.7 ns |
| std::string of 12 characters: 128   | 72.8 ns / 49.3 ns |  36.6 ns / 17.8 ns | 12.2 ns / 13.6 ns |                   |  104 ns / 44.7 ns |            106 ns / 44.8 ns | 69.8 ns / 50.5 ns |           103 ns / 45 ns |   12.8 ns / 13.8 ns |
| std::string of 12 characters: 256   | 80.1 ns / 56.6 ns |  36.8 ns / 22.1 ns | 12.4 ns / 13.6 ns |                   |  169 ns / 51.7 ns |            170 ns / 51.7 ns | 77.5 ns / 58.2 ns |           168 ns / 52 ns |   12.7 ns / 13.9 ns |
| std::string of 12 characters: 512   | 87.8 ns / 65.9 ns |  39.8 ns / 22.4 ns | 12.4 ns / 13.9 ns |                   |  288 ns / 58.2 ns |            302 ns / 58.4 ns | 84.7 ns / 66.1 ns |         288 ns / 58.9 ns |     12.4 ns / 14 ns |
| std::string of 12 characters: 1 024 |   97.4 ns / 75 ns |  42.1 ns / 23.6 ns | 12.5 ns / 14.3 ns |                   |  522 ns / 68.1 ns |            536 ns / 69.2 ns | 94.6 ns / 74.9 ns |         522 ns / 68.6 ns |   12.4 ns / 14.5 ns |
| std::string of 12 characters: 2 048 |  108 ns / 85.2 ns |    42.5 ns / 24 ns | 12.2 ns / 14.8 ns |                   |  982 ns / 78.8 ns |           1.01 µs / 83.2 ns |    105 ns / 85 ns |         984 ns / 80.3 ns |     12.1 ns / 15 ns |
| std::string of 12 characters: 4 096 |    118 ns / 97 ns |  42.7 ns / 24.7 ns | 12.1 ns / 15.1 ns |                   | 1.89 µs / 95.8 ns |           2.03 µs / 97.8 ns |  115 ns / 97.1 ns |        1.91 µs / 93.6 ns |   12.1 ns / 15.3 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         | 82.2 ns / 11.1 ns |   103 ns / 11.4 ns | 86.4 ns / 13.4 ns | 40.5 ns / 13.4 ns |   51 ns / 9.12 ns |           9.36 ns / 9.37 ns | 31.1 ns / 7.97 ns |         2.54 ns / 7.9 ns |    8.5 ns / 2.86 ns |
| uint32_t: 4                         |   74 ns / 15.7 ns |  95.2 ns / 14.4 ns | 37.4 ns / 13.4 ns | 23.8 ns / 13.4 ns |   43 ns / 11.5 ns |           12.4 ns / 11.7 ns | 14.6 ns / 8.51 ns |        2.82 ns / 8.59 ns |   5.68 ns / 3.53 ns |
| uint32_t: 8                         | 91.5 ns / 16.9 ns |  71.4 ns / 13.8 ns | 35.7 ns / 14.1 ns |     16 ns / 14 ns | 46.3 ns / 12.6 ns |           15.6 ns / 12.8 ns | 9.09 ns / 9.29 ns |        3.32 ns / 9.15 ns |    4.8 ns / 4.82 ns |
| uint32_t: 16                        |  135 ns / 21.5 ns |  70.1 ns / 12.3 ns | 41.6 ns / 13.4 ns | 21.5 ns / 13.4 ns | 28.6 ns / 14.2 ns |           16.7 ns / 14.4 ns |  7.9 ns / 13.5 ns |        4.79 ns / 11.2 ns |   5.03 ns / 7.22 ns |
| uint32_t: 32                        |  112 ns / 24.3 ns |  75.9 ns / 14.1 ns | 23.8 ns / 13.7 ns | 14.9 ns / 13.7 ns | 32.4 ns / 15.4 ns |           21.6 ns / 15.7 ns |  118 ns / 22.9 ns |        25.1 ns / 15.6 ns |   14.4 ns / 13.5 ns |
| uint32_t: 64                        |    130 ns / 26 ns |    82 ns / 16.1 ns | 19.6 ns / 13.6 ns | 16.1 ns / 13.6 ns | 28.4 ns / 16.9 ns |             26 ns / 17.4 ns |  116 ns / 27.7 ns |          29.3 ns / 17 ns |   16.2 ns / 13.5 ns |
| uint32_t: 128                       |  124 ns / 28.9 ns |  81.7 ns / 11.9 ns |   14.5 ns / 14 ns |   12.7 ns / 14 ns | 33.6 ns / 18.3 ns |           31.8 ns / 18.5 ns |  110 ns / 30.2 ns |        31.2 ns / 18.4 ns |   12.4 ns / 13.9 ns |
| uint32_t: 256                       |  119 ns / 32.6 ns |  80.1 ns / 14.8 ns |   14.9 ns / 14 ns |   14.9 ns / 14 ns | 36.3 ns / 19.7 ns |             36 ns / 19.8 ns |  130 ns / 35.1 ns |        35.5 ns / 19.8 ns |     14 ns / 13.9 ns |
| uint32_t: 512                       |  125 ns / 37.8 ns |  80.9 ns / 17.3 ns |   14.9 ns / 14 ns |   16.2 ns / 14 ns | 39.5 ns / 21.3 ns |           40.7 ns / 21.5 ns |  131 ns / 37.9 ns |          41 ns / 21.4 ns |     15 ns / 13.9 ns |
| uint32_t: 1 024                     |  122 ns / 44.2 ns |  76.2 ns / 18.4 ns | 14.9 ns / 14.1 ns | 16.5 ns / 14.1 ns | 48.1 ns / 22.7 ns |           49.4 ns / 23.1 ns |  122 ns / 44.4 ns |          50.2 ns / 23 ns |     14.8 ns / 14 ns |
| uint32_t: 2 048                     |    127 ns / 52 ns |  72.5 ns / 19.4 ns | 14.4 ns / 14.3 ns | 16.8 ns / 14.1 ns | 65.3 ns / 24.4 ns |           66.5 ns / 24.7 ns |  122 ns / 52.8 ns |        67.3 ns / 24.5 ns |   14.4 ns / 14.3 ns |
| uint32_t: 4 096                     |  145 ns / 59.8 ns |  71.3 ns / 19.9 ns |   14 ns / 14.8 ns | 16.9 ns / 14.5 ns | 98.9 ns / 26.4 ns |            100 ns / 26.7 ns |  144 ns / 62.3 ns |         100 ns / 26.6 ns |   14.7 ns / 14.7 ns |
| std::string of 12 characters: 2     |  105 ns / 21.5 ns |   116 ns / 22.9 ns | 88.9 ns / 24.8 ns |                   | 75.6 ns / 30.3 ns |             15.9 ns / 20 ns |   39 ns / 25.9 ns |        10.6 ns / 23.3 ns |     13 ns / 15.1 ns |
| std::string of 12 characters: 4     |  104 ns / 28.7 ns |  95.5 ns / 22.1 ns | 58.5 ns / 27.3 ns |                   |   76 ns / 49.5 ns |           30.4 ns / 28.4 ns | 33.2 ns / 21.1 ns |        20.4 ns / 38.4 ns |   16.9 ns / 36.6 ns |
| std::string of 12 characters: 8     | 88.1 ns / 53.7 ns |  86.3 ns / 31.8 ns | 53.3 ns / 27.4 ns |                   | 72.6 ns / 46.3 ns |           40.2 ns / 33.4 ns | 24.7 ns / 72.8 ns |        40.6 ns / 29.9 ns |   26.5 ns / 30.5 ns |
| std::string of 12 characters: 16    | 99.3 ns / 61.8 ns |   138 ns / 24.3 ns | 50.9 ns / 25.1 ns |                   | 56.5 ns / 67.4 ns |             64 ns / 69.1 ns | 43.4 ns / 59.8 ns |        81.5 ns / 54.9 ns |    35.3 ns / 118 ns |
| std::string of 12 characters: 32    |  139 ns / 72.3 ns |   107 ns / 24.4 ns |   33.6 ns / 25 ns |                   | 96.7 ns / 49.9 ns |           91.1 ns / 52.3 ns |  178 ns / 72.4 ns |            79 ns / 51 ns |   41.9 ns / 25.4 ns |
| std::string of 12 characters: 64    |  133 ns / 80.9 ns |  91.1 ns / 28.7 ns | 31.2 ns / 27.5 ns |                   |  121 ns / 59.7 ns |            119 ns / 61.8 ns |  179 ns / 82.2 ns |         140 ns / 60.3 ns |   34.5 ns / 27.1 ns |
| std::string of 12 characters: 128   |  175 ns / 89.6 ns |  91.4 ns / 25.5 ns | 29.1 ns / 25.5 ns |                   |    138 ns / 68 ns |              160 ns / 70 ns |  139 ns / 65.5 ns |         125 ns / 67.9 ns |   28.7 ns / 26.1 ns |
| std::string of 12 characters: 256   |  186 ns / 72.7 ns |  88.6 ns / 26.8 ns | 27.7 ns / 25.8 ns |                   |  231 ns / 75.4 ns |            188 ns / 90.3 ns |  187 ns / 83.3 ns |         189 ns / 77.7 ns |     28.2 ns / 26 ns |
| std::string of 12 characters: 512   |  154 ns / 83.3 ns |  99.2 ns / 34.3 ns | 27.7 ns / 28.7 ns |                   |  308 ns / 84.4 ns |             311 ns / 136 ns |  154 ns / 83.8 ns |          310 ns / 119 ns |   28.4 ns / 26.6 ns |
| std::string of 12 characters: 1 024 |  157 ns / 93.9 ns |  95.1 ns / 32.6 ns | 27.3 ns / 26.8 ns |                   |   597 ns / 114 ns |             549 ns / 105 ns |  204 ns / 94.7 ns |          598 ns / 141 ns |   27.1 ns / 27.2 ns |
| std::string of 12 characters: 2 048 |   169 ns / 111 ns |   104 ns / 34.7 ns | 30.9 ns / 27.3 ns |                   |  1.04 µs / 109 ns |            1.05 µs / 165 ns |   207 ns / 113 ns |          1.1 µs / 155 ns |   27.7 ns / 29.5 ns |
| std::string of 12 characters: 4 096 |   240 ns / 156 ns |   109 ns / 44.3 ns | 27.7 ns / 30.5 ns |                   |  2.06 µs / 175 ns |            2.07 µs / 129 ns |   217 ns / 136 ns |         2.06 µs / 125 ns |   27.3 ns / 31.6 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         |  95.8 ns / 9.1 ns |   155 ns / 12.2 ns | 90.9 ns / 15.3 ns | 48.6 ns / 15.3 ns | 85.3 ns / 10.6 ns |           11.9 ns / 11.5 ns |   34 ns / 8.64 ns |        2.92 ns / 9.05 ns |   5.85 ns / 8.81 ns |
| uint32_t: 4                         | 74.6 ns / 15.1 ns |   125 ns / 15.2 ns | 52.5 ns / 15.3 ns | 30.9 ns / 15.3 ns |   86 ns / 13.1 ns |           16.4 ns / 14.6 ns | 19.2 ns / 8.93 ns |        2.72 ns / 9.86 ns |    5.2 ns / 9.59 ns |
| uint32_t: 8                         |  100 ns / 16.8 ns |   104 ns / 14.3 ns |   44.4 ns / 16 ns | 17.2 ns / 15.9 ns | 57.8 ns / 14.9 ns |           19.2 ns / 15.5 ns | 10.1 ns / 9.82 ns |        3.65 ns / 10.7 ns |   4.86 ns / 10.8 ns |
| uint32_t: 16                        |  154 ns / 22.1 ns |   104 ns / 13.1 ns | 45.9 ns / 15.4 ns | 22.5 ns / 15.3 ns | 48.8 ns / 16.6 ns |           21.3 ns / 17.4 ns | 7.42 ns / 11.8 ns |        4.43 ns / 12.9 ns |   6.18 ns / 13.5 ns |
| uint32_t: 32                        |  131 ns / 27.5 ns |    96 ns / 14.9 ns |   30 ns / 15.6 ns | 15.4 ns / 15.5 ns | 42.2 ns / 18.3 ns |           27.7 ns / 18.8 ns |  120 ns / 24.5 ns |        28.1 ns / 18.2 ns |   16.1 ns / 15.7 ns |
| uint32_t: 64                        |  151 ns / 33.6 ns |   107 ns / 17.2 ns | 26.1 ns / 15.6 ns | 19.7 ns / 15.5 ns |   45.2 ns / 20 ns |           31.5 ns / 20.5 ns |  135 ns / 31.6 ns |        33.7 ns / 19.9 ns |   18.9 ns / 15.6 ns |
| uint32_t: 128                       |  135 ns / 41.9 ns |   101 ns / 13.1 ns |   18.2 ns / 16 ns | 14.4 ns / 15.9 ns |   46.8 ns / 22 ns |           36.9 ns / 23.4 ns |  131 ns / 42.2 ns |        37.7 ns / 22.2 ns |     15.5 ns / 16 ns |
| uint32_t: 256                       |  146 ns / 50.8 ns |   100 ns / 15.6 ns |   18.5 ns / 16 ns | 17.8 ns / 15.9 ns | 49.6 ns / 23.4 ns |           41.7 ns / 24.3 ns |  128 ns / 46.5 ns |          41 ns / 24.6 ns |     16.8 ns / 16 ns |
| uint32_t: 512                       |  155 ns / 53.9 ns |   104 ns / 18.3 ns |   17.7 ns / 16 ns | 18.6 ns / 15.9 ns | 56.9 ns / 24.8 ns |           45.9 ns / 26.3 ns |    133 ns / 53 ns |          50 ns / 25.5 ns |     17 ns / 16.1 ns |
| uint32_t: 1 024                     |  176 ns / 63.5 ns |   112 ns / 19.8 ns | 17.1 ns / 16.1 ns |   19.1 ns / 16 ns |   67.6 ns / 27 ns |           55.1 ns / 28.9 ns |  144 ns / 64.8 ns |        56.8 ns / 27.4 ns |   16.7 ns / 16.1 ns |
| uint32_t: 2 048                     |  181 ns / 73.2 ns |   103 ns / 21.9 ns | 16.7 ns / 16.4 ns |   19.8 ns / 16 ns | 72.2 ns / 28.4 ns |             75.6 ns / 30 ns |  142 ns / 75.6 ns |          75 ns / 29.4 ns |   16.6 ns / 16.4 ns |
| uint32_t: 4 096                     |  211 ns / 85.7 ns |   104 ns / 22.7 ns | 17.4 ns / 17.1 ns | 20.2 ns / 16.5 ns |  106 ns / 31.7 ns |            119 ns / 32.3 ns |  157 ns / 85.2 ns |         113 ns / 31.8 ns |   19.4 ns / 17.1 ns |
| std::string of 12 characters: 2     |  106 ns / 34.9 ns |   142 ns / 23.7 ns |  117 ns / 27.4 ns |                   | 69.7 ns / 33.7 ns |           20.1 ns / 27.6 ns | 42.4 ns / 26.3 ns |        12.5 ns / 16.9 ns |   13.7 ns / 27.2 ns |
| std::string of 12 characters: 4     |  114 ns / 31.2 ns |   117 ns / 27.1 ns | 67.9 ns / 27.1 ns |                   |   88 ns / 50.1 ns |               37 ns / 51 ns | 25.9 ns / 36.8 ns |        23.1 ns / 43.3 ns |   24.3 ns / 40.9 ns |
| std::string of 12 characters: 8     |  127 ns / 60.3 ns |  98.3 ns / 34.8 ns | 59.8 ns / 28.8 ns |                   | 91.2 ns / 62.2 ns |             54.5 ns / 63 ns | 52.7 ns / 78.9 ns |        45.8 ns / 78.4 ns |   43.2 ns / 73.5 ns |
| std::string of 12 characters: 16    |  148 ns / 72.4 ns |   149 ns / 26.9 ns | 57.8 ns / 26.5 ns |                   |  100 ns / 73.2 ns |           70.1 ns / 74.3 ns |  96.9 ns / 140 ns |        95.6 ns / 79.8 ns |    83.2 ns / 141 ns |
| std::string of 12 characters: 32    |  157 ns / 55.4 ns |   140 ns / 28.3 ns | 46.5 ns / 28.9 ns |                   |  114 ns / 86.8 ns |           92.3 ns / 75.2 ns |  222 ns / 73.3 ns |        98.4 ns / 86.7 ns |   73.4 ns / 30.9 ns |
| std::string of 12 characters: 64    |  185 ns / 64.3 ns |   130 ns / 33.8 ns | 42.9 ns / 28.6 ns |                   |  145 ns / 92.6 ns |            130 ns / 95.7 ns |   195 ns / 101 ns |          143 ns / 101 ns |   56.4 ns / 28.5 ns |
| std::string of 12 characters: 128   |   211 ns / 116 ns |   131 ns / 24.6 ns | 36.5 ns / 27.7 ns |                   |   179 ns / 117 ns |             180 ns / 118 ns |   218 ns / 118 ns |          184 ns / 115 ns |   43.5 ns / 31.8 ns |
| std::string of 12 characters: 256   |   218 ns / 133 ns |   132 ns / 32.2 ns | 35.9 ns / 28.1 ns |                   |   238 ns / 155 ns |             223 ns / 135 ns |   209 ns / 135 ns |          274 ns / 134 ns |   39.2 ns / 29.9 ns |
| std::string of 12 characters: 512   |   235 ns / 150 ns |   129 ns / 37.7 ns | 34.4 ns / 30.4 ns |                   |   394 ns / 150 ns |             409 ns / 144 ns |   236 ns / 151 ns |          415 ns / 148 ns |   36.7 ns / 32.6 ns |
| std::string of 12 characters: 1 024 |   233 ns / 115 ns |   132 ns / 38.4 ns | 33.9 ns / 30.3 ns |                   |   685 ns / 165 ns |             698 ns / 191 ns |   242 ns / 165 ns |          688 ns / 164 ns |   35.4 ns / 33.9 ns |
| std::string of 12 characters: 2 048 |   265 ns / 130 ns |   108 ns / 36.7 ns | 33.8 ns / 30.5 ns |                   |  1.21 µs / 157 ns |            1.24 µs / 140 ns |   253 ns / 192 ns |         1.25 µs / 179 ns |     38 ns / 34.4 ns |
| std::string of 12 characters: 4 096 |   279 ns / 203 ns |   111 ns / 46.7 ns | 38.6 ns / 33.6 ns |                   |  2.38 µs / 195 ns |             2.4 µs / 200 ns |   243 ns / 203 ns |         2.38 µs / 174 ns |   35.8 ns / 37.9 ns |

</details>

<details><summary>Hash maps (time per operation or element), GCC 13</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            12.3 ns |              7.5 ns |          4.71 ns |      5.23 ns |                   2.4× faster |                    1.4× faster |            1.1× faster |
| uint32_t: Build 10 000                       |            28.1 ns |             9.49 ns |          12.2 ns |      9.78 ns |                   2.9× faster |                           same |            1.2× slower |
| uint32_t: Build 1 000 000                    |             228 ns |             20.1 ns |          16.4 ns |      16.2 ns |                    14× faster |                    1.2× faster |                   same |
| uint32_t: Build 100 from a vector            |            12.2 ns |             5.08 ns |          2.63 ns |      2.38 ns |                   5.1× faster |                    2.1× faster |            1.1× slower |
| uint32_t: Build 10 000 from a vector         |            27.9 ns |             3.11 ns |           2.4 ns |      3.16 ns |                   8.8× faster |                           same |            1.3× faster |
| uint32_t: Build 1 000 000 from a vector      |             234 ns |             9.28 ns |          3.98 ns |      7.85 ns |                    30× faster |                    1.2× faster |            2.0× faster |
| uint32_t: Build 100 from a FlatHashMap       |            12.5 ns |             7.41 ns |          3.44 ns |      3.15 ns |                   4.0× faster |                    2.4× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |              29 ns |             9.08 ns |           3.8 ns |      3.34 ns |                   8.7× faster |                    2.7× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             234 ns |             13.7 ns |          6.41 ns |      7.28 ns |                    32× faster |                    1.9× faster |            1.1× faster |
| uint32_t: Lookup hit in 100                  |            1.99 ns |             1.39 ns |          1.37 ns |      1.28 ns |                   1.6× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            2.34 ns |             1.46 ns |          1.65 ns |      1.61 ns |                   1.5× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            31.2 ns |             12.3 ns |            10 ns |      14.1 ns |                   2.2× faster |                    1.1× slower |            1.4× faster |
| uint32_t: Lookup miss in 100                 |            2.57 ns |             1.55 ns |           1.4 ns |      1.13 ns |                   2.3× faster |                    1.4× faster |            1.2× slower |
| uint32_t: Lookup miss in 10 000              |            2.87 ns |             1.66 ns |          1.36 ns |      1.34 ns |                   2.1× faster |                    1.2× faster |                   same |
| uint32_t: Lookup miss in 1 000 000           |            32.9 ns |             3.63 ns |          3.41 ns |       3.1 ns |                    11× faster |                    1.2× faster |            1.1× slower |
| uint32_t: Lookup then compute in 100         |            16.1 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.1 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             128 ns |             29.2 ns |          21.7 ns |      33.7 ns |                   3.8× faster |                    1.2× slower |            1.6× faster |
| uint32_t: Erase + insert in 100              |            16.2 ns |              8.5 ns |          5.86 ns |      6.79 ns |                   2.4× faster |                    1.3× faster |            1.2× faster |
| uint32_t: Erase + insert in 10 000           |            35.9 ns |             27.9 ns |          5.39 ns |      6.05 ns |                   5.9× faster |                    4.6× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             228 ns |             42.5 ns |          21.2 ns |      15.1 ns |                    15× faster |                    2.8× faster |            1.4× slower |
| uint32_t: Lookup hit in 36 400, new          |            6.83 ns |             1.54 ns |          1.66 ns |      1.88 ns |                   3.6× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            6.77 ns |             1.54 ns |          1.75 ns |      2.11 ns |                   3.2× faster |                    1.4× slower |            1.2× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            35.4 ns |             11.8 ns |          9.25 ns |      15.1 ns |                   2.3× faster |                    1.3× slower |            1.6× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            35.8 ns |             11.1 ns |          10.7 ns |      16.9 ns |                   2.1× faster |                    1.5× slower |            1.6× faster |
| uint32_t: Lookup miss in 36 400, new         |            11.3 ns |             1.92 ns |          1.61 ns |      1.44 ns |                   7.8× faster |                    1.3× faster |            1.1× slower |
| uint32_t: Lookup miss in 36 400, churned     |            11.4 ns |             6.72 ns |          2.89 ns |      2.92 ns |                   3.9× faster |                    2.3× faster |                   same |
| uint32_t: Lookup miss in 1 165 000, new      |            40.5 ns |             4.25 ns |          3.86 ns |      3.72 ns |                    11× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 1 165 000, churned  |            39.3 ns |             8.88 ns |          5.83 ns |      6.27 ns |                   6.3× faster |                    1.4× faster |            1.1× faster |
| uint32_t: Iterate 100                        |            0.79 ns |             0.27 ns |          0.85 ns |      0.22 ns |                   3.6× faster |                    1.2× faster |            3.9× slower |
| uint32_t: Iterate 10 000                     |            1.81 ns |             0.32 ns |             1 ns |      0.21 ns |                   8.7× faster |                    1.6× faster |            4.8× slower |
| uint32_t: Iterate 1 000 000                  |            45.9 ns |             5.26 ns |          1.27 ns |      0.21 ns |                   216× faster |                     25× faster |            6.0× slower |
| std::string: Build 100                       |            26.2 ns |             33.7 ns |                  |      26.2 ns |                          same |                    1.3× faster |                        |
| std::string: Build 10 000                    |            62.2 ns |             38.6 ns |                  |        36 ns |                   1.7× faster |                    1.1× faster |                        |
| std::string: Build 1 000 000                 |             654 ns |              287 ns |                  |      76.4 ns |                   8.6× faster |                    3.8× faster |                        |
| std::string: Lookup hit in 100               |            7.34 ns |             4.21 ns |                  |      7.29 ns |                          same |                    1.7× slower |                        |
| std::string: Lookup hit in 10 000            |              21 ns |             9.46 ns |                  |      16.2 ns |                   1.3× faster |                    1.7× slower |                        |
| std::string: Lookup hit in 1 000 000         |             220 ns |              115 ns |                  |       180 ns |                   1.2× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 100              |            6.32 ns |             2.76 ns |                  |      5.05 ns |                   1.3× faster |                    1.8× slower |                        |
| std::string: Lookup miss in 10 000           |            22.9 ns |             4.23 ns |                  |         7 ns |                   3.3× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 1 000 000        |             200 ns |             44.6 ns |                  |      80.7 ns |                   2.5× faster |                    1.8× slower |                        |
| std::string: Erase + insert in 100 000       |             106 ns |             92.5 ns |                  |      43.1 ns |                   2.5× faster |                    2.1× faster |                        |
| Complex values: Build 100 000                |             344 ns |              286 ns |           277 ns |       293 ns |                   1.2× faster |                           same |            1.1× faster |
| Complex values: Erase + insert in 100 000    |             152 ns |              119 ns |           111 ns |      70.5 ns |                   2.2× faster |                    1.7× faster |            1.6× slower |
| uint32_t set: Insert 1 000, erase half       |            19.7 ns |             7.93 ns |          7.15 ns |      5.99 ns |                   3.3× faster |                    1.3× faster |            1.2× slower |
| uint32_t set: Insert 100 000, erase half     |            42.3 ns |             8.43 ns |          9.33 ns |        10 ns |                   4.2× faster |                    1.2× slower |            1.1× faster |

</details>

<details><summary>SmallHashMap (time per map), GCC 13</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |             726 ns |              405 ns |           232 ns |       245 ns |                                   172 ns |                        4.2× faster |
| uint32_t: 90 % small |             329 ns |              178 ns |           121 ns |       131 ns |                                  71.3 ns |                        4.6× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 23</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            11.9 ns |             7.49 ns |          4.87 ns |      5.13 ns |                   2.3× faster |                    1.5× faster |            1.1× faster |
| uint32_t: Build 10 000                       |            28.1 ns |              8.9 ns |          12.1 ns |      8.22 ns |                   3.4× faster |                    1.1× faster |            1.5× slower |
| uint32_t: Build 1 000 000                    |             230 ns |             19.7 ns |          16.2 ns |      15.8 ns |                    15× faster |                    1.3× faster |                   same |
| uint32_t: Build 100 from a vector            |              13 ns |             5.33 ns |          2.76 ns |      2.39 ns |                   5.4× faster |                    2.2× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            28.8 ns |             3.22 ns |          2.48 ns |      3.16 ns |                   9.1× faster |                           same |            1.3× faster |
| uint32_t: Build 1 000 000 from a vector      |             231 ns |               10 ns |          4.24 ns |      7.87 ns |                    29× faster |                    1.3× faster |            1.9× faster |
| uint32_t: Build 100 from a FlatHashMap       |            13.2 ns |             7.59 ns |          3.74 ns |      3.25 ns |                   4.0× faster |                    2.3× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |              30 ns |             8.88 ns |          3.97 ns |      3.27 ns |                   9.2× faster |                    2.7× faster |            1.2× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             234 ns |             14.5 ns |          6.51 ns |       7.5 ns |                    31× faster |                    1.9× faster |            1.2× faster |
| uint32_t: Lookup hit in 100                  |            1.77 ns |             1.21 ns |          1.54 ns |      1.39 ns |                   1.3× faster |                    1.2× slower |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            2.05 ns |             1.38 ns |          1.83 ns |      1.78 ns |                   1.2× faster |                    1.3× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            32.6 ns |             10.2 ns |          10.1 ns |      14.9 ns |                   2.2× faster |                    1.5× slower |            1.5× faster |
| uint32_t: Lookup miss in 100                 |            2.33 ns |             1.14 ns |          1.34 ns |      1.25 ns |                   1.9× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup miss in 10 000              |             2.6 ns |             1.19 ns |           1.4 ns |      1.37 ns |                   1.9× faster |                    1.2× slower |                   same |
| uint32_t: Lookup miss in 1 000 000           |            34.7 ns |             3.33 ns |          3.35 ns |      3.68 ns |                   9.4× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup then compute in 100         |              16 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.1 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             128 ns |             28.5 ns |          21.3 ns |      34.9 ns |                   3.7× faster |                    1.2× slower |            1.6× faster |
| uint32_t: Erase + insert in 100              |            14.3 ns |             8.88 ns |          6.42 ns |       6.7 ns |                   2.1× faster |                    1.3× faster |                   same |
| uint32_t: Erase + insert in 10 000           |              35 ns |             28.9 ns |          5.44 ns |      5.99 ns |                   5.8× faster |                    4.8× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             227 ns |             44.7 ns |          20.2 ns |      14.5 ns |                    16× faster |                    3.1× faster |            1.4× slower |
| uint32_t: Lookup hit in 36 400, new          |             6.8 ns |             1.39 ns |          1.75 ns |      2.13 ns |                   3.2× faster |                    1.5× slower |            1.2× faster |
| uint32_t: Lookup hit in 36 400, churned      |            6.48 ns |             1.42 ns |          1.84 ns |      2.19 ns |                   3.0× faster |                    1.5× slower |            1.2× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            33.5 ns |             9.69 ns |          8.91 ns |      17.2 ns |                   1.9× faster |                    1.8× slower |            1.9× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            33.3 ns |             9.28 ns |          11.4 ns |      18.5 ns |                   1.8× faster |                    2.0× slower |            1.6× faster |
| uint32_t: Lookup miss in 36 400, new         |            10.8 ns |             1.56 ns |          1.54 ns |      1.68 ns |                   6.5× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            10.7 ns |             5.63 ns |          2.68 ns |      2.88 ns |                   3.7× faster |                    2.0× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            38.9 ns |             3.66 ns |          3.74 ns |      4.22 ns |                   9.2× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            38.8 ns |             7.92 ns |          5.81 ns |      7.28 ns |                   5.3× faster |                    1.1× faster |            1.3× faster |
| uint32_t: Iterate 100                        |             0.8 ns |             0.27 ns |           0.9 ns |      0.29 ns |                   2.8× faster |                    1.1× slower |            3.1× slower |
| uint32_t: Iterate 10 000                     |            1.81 ns |             0.35 ns |          1.03 ns |      0.22 ns |                   8.1× faster |                    1.6× faster |            4.6× slower |
| uint32_t: Iterate 1 000 000                  |              46 ns |             5.26 ns |          1.31 ns |      0.23 ns |                   204× faster |                     23× faster |            5.8× slower |
| std::string: Build 100                       |            26.5 ns |             34.7 ns |                  |      27.5 ns |                          same |                    1.3× faster |                        |
| std::string: Build 10 000                    |            62.8 ns |             38.7 ns |                  |      37.4 ns |                   1.7× faster |                           same |                        |
| std::string: Build 1 000 000                 |             661 ns |              284 ns |                  |      77.1 ns |                   8.6× faster |                    3.7× faster |                        |
| std::string: Lookup hit in 100               |            7.36 ns |              4.1 ns |                  |      7.94 ns |                   1.1× slower |                    1.9× slower |                        |
| std::string: Lookup hit in 10 000            |            20.8 ns |             9.29 ns |                  |      17.2 ns |                   1.2× faster |                    1.8× slower |                        |
| std::string: Lookup hit in 1 000 000         |             219 ns |              112 ns |                  |       193 ns |                   1.1× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 100              |            6.73 ns |             3.14 ns |                  |      5.49 ns |                   1.2× faster |                    1.8× slower |                        |
| std::string: Lookup miss in 10 000           |            21.7 ns |             4.71 ns |                  |      7.19 ns |                   3.0× faster |                    1.5× slower |                        |
| std::string: Lookup miss in 1 000 000        |             211 ns |             45.3 ns |                  |      81.9 ns |                   2.6× faster |                    1.8× slower |                        |
| std::string: Erase + insert in 100 000       |             118 ns |             93.8 ns |                  |      44.9 ns |                   2.6× faster |                    2.1× faster |                        |
| Complex values: Build 100 000                |             344 ns |              300 ns |           277 ns |       289 ns |                   1.2× faster |                           same |                   same |
| Complex values: Erase + insert in 100 000    |             151 ns |              119 ns |           111 ns |      83.5 ns |                   1.8× faster |                    1.4× faster |            1.3× slower |
| uint32_t set: Insert 1 000, erase half       |            19.9 ns |             7.99 ns |          6.96 ns |      5.91 ns |                   3.4× faster |                    1.4× faster |            1.2× slower |
| uint32_t set: Insert 100 000, erase half     |            42.9 ns |             7.92 ns |          9.01 ns |      9.68 ns |                   4.4× faster |                    1.2× slower |            1.1× faster |

</details>

<details><summary>SmallHashMap (time per map), Clang 23</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |             670 ns |              382 ns |           223 ns |       227 ns |                                   161 ns |                        4.2× faster |
| uint32_t: 90 % small |             300 ns |              163 ns |           120 ns |       136 ns |                                    64 ns |                        4.7× faster |

</details>

<details><summary>Hash maps (time per operation or element), Apple Clang 21 on Apple M5 Pro</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |              16 ns |             7.37 ns |          6.81 ns |      8.21 ns |                   1.9× faster |                    1.1× slower |            1.2× faster |
| uint32_t: Build 10 000                       |            23.3 ns |             7.25 ns |          7.99 ns |      5.58 ns |                   4.2× faster |                    1.3× faster |            1.4× slower |
| uint32_t: Build 1 000 000                    |            92.1 ns |             10.2 ns |           6.8 ns |      6.59 ns |                    14× faster |                    1.6× faster |                   same |
| uint32_t: Build 100 from a vector            |              16 ns |             5.28 ns |          3.99 ns |      3.81 ns |                   4.2× faster |                    1.4× faster |                   same |
| uint32_t: Build 10 000 from a vector         |            23.3 ns |             2.74 ns |          2.08 ns |      1.58 ns |                    15× faster |                    1.7× faster |            1.3× slower |
| uint32_t: Build 1 000 000 from a vector      |            94.8 ns |             4.54 ns |          2.43 ns |      1.76 ns |                    54× faster |                    2.6× faster |            1.4× slower |
| uint32_t: Build 100 from a FlatHashMap       |            16.7 ns |             7.63 ns |          4.63 ns |      4.49 ns |                   3.7× faster |                    1.7× faster |                   same |
| uint32_t: Build 10 000 from a FlatHashMap    |            22.7 ns |             8.88 ns |          3.64 ns |      3.43 ns |                   6.6× faster |                    2.6× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |            96.5 ns |             11.4 ns |          4.41 ns |      3.96 ns |                    24× faster |                    2.9× faster |            1.1× slower |
| uint32_t: Lookup hit in 100                  |            1.33 ns |             1.31 ns |          1.59 ns |      1.52 ns |                   1.1× slower |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 10 000               |               2 ns |             1.45 ns |          1.73 ns |      1.69 ns |                   1.2× faster |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            13.5 ns |             2.26 ns |          2.91 ns |      3.25 ns |                   4.1× faster |                    1.4× slower |            1.1× faster |
| uint32_t: Lookup miss in 100                 |             1.2 ns |             1.59 ns |          1.12 ns |      1.11 ns |                   1.1× faster |                    1.4× faster |                   same |
| uint32_t: Lookup miss in 10 000              |            2.06 ns |             1.37 ns |          1.19 ns |      1.15 ns |                   1.8× faster |                    1.2× faster |                   same |
| uint32_t: Lookup miss in 1 000 000           |              17 ns |                2 ns |          2.09 ns |      1.78 ns |                   9.6× faster |                    1.1× faster |            1.2× slower |
| uint32_t: Lookup then compute in 100         |            17.7 ns |             17.7 ns |          17.7 ns |      17.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            17.7 ns |             17.7 ns |          17.7 ns |      17.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |              46 ns |             17.8 ns |          17.7 ns |      18.1 ns |                   2.5× faster |                           same |                   same |
| uint32_t: Erase + insert in 100              |              23 ns |             7.64 ns |          7.51 ns |      7.11 ns |                   3.2× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Erase + insert in 10 000           |            35.4 ns |               26 ns |          3.84 ns |      4.34 ns |                   8.2× faster |                    6.0× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             120 ns |             27.8 ns |           8.6 ns |      9.17 ns |                    13× faster |                    3.0× faster |            1.1× faster |
| uint32_t: Lookup hit in 36 400, new          |            4.34 ns |             1.52 ns |          1.78 ns |      1.82 ns |                   2.4× faster |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 36 400, churned      |            4.13 ns |             1.67 ns |          1.78 ns |      1.76 ns |                   2.3× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            13.4 ns |              2.3 ns |          3.13 ns |       3.6 ns |                   3.7× faster |                    1.6× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            13.3 ns |             2.53 ns |          4.57 ns |      4.85 ns |                   2.7× faster |                    1.9× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, new         |            3.02 ns |             1.61 ns |          1.44 ns |      1.54 ns |                   2.0× faster |                           same |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            3.03 ns |             2.19 ns |          1.54 ns |      1.68 ns |                   1.8× faster |                    1.3× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |              21 ns |             2.46 ns |          2.53 ns |      2.21 ns |                   9.5× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup miss in 1 165 000, churned  |            19.2 ns |             4.55 ns |          4.46 ns |      4.31 ns |                   4.5× faster |                    1.1× faster |                   same |
| uint32_t: Iterate 100                        |            0.52 ns |             0.34 ns |          1.23 ns |      0.24 ns |                   2.2× faster |                    1.4× faster |            5.2× slower |
| uint32_t: Iterate 10 000                     |            1.99 ns |              0.7 ns |          1.09 ns |      0.24 ns |                   8.3× faster |                    2.9× faster |            4.5× slower |
| uint32_t: Iterate 1 000 000                  |            19.7 ns |              4.3 ns |          1.39 ns |      0.25 ns |                    80× faster |                     18× faster |            5.7× slower |
| std::string: Build 100                       |            31.8 ns |             23.8 ns |                  |      22.5 ns |                   1.4× faster |                    1.1× faster |                        |
| std::string: Build 10 000                    |            46.8 ns |             35.2 ns |                  |      30.4 ns |                   1.5× faster |                    1.2× faster |                        |
| std::string: Build 1 000 000                 |             202 ns |               77 ns |                  |      34.7 ns |                   5.8× faster |                    2.2× faster |                        |
| std::string: Lookup hit in 100               |             6.3 ns |             4.97 ns |                  |      6.55 ns |                          same |                    1.3× slower |                        |
| std::string: Lookup hit in 10 000            |            10.6 ns |             6.67 ns |                  |      9.82 ns |                   1.1× faster |                    1.5× slower |                        |
| std::string: Lookup hit in 1 000 000         |            93.7 ns |             48.5 ns |                  |      79.2 ns |                   1.2× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 100              |            3.64 ns |             2.76 ns |                  |      3.74 ns |                          same |                    1.4× slower |                        |
| std::string: Lookup miss in 10 000           |            5.64 ns |             3.04 ns |                  |       4.5 ns |                   1.3× faster |                    1.5× slower |                        |
| std::string: Lookup miss in 1 000 000        |            54.4 ns |               13 ns |                  |      17.1 ns |                   3.2× faster |                    1.3× slower |                        |
| std::string: Erase + insert in 100 000       |            99.5 ns |             96.5 ns |                  |      46.4 ns |                   2.1× faster |                    2.1× faster |                        |
| Complex values: Build 100 000                |            91.3 ns |             65.7 ns |          62.6 ns |      48.2 ns |                   1.9× faster |                    1.4× faster |            1.3× slower |
| Complex values: Erase + insert in 100 000    |             113 ns |              100 ns |          66.2 ns |      60.8 ns |                   1.9× faster |                    1.6× faster |            1.1× slower |
| uint32_t set: Insert 1 000, erase half       |            18.7 ns |             6.19 ns |          6.69 ns |      6.45 ns |                   2.9× faster |                           same |                   same |
| uint32_t set: Insert 100 000, erase half     |            30.5 ns |             9.99 ns |          7.29 ns |      5.54 ns |                   5.5× faster |                    1.8× faster |            1.3× slower |

</details>

<details><summary>SmallHashMap (time per map), Apple Clang 21 on Apple M5 Pro</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |             770 ns |              413 ns |           232 ns |       266 ns |                                   210 ns |                        3.7× faster |
| uint32_t: 90 % small |             392 ns |              190 ns |           117 ns |       135 ns |                                  84.6 ns |                        4.6× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 21 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            31.8 ns |             11.7 ns |          11.2 ns |      13.3 ns |                   2.4× faster |                    1.1× slower |            1.2× faster |
| uint32_t: Build 10 000                       |            45.9 ns |             12.3 ns |          15.6 ns |      12.6 ns |                   3.7× faster |                           same |            1.2× slower |
| uint32_t: Build 1 000 000                    |             324 ns |             19.9 ns |          15.3 ns |      23.9 ns |                    14× faster |                    1.2× slower |            1.6× faster |
| uint32_t: Build 100 from a vector            |            32.9 ns |             7.72 ns |          7.67 ns |      7.52 ns |                   4.4× faster |                           same |                   same |
| uint32_t: Build 10 000 from a vector         |            47.4 ns |             4.98 ns |          3.89 ns |      3.23 ns |                    15× faster |                    1.5× faster |            1.2× slower |
| uint32_t: Build 1 000 000 from a vector      |             310 ns |             12.6 ns |          5.92 ns |      6.78 ns |                    46× faster |                    1.9× faster |            1.1× faster |
| uint32_t: Build 100 from a FlatHashMap       |            33.3 ns |             11.7 ns |          8.41 ns |      7.98 ns |                   4.2× faster |                    1.5× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            50.5 ns |             14.3 ns |          7.18 ns |      6.79 ns |                   7.4× faster |                    2.1× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             320 ns |             20.5 ns |          8.08 ns |      9.05 ns |                    35× faster |                    2.3× faster |            1.1× faster |
| uint32_t: Lookup hit in 100                  |            5.52 ns |             2.25 ns |          2.51 ns |       2.5 ns |                   2.2× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 10 000               |            4.97 ns |             2.34 ns |          2.73 ns |      2.85 ns |                   1.7× faster |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            25.9 ns |             12.9 ns |          19.1 ns |      22.3 ns |                   1.2× faster |                    1.7× slower |            1.2× faster |
| uint32_t: Lookup miss in 100                 |            7.22 ns |             2.27 ns |          1.95 ns |      1.85 ns |                   3.9× faster |                    1.2× faster |            1.1× slower |
| uint32_t: Lookup miss in 10 000              |            10.3 ns |             2.25 ns |          2.14 ns |      2.12 ns |                   4.9× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 1 000 000           |            32.9 ns |             5.04 ns |          6.91 ns |      10.2 ns |                   3.2× faster |                    2.0× slower |            1.5× faster |
| uint32_t: Lookup then compute in 100         |            16.5 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            17.2 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             110 ns |             38.2 ns |          37.9 ns |      63.7 ns |                   1.7× faster |                    1.7× slower |            1.7× faster |
| uint32_t: Erase + insert in 100              |            23.9 ns |             16.7 ns |          13.6 ns |      13.6 ns |                   1.8× faster |                    1.2× faster |                   same |
| uint32_t: Erase + insert in 10 000           |            42.9 ns |             39.2 ns |          8.58 ns |      9.39 ns |                   4.6× faster |                    4.2× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             286 ns |             75.6 ns |            45 ns |      51.5 ns |                   5.6× faster |                    1.5× faster |            1.1× faster |
| uint32_t: Lookup hit in 36 400, new          |            9.57 ns |             2.52 ns |          3.15 ns |       3.5 ns |                   2.7× faster |                    1.4× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |             9.7 ns |             2.73 ns |          4.84 ns |      5.02 ns |                   1.9× faster |                    1.8× slower |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            27.9 ns |             12.9 ns |          18.8 ns |        26 ns |                   1.1× faster |                    2.0× slower |            1.4× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            27.8 ns |               13 ns |          20.1 ns |      27.2 ns |                          same |                    2.1× slower |            1.4× faster |
| uint32_t: Lookup miss in 36 400, new         |            13.7 ns |             2.61 ns |          2.48 ns |      2.78 ns |                   4.9× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            13.7 ns |             5.67 ns |           4.7 ns |      5.16 ns |                   2.7× faster |                    1.1× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            37.4 ns |             5.84 ns |          7.76 ns |      11.8 ns |                   3.2× faster |                    2.0× slower |            1.5× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            36.1 ns |             8.32 ns |          9.68 ns |      13.4 ns |                   2.7× faster |                    1.6× slower |            1.4× faster |
| uint32_t: Iterate 100                        |             1.1 ns |             0.67 ns |          2.08 ns |      0.44 ns |                   2.5× faster |                    1.5× faster |            4.7× slower |
| uint32_t: Iterate 10 000                     |            3.33 ns |             0.79 ns |           2.4 ns |      0.41 ns |                   8.1× faster |                    1.9× faster |            5.9× slower |
| uint32_t: Iterate 1 000 000                  |            72.4 ns |             5.15 ns |          2.33 ns |      0.43 ns |                   168× faster |                     12× faster |            5.4× slower |
| std::string: Build 100                       |            71.1 ns |             48.1 ns |                  |      44.7 ns |                   1.6× faster |                    1.1× faster |                        |
| std::string: Build 10 000                    |            98.9 ns |             76.9 ns |                  |      58.6 ns |                   1.7× faster |                    1.3× faster |                        |
| std::string: Build 1 000 000                 |             582 ns |              256 ns |                  |       117 ns |                   5.0× faster |                    2.2× faster |                        |
| std::string: Lookup hit in 100               |            16.7 ns |             8.82 ns |                  |        15 ns |                   1.1× faster |                    1.7× slower |                        |
| std::string: Lookup hit in 10 000            |              29 ns |               15 ns |                  |      22.5 ns |                   1.3× faster |                    1.5× slower |                        |
| std::string: Lookup hit in 1 000 000         |             225 ns |              140 ns |                  |       197 ns |                   1.1× faster |                    1.4× slower |                        |
| std::string: Lookup miss in 100              |            13.6 ns |             5.64 ns |                  |      9.77 ns |                   1.4× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 10 000           |            32.2 ns |             8.23 ns |                  |        15 ns |                   2.2× faster |                    1.8× slower |                        |
| std::string: Lookup miss in 1 000 000        |             199 ns |             54.1 ns |                  |      91.8 ns |                   2.2× faster |                    1.7× slower |                        |
| std::string: Erase + insert in 100 000       |             365 ns |              224 ns |                  |        61 ns |                   6.0× faster |                    3.7× faster |                        |
| Complex values: Build 100 000                |             464 ns |              207 ns |           205 ns |       133 ns |                   3.5× faster |                    1.6× faster |            1.5× slower |
| Complex values: Erase + insert in 100 000    |             334 ns |              164 ns |           130 ns |      82.3 ns |                   4.1× faster |                    2.0× faster |            1.6× slower |
| uint32_t set: Insert 1 000, erase half       |            31.4 ns |               15 ns |          11.8 ns |      12.7 ns |                   2.5× faster |                    1.2× faster |            1.1× faster |
| uint32_t set: Insert 100 000, erase half     |            68.1 ns |             15.8 ns |          13.2 ns |      11.2 ns |                   6.1× faster |                    1.4× faster |            1.2× slower |

</details>

<details><summary>SmallHashMap (time per map), Clang 21 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.05 µs |              591 ns |           442 ns |       436 ns |                                   327 ns |                        3.2× faster |
| uint32_t: 90 % small |             439 ns |              279 ns |           242 ns |       244 ns |                                   132 ns |                        3.3× faster |

</details>

<details><summary>Hash maps (time per operation or element), GCC 15 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            35.3 ns |             12.3 ns |          11.7 ns |      13.6 ns |                   2.6× faster |                    1.1× slower |            1.2× faster |
| uint32_t: Build 10 000                       |            49.1 ns |             15.7 ns |          16.6 ns |      12.8 ns |                   3.8× faster |                    1.2× faster |            1.3× slower |
| uint32_t: Build 1 000 000                    |             331 ns |             20.9 ns |          16.2 ns |      24.5 ns |                    14× faster |                    1.2× slower |            1.5× faster |
| uint32_t: Build 100 from a vector            |            33.2 ns |             7.62 ns |           7.7 ns |      8.14 ns |                   4.1× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Build 10 000 from a vector         |            47.1 ns |             8.85 ns |          3.75 ns |      2.89 ns |                    16× faster |                    3.1× faster |            1.3× slower |
| uint32_t: Build 1 000 000 from a vector      |             323 ns |             13.2 ns |          6.24 ns |      7.16 ns |                    45× faster |                    1.8× faster |            1.1× faster |
| uint32_t: Build 100 from a FlatHashMap       |            34.2 ns |             12.8 ns |          8.08 ns |      7.59 ns |                   4.5× faster |                    1.7× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            50.1 ns |             15.5 ns |          6.12 ns |      6.32 ns |                   7.9× faster |                    2.5× faster |                   same |
| uint32_t: Build 1 000 000 from a FlatHashMap |             322 ns |             21.5 ns |          7.72 ns |       8.8 ns |                    37× faster |                    2.4× faster |            1.1× faster |
| uint32_t: Lookup hit in 100                  |            5.54 ns |             2.34 ns |          2.63 ns |       2.7 ns |                   2.1× faster |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 10 000               |            5.01 ns |             2.35 ns |          2.83 ns |      3.11 ns |                   1.6× faster |                    1.3× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 000 000            |              30 ns |             13.2 ns |          17.6 ns |      24.5 ns |                   1.2× faster |                    1.9× slower |            1.4× faster |
| uint32_t: Lookup miss in 100                 |            7.22 ns |             2.05 ns |          2.04 ns |      2.05 ns |                   3.5× faster |                           same |                   same |
| uint32_t: Lookup miss in 10 000              |            8.16 ns |             3.21 ns |          2.22 ns |      2.14 ns |                   3.8× faster |                    1.5× faster |                   same |
| uint32_t: Lookup miss in 1 000 000           |            34.8 ns |             5.03 ns |          7.24 ns |      11.4 ns |                   3.0× faster |                    2.3× slower |            1.6× faster |
| uint32_t: Lookup then compute in 100         |            16.5 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.5 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             116 ns |             40.1 ns |          38.3 ns |      69.7 ns |                   1.7× faster |                    1.7× slower |            1.8× faster |
| uint32_t: Erase + insert in 100              |            26.4 ns |               15 ns |          13.8 ns |      14.9 ns |                   1.8× faster |                           same |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            45.3 ns |             41.4 ns |          8.33 ns |      10.7 ns |                   4.2× faster |                    3.9× faster |            1.3× faster |
| uint32_t: Erase + insert in 1 000 000        |             300 ns |             75.8 ns |          44.3 ns |      52.8 ns |                   5.7× faster |                    1.4× faster |            1.2× faster |
| uint32_t: Lookup hit in 36 400, new          |            9.87 ns |             2.59 ns |          3.34 ns |      3.58 ns |                   2.8× faster |                    1.4× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            9.98 ns |             2.69 ns |          5.26 ns |      5.29 ns |                   1.9× faster |                    2.0× slower |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            35.3 ns |             14.2 ns |          18.2 ns |      26.9 ns |                   1.3× faster |                    1.9× slower |            1.5× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            34.7 ns |             14.1 ns |          19.6 ns |      27.1 ns |                   1.3× faster |                    1.9× slower |            1.4× faster |
| uint32_t: Lookup miss in 36 400, new         |            13.7 ns |             2.69 ns |          2.67 ns |      2.69 ns |                   5.1× faster |                           same |                   same |
| uint32_t: Lookup miss in 36 400, churned     |              14 ns |             5.36 ns |          4.76 ns |      5.19 ns |                   2.7× faster |                           same |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            42.1 ns |             5.94 ns |          7.52 ns |      13.2 ns |                   3.2× faster |                    2.2× slower |            1.8× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            40.6 ns |             8.35 ns |           9.4 ns |      13.7 ns |                   3.0× faster |                    1.6× slower |            1.5× faster |
| uint32_t: Iterate 100                        |            1.07 ns |             0.78 ns |          2.24 ns |      0.41 ns |                   2.6× faster |                    1.9× faster |            5.4× slower |
| uint32_t: Iterate 10 000                     |            3.07 ns |             0.95 ns |          2.57 ns |      0.44 ns |                   7.0× faster |                    2.2× faster |            5.9× slower |
| uint32_t: Iterate 1 000 000                  |            71.8 ns |             5.25 ns |          2.43 ns |      0.42 ns |                   172× faster |                     13× faster |            5.8× slower |
| std::string: Build 100                       |            70.8 ns |             48.1 ns |                  |      44.3 ns |                   1.6× faster |                    1.1× faster |                        |
| std::string: Build 10 000                    |            99.4 ns |             75.6 ns |                  |      58.4 ns |                   1.7× faster |                    1.3× faster |                        |
| std::string: Build 1 000 000                 |             604 ns |              259 ns |                  |       119 ns |                   5.1× faster |                    2.2× faster |                        |
| std::string: Lookup hit in 100               |            16.6 ns |               11 ns |                  |      15.4 ns |                   1.1× faster |                    1.4× slower |                        |
| std::string: Lookup hit in 10 000            |            28.5 ns |             13.7 ns |                  |      22.6 ns |                   1.3× faster |                    1.7× slower |                        |
| std::string: Lookup hit in 1 000 000         |             229 ns |              153 ns |                  |       213 ns |                   1.1× faster |                    1.4× slower |                        |
| std::string: Lookup miss in 100              |            13.3 ns |              4.8 ns |                  |       8.7 ns |                   1.5× faster |                    1.8× slower |                        |
| std::string: Lookup miss in 10 000           |            27.2 ns |             7.07 ns |                  |      13.8 ns |                   2.0× faster |                    1.9× slower |                        |
| std::string: Lookup miss in 1 000 000        |             195 ns |             55.7 ns |                  |      91.3 ns |                   2.1× faster |                    1.6× slower |                        |
| std::string: Erase + insert in 100 000       |             386 ns |              233 ns |                  |      60.5 ns |                   6.4× faster |                    3.9× faster |                        |
| Complex values: Build 100 000                |             505 ns |              213 ns |           205 ns |       137 ns |                   3.7× faster |                    1.6× faster |            1.5× slower |
| Complex values: Erase + insert in 100 000    |             448 ns |              172 ns |           140 ns |      78.8 ns |                   5.7× faster |                    2.2× faster |            1.8× slower |
| uint32_t set: Insert 1 000, erase half       |            31.5 ns |               17 ns |          12.5 ns |      13.1 ns |                   2.4× faster |                    1.3× faster |            1.1× faster |
| uint32_t set: Insert 100 000, erase half     |            67.3 ns |             16.5 ns |          14.1 ns |      11.7 ns |                   5.8× faster |                    1.4× faster |            1.2× slower |

</details>

<details><summary>SmallHashMap (time per map), GCC 15 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.24 µs |              631 ns |           452 ns |       471 ns |                                   328 ns |                        3.8× faster |
| uint32_t: 90 % small |             535 ns |              303 ns |           241 ns |       261 ns |                                   130 ns |                        4.1× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            85.1 ns |             17.6 ns |          13.7 ns |      19.4 ns |                   4.4× faster |                    1.1× slower |            1.4× faster |
| uint32_t: Build 10 000                       |            88.6 ns |             13.5 ns |          23.5 ns |      17.3 ns |                   5.1× faster |                    1.3× slower |            1.4× slower |
| uint32_t: Build 1 000 000                    |             272 ns |             31.2 ns |          34.7 ns |      30.2 ns |                   9.0× faster |                           same |            1.1× slower |
| uint32_t: Build 100 from a vector            |            77.2 ns |             8.43 ns |           8.3 ns |      7.91 ns |                   9.8× faster |                    1.1× faster |                   same |
| uint32_t: Build 10 000 from a vector         |            87.2 ns |             7.18 ns |           8.2 ns |      6.87 ns |                    13× faster |                           same |            1.2× slower |
| uint32_t: Build 1 000 000 from a vector      |             248 ns |             35.4 ns |          12.9 ns |      10.9 ns |                    23× faster |                    3.2× faster |            1.2× slower |
| uint32_t: Build 100 from a FlatHashMap       |            69.6 ns |             21.4 ns |          11.1 ns |      10.2 ns |                   6.8× faster |                    2.1× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |              91 ns |             19.4 ns |            12 ns |      10.8 ns |                   8.5× faster |                    1.8× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             256 ns |             39.6 ns |          20.6 ns |      15.6 ns |                    16× faster |                    2.5× faster |            1.3× slower |
| uint32_t: Lookup hit in 100                  |            2.39 ns |             2.77 ns |           5.3 ns |      4.86 ns |                   2.0× slower |                    1.8× slower |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |             8.1 ns |             3.03 ns |          5.83 ns |      5.74 ns |                   1.4× faster |                    1.9× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            44.5 ns |             14.2 ns |          21.4 ns |      32.3 ns |                   1.4× faster |                    2.3× slower |            1.5× faster |
| uint32_t: Lookup miss in 100                 |            1.85 ns |             2.76 ns |          4.89 ns |      4.93 ns |                   2.7× slower |                    1.8× slower |                   same |
| uint32_t: Lookup miss in 10 000              |            8.09 ns |             3.47 ns |          4.91 ns |      5.06 ns |                   1.6× faster |                    1.5× slower |                   same |
| uint32_t: Lookup miss in 1 000 000           |            37.2 ns |             8.44 ns |          9.74 ns |      14.2 ns |                   2.6× faster |                    1.7× slower |            1.5× faster |
| uint32_t: Lookup then compute in 100         |            20.5 ns |             20.6 ns |          20.8 ns |      20.8 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            26.6 ns |             20.7 ns |          21.5 ns |      22.1 ns |                   1.2× faster |                    1.1× slower |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            98.6 ns |             41.6 ns |          40.5 ns |      62.7 ns |                   1.6× faster |                    1.5× slower |            1.5× faster |
| uint32_t: Erase + insert in 100              |            71.1 ns |             18.2 ns |          17.2 ns |      17.6 ns |                   4.1× faster |                           same |                   same |
| uint32_t: Erase + insert in 10 000           |            91.3 ns |             43.9 ns |          17.8 ns |      17.3 ns |                   5.3× faster |                    2.5× faster |                   same |
| uint32_t: Erase + insert in 1 000 000        |             279 ns |             78.7 ns |          58.3 ns |      48.1 ns |                   5.8× faster |                    1.6× faster |            1.2× slower |
| uint32_t: Lookup hit in 36 400, new          |            9.96 ns |             3.71 ns |          7.69 ns |      8.56 ns |                   1.2× faster |                    2.3× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            10.2 ns |              3.8 ns |          9.51 ns |      10.5 ns |                          same |                    2.8× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            39.4 ns |             14.1 ns |          21.8 ns |        34 ns |                   1.2× faster |                    2.4× slower |            1.6× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            39.3 ns |             13.9 ns |          24.8 ns |      35.7 ns |                   1.1× faster |                    2.6× slower |            1.4× faster |
| uint32_t: Lookup miss in 36 400, new         |            10.3 ns |             3.85 ns |          5.78 ns |      6.23 ns |                   1.7× faster |                    1.6× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            10.4 ns |             9.21 ns |          8.37 ns |      9.31 ns |                   1.1× faster |                           same |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            29.9 ns |             8.98 ns |          10.4 ns |      14.8 ns |                   2.0× faster |                    1.6× slower |            1.4× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            29.7 ns |             13.8 ns |          13.4 ns |      18.4 ns |                   1.6× faster |                    1.3× slower |            1.4× faster |
| uint32_t: Iterate 100                        |            1.09 ns |             0.68 ns |          1.71 ns |      0.57 ns |                   1.9× faster |                    1.2× faster |            3.0× slower |
| uint32_t: Iterate 10 000                     |            4.39 ns |             3.44 ns |          2.38 ns |      0.51 ns |                   8.6× faster |                    6.7× faster |            4.7× slower |
| uint32_t: Iterate 1 000 000                  |              38 ns |             6.54 ns |          2.28 ns |      0.56 ns |                    68× faster |                     12× faster |            4.1× slower |
| std::string: Build 100                       |             198 ns |              115 ns |                  |       133 ns |                   1.5× faster |                    1.2× slower |                        |
| std::string: Build 10 000                    |             314 ns |              115 ns |                  |       165 ns |                   1.9× faster |                    1.4× slower |                        |
| std::string: Build 1 000 000                 |             594 ns |              414 ns |                  |       208 ns |                   2.9× faster |                    2.0× faster |                        |
| std::string: Lookup hit in 100               |            27.5 ns |             17.8 ns |                  |      33.1 ns |                   1.2× slower |                    1.9× slower |                        |
| std::string: Lookup hit in 10 000            |            57.1 ns |             30.1 ns |                  |      52.6 ns |                   1.1× faster |                    1.7× slower |                        |
| std::string: Lookup hit in 1 000 000         |             283 ns |              157 ns |                  |       260 ns |                   1.1× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 100              |            16.8 ns |             7.75 ns |                  |      22.7 ns |                   1.3× slower |                    2.9× slower |                        |
| std::string: Lookup miss in 10 000           |            41.9 ns |             15.6 ns |                  |        33 ns |                   1.3× faster |                    2.1× slower |                        |
| std::string: Lookup miss in 1 000 000        |             163 ns |             68.6 ns |                  |       111 ns |                   1.5× faster |                    1.6× slower |                        |
| std::string: Erase + insert in 100 000       |             339 ns |              306 ns |                  |       189 ns |                   1.8× faster |                    1.6× faster |                        |
| Complex values: Build 100 000                |            2.43 µs |             2.34 µs |          2.36 µs |      2.21 µs |                   1.1× faster |                    1.1× faster |            1.1× slower |
| Complex values: Erase + insert in 100 000    |             338 ns |              277 ns |           250 ns |       220 ns |                   1.5× faster |                    1.3× faster |            1.1× slower |
| uint32_t set: Insert 1 000, erase half       |            68.7 ns |             17.2 ns |            19 ns |      18.7 ns |                   3.7× faster |                    1.1× slower |                   same |
| uint32_t set: Insert 100 000, erase half     |             113 ns |             18.6 ns |          31.5 ns |      25.2 ns |                   4.5× faster |                    1.4× slower |            1.3× slower |

</details>

<details><summary>SmallHashMap (time per map), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.84 µs |              854 ns |           665 ns |       775 ns |                                   495 ns |                        3.7× faster |
| uint32_t: 90 % small |            1.04 µs |              486 ns |           347 ns |       546 ns |                                   183 ns |                        5.7× faster |

</details>

<details><summary>Hash maps (time per operation or element), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |              93 ns |               27 ns |          15.7 ns |      21.5 ns |                   4.3× faster |                    1.3× faster |            1.4× faster |
| uint32_t: Build 10 000                       |             105 ns |             23.2 ns |          27.3 ns |      28.3 ns |                   3.7× faster |                    1.2× slower |                   same |
| uint32_t: Build 1 000 000                    |             322 ns |             49.8 ns |          39.2 ns |      37.4 ns |                   8.6× faster |                    1.3× faster |                   same |
| uint32_t: Build 100 from a vector            |            86.5 ns |               17 ns |          9.14 ns |      9.56 ns |                   9.1× faster |                    1.8× faster |                   same |
| uint32_t: Build 10 000 from a vector         |            87.4 ns |             15.4 ns |          8.86 ns |      8.58 ns |                    10× faster |                    1.8× faster |                   same |
| uint32_t: Build 1 000 000 from a vector      |             266 ns |             67.6 ns |          14.6 ns |        13 ns |                    21× faster |                    5.2× faster |            1.1× slower |
| uint32_t: Build 100 from a FlatHashMap       |            79.6 ns |             28.8 ns |          17.2 ns |      17.2 ns |                   4.6× faster |                    1.7× faster |                   same |
| uint32_t: Build 10 000 from a FlatHashMap    |              94 ns |             26.8 ns |          18.2 ns |      17.4 ns |                   5.4× faster |                    1.5× faster |                   same |
| uint32_t: Build 1 000 000 from a FlatHashMap |             282 ns |             57.8 ns |          21.6 ns |      17.3 ns |                    16× faster |                    3.3× faster |            1.2× slower |
| uint32_t: Lookup hit in 100                  |             3.2 ns |              6.2 ns |          6.44 ns |      5.69 ns |                   1.8× slower |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            10.7 ns |             6.17 ns |          7.19 ns |      6.79 ns |                   1.6× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup hit in 1 000 000            |              51 ns |             30.3 ns |          28.5 ns |      41.5 ns |                   1.2× faster |                    1.4× slower |            1.5× faster |
| uint32_t: Lookup miss in 100                 |            2.43 ns |             6.02 ns |          6.02 ns |      5.85 ns |                   2.4× slower |                           same |                   same |
| uint32_t: Lookup miss in 10 000              |            11.4 ns |             6.57 ns |          6.19 ns |      6.41 ns |                   1.8× faster |                           same |                   same |
| uint32_t: Lookup miss in 1 000 000           |            42.1 ns |             14.3 ns |          12.9 ns |      20.7 ns |                   2.0× faster |                    1.4× slower |            1.6× faster |
| uint32_t: Lookup then compute in 100         |            21.3 ns |             22.5 ns |          23.6 ns |      23.9 ns |                   1.1× slower |                    1.1× slower |                   same |
| uint32_t: Lookup then compute in 10 000      |            35.2 ns |             23.6 ns |            27 ns |        28 ns |                   1.3× faster |                    1.2× slower |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             135 ns |               55 ns |          55.9 ns |        89 ns |                   1.5× faster |                    1.6× slower |            1.6× faster |
| uint32_t: Erase + insert in 100              |            75.1 ns |             30.7 ns |          18.1 ns |      20.3 ns |                   3.7× faster |                    1.5× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            94.3 ns |             49.6 ns |          18.3 ns |      20.8 ns |                   4.5× faster |                    2.4× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             300 ns |              101 ns |          69.6 ns |      66.3 ns |                   4.5× faster |                    1.5× faster |            1.1× slower |
| uint32_t: Lookup hit in 36 400, new          |              12 ns |             7.83 ns |          9.55 ns |      10.6 ns |                   1.1× faster |                    1.3× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            12.3 ns |             7.98 ns |          11.8 ns |      13.2 ns |                   1.1× slower |                    1.7× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            47.7 ns |             30.6 ns |            29 ns |      40.3 ns |                   1.2× faster |                    1.3× slower |            1.4× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            48.4 ns |             32.1 ns |          32.9 ns |      45.4 ns |                   1.1× faster |                    1.4× slower |            1.4× faster |
| uint32_t: Lookup miss in 36 400, new         |            11.6 ns |              6.9 ns |          7.62 ns |      8.31 ns |                   1.4× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            11.7 ns |             12.3 ns |          10.9 ns |        12 ns |                          same |                           same |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            34.2 ns |             14.6 ns |          14.1 ns |      21.6 ns |                   1.6× faster |                    1.5× slower |            1.5× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            34.7 ns |             22.6 ns |          18.5 ns |      26.6 ns |                   1.3× faster |                    1.2× slower |            1.4× faster |
| uint32_t: Iterate 100                        |            1.12 ns |              0.9 ns |          2.19 ns |      0.65 ns |                   1.7× faster |                    1.4× faster |            3.4× slower |
| uint32_t: Iterate 10 000                     |            4.59 ns |             4.22 ns |          2.83 ns |      0.53 ns |                   8.7× faster |                    8.0× faster |            5.4× slower |
| uint32_t: Iterate 1 000 000                  |              42 ns |             7.21 ns |          2.36 ns |      0.62 ns |                    68× faster |                     12× faster |            3.8× slower |
| std::string: Build 100                       |             207 ns |              136 ns |                  |       152 ns |                   1.4× faster |                    1.1× slower |                        |
| std::string: Build 10 000                    |             323 ns |              154 ns |                  |       192 ns |                   1.7× faster |                    1.2× slower |                        |
| std::string: Build 1 000 000                 |             669 ns |              460 ns |                  |       232 ns |                   2.9× faster |                    2.0× faster |                        |
| std::string: Lookup hit in 100               |            34.9 ns |             21.6 ns |                  |      36.9 ns |                   1.1× slower |                    1.7× slower |                        |
| std::string: Lookup hit in 10 000            |            69.5 ns |             48.3 ns |                  |      60.3 ns |                   1.2× faster |                    1.2× slower |                        |
| std::string: Lookup hit in 1 000 000         |             321 ns |              204 ns |                  |       279 ns |                   1.2× faster |                    1.4× slower |                        |
| std::string: Lookup miss in 100              |            23.7 ns |             11.8 ns |                  |      27.5 ns |                   1.2× slower |                    2.3× slower |                        |
| std::string: Lookup miss in 10 000           |            50.8 ns |             20.9 ns |                  |      37.9 ns |                   1.3× faster |                    1.8× slower |                        |
| std::string: Lookup miss in 1 000 000        |             197 ns |             96.8 ns |                  |       122 ns |                   1.6× faster |                    1.3× slower |                        |
| std::string: Erase + insert in 100 000       |             405 ns |              360 ns |                  |       208 ns |                   2.0× faster |                    1.7× faster |                        |
| Complex values: Build 100 000                |             2.6 µs |              2.6 µs |          2.61 µs |      2.51 µs |                          same |                           same |                   same |
| Complex values: Erase + insert in 100 000    |             419 ns |              305 ns |           297 ns |       252 ns |                   1.7× faster |                    1.2× faster |            1.2× slower |
| uint32_t set: Insert 1 000, erase half       |            73.5 ns |             27.4 ns |          21.4 ns |      20.8 ns |                   3.5× faster |                    1.3× faster |                   same |
| uint32_t set: Insert 100 000, erase half     |             122 ns |             30.4 ns |          35.3 ns |      31.6 ns |                   3.9× faster |                           same |            1.1× slower |

</details>

<details><summary>SmallHashMap (time per map), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            2.63 µs |              1.2 µs |           834 ns |       1.1 µs |                                   706 ns |                        3.7× faster |
| uint32_t: 90 % small |            1.14 µs |              679 ns |           440 ns |       583 ns |                                   248 ns |                        4.6× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 21 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            31.3 ns |             9.94 ns |          8.29 ns |      8.24 ns |                   3.8× faster |                    1.2× faster |                   same |
| uint32_t: Build 10 000                       |            54.2 ns |             14.3 ns |            22 ns |      16.9 ns |                   3.2× faster |                    1.2× slower |            1.3× slower |
| uint32_t: Build 1 000 000                    |             129 ns |             15.3 ns |          15.6 ns |      20.5 ns |                   6.3× faster |                    1.3× slower |            1.3× faster |
| uint32_t: Build 100 from a vector            |            31.2 ns |             7.21 ns |          4.48 ns |      3.78 ns |                   8.3× faster |                    1.9× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            54.9 ns |             8.69 ns |          4.61 ns |       6.9 ns |                   7.9× faster |                    1.3× faster |            1.5× faster |
| uint32_t: Build 1 000 000 from a vector      |             143 ns |             14.1 ns |          6.64 ns |      9.97 ns |                    14× faster |                    1.4× faster |            1.5× faster |
| uint32_t: Build 100 from a FlatHashMap       |            33.9 ns |               11 ns |          6.57 ns |      5.51 ns |                   6.2× faster |                    2.0× faster |            1.2× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            59.2 ns |             13.6 ns |           7.3 ns |      6.52 ns |                   9.1× faster |                    2.1× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             160 ns |             18.5 ns |          10.4 ns |      9.07 ns |                    18× faster |                    2.0× faster |            1.1× slower |
| uint32_t: Lookup hit in 100                  |            2.53 ns |             1.97 ns |          2.46 ns |      2.26 ns |                   1.1× faster |                    1.2× slower |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            6.53 ns |             2.13 ns |          3.01 ns |      2.97 ns |                   2.2× faster |                    1.4× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            19.7 ns |             5.53 ns |           8.9 ns |      9.68 ns |                   2.0× faster |                    1.8× slower |            1.1× faster |
| uint32_t: Lookup miss in 100                 |            3.16 ns |             1.99 ns |          2.04 ns |      1.99 ns |                   1.6× faster |                           same |                   same |
| uint32_t: Lookup miss in 10 000              |            12.7 ns |             2.16 ns |          2.22 ns |      2.46 ns |                   5.2× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 1 000 000           |            23.7 ns |             4.81 ns |          6.16 ns |       5.6 ns |                   4.2× faster |                    1.2× slower |            1.1× slower |
| uint32_t: Lookup then compute in 100         |            22.1 ns |               22 ns |          21.9 ns |      22.4 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            22.4 ns |             22.2 ns |          22.2 ns |      21.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |              61 ns |             27.2 ns |          26.2 ns |        36 ns |                   1.7× faster |                    1.3× slower |            1.4× faster |
| uint32_t: Erase + insert in 100              |            16.2 ns |               14 ns |          9.49 ns |      10.1 ns |                   1.6× faster |                    1.4× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            49.8 ns |             40.2 ns |          9.12 ns |      9.37 ns |                   5.3× faster |                    4.3× faster |                   same |
| uint32_t: Erase + insert in 1 000 000        |            90.2 ns |             40.9 ns |          24.2 ns |      23.4 ns |                   3.9× faster |                    1.7× faster |                   same |
| uint32_t: Lookup hit in 36 400, new          |            10.4 ns |             2.37 ns |          3.45 ns |      2.99 ns |                   3.5× faster |                    1.3× slower |            1.2× slower |
| uint32_t: Lookup hit in 36 400, churned      |            10.5 ns |             2.43 ns |          5.21 ns |      4.83 ns |                   2.2× faster |                    2.0× slower |            1.1× slower |
| uint32_t: Lookup hit in 1 165 000, new       |            19.6 ns |             5.88 ns |          8.63 ns |      9.56 ns |                   2.1× faster |                    1.6× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            19.8 ns |             5.89 ns |          11.2 ns |      11.9 ns |                   1.7× faster |                    2.0× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, new         |            14.9 ns |             3.06 ns |          2.92 ns |      3.21 ns |                   4.6× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            15.4 ns |             8.75 ns |          5.48 ns |      5.95 ns |                   2.6× faster |                    1.5× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            26.4 ns |             5.28 ns |          6.65 ns |       6.3 ns |                   4.2× faster |                    1.2× slower |            1.1× slower |
| uint32_t: Lookup miss in 1 165 000, churned  |              26 ns |             11.6 ns |          9.49 ns |      10.1 ns |                   2.6× faster |                    1.2× faster |            1.1× faster |
| uint32_t: Iterate 100                        |            1.01 ns |             0.57 ns |          1.61 ns |      0.38 ns |                   2.7× faster |                    1.5× faster |            4.3× slower |
| uint32_t: Iterate 10 000                     |            4.03 ns |             1.01 ns |           1.8 ns |      0.37 ns |                    11× faster |                    2.7× faster |            4.9× slower |
| uint32_t: Iterate 1 000 000                  |              23 ns |             7.08 ns |           2.1 ns |      0.39 ns |                    59× faster |                     18× faster |            5.4× slower |
| std::string: Build 100                       |            66.2 ns |             50.9 ns |                  |      39.9 ns |                   1.7× faster |                    1.3× faster |                        |
| std::string: Build 10 000                    |             109 ns |             58.9 ns |                  |      84.6 ns |                   1.3× faster |                    1.4× slower |                        |
| std::string: Build 1 000 000                 |             334 ns |              215 ns |                  |      94.1 ns |                   3.5× faster |                    2.3× faster |                        |
| std::string: Lookup hit in 100               |              13 ns |             6.79 ns |                  |      13.1 ns |                          same |                    1.9× slower |                        |
| std::string: Lookup hit in 10 000            |            35.7 ns |             13.5 ns |                  |      22.9 ns |                   1.6× faster |                    1.7× slower |                        |
| std::string: Lookup hit in 1 000 000         |             163 ns |             90.2 ns |                  |       141 ns |                   1.2× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 100              |            10.3 ns |             5.21 ns |                  |      7.97 ns |                   1.3× faster |                    1.5× slower |                        |
| std::string: Lookup miss in 10 000           |            37.7 ns |              8.9 ns |                  |      15.2 ns |                   2.5× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 1 000 000        |             138 ns |             30.5 ns |                  |      32.7 ns |                   4.2× faster |                    1.1× slower |                        |
| std::string: Erase + insert in 100 000       |             151 ns |              131 ns |                  |      65.1 ns |                   2.3× faster |                    2.0× faster |                        |
| Complex values: Build 100 000                |             426 ns |              244 ns |           267 ns |       207 ns |                   2.1× faster |                    1.2× faster |            1.3× slower |
| Complex values: Erase + insert in 100 000    |             175 ns |              102 ns |          58.8 ns |      46.9 ns |                   3.7× faster |                    2.2× faster |            1.3× slower |
| uint32_t set: Insert 1 000, erase half       |            28.6 ns |             14.1 ns |          10.7 ns |       9.6 ns |                   3.0× faster |                    1.5× faster |            1.1× slower |
| uint32_t set: Insert 100 000, erase half     |            69.2 ns |             12.9 ns |          14.2 ns |      18.2 ns |                   3.8× faster |                    1.4× slower |            1.3× faster |

</details>

<details><summary>SmallHashMap (time per map), Clang 21 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.12 µs |              538 ns |           346 ns |       317 ns |                                   236 ns |                        4.7× faster |
| uint32_t: 90 % small |             459 ns |              231 ns |           193 ns |       177 ns |                                  95.9 ns |                        4.8× faster |

</details>

<details><summary>Hash maps (time per operation or element), GCC 15 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            30.1 ns |             11.4 ns |          7.09 ns |      7.36 ns |                   4.1× faster |                    1.6× faster |                   same |
| uint32_t: Build 10 000                       |            51.7 ns |             15.8 ns |          18.8 ns |      14.9 ns |                   3.5× faster |                    1.1× faster |            1.3× slower |
| uint32_t: Build 1 000 000                    |             132 ns |             16.7 ns |          13.7 ns |        19 ns |                   6.9× faster |                    1.1× slower |            1.4× faster |
| uint32_t: Build 100 from a vector            |            29.8 ns |             7.77 ns |          3.81 ns |       3.1 ns |                   9.6× faster |                    2.5× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            51.4 ns |              8.9 ns |           4.1 ns |      5.75 ns |                   8.9× faster |                    1.5× faster |            1.4× faster |
| uint32_t: Build 1 000 000 from a vector      |             134 ns |             14.1 ns |          6.03 ns |      8.94 ns |                    15× faster |                    1.6× faster |            1.5× faster |
| uint32_t: Build 100 from a FlatHashMap       |              30 ns |             11.5 ns |          5.09 ns |      4.55 ns |                   6.6× faster |                    2.5× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            54.1 ns |             13.7 ns |           5.6 ns |      5.86 ns |                   9.2× faster |                    2.3× faster |                   same |
| uint32_t: Build 1 000 000 from a FlatHashMap |             135 ns |             19.7 ns |          8.94 ns |      7.79 ns |                    17× faster |                    2.5× faster |            1.1× slower |
| uint32_t: Lookup hit in 100                  |            3.94 ns |             2.02 ns |          1.99 ns |      1.81 ns |                   2.2× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            7.11 ns |             2.29 ns |           2.5 ns |      2.41 ns |                   3.0× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            20.1 ns |             6.04 ns |          7.12 ns |      8.08 ns |                   2.5× faster |                    1.3× slower |            1.1× faster |
| uint32_t: Lookup miss in 100                 |               5 ns |             2.01 ns |          1.62 ns |      1.77 ns |                   2.8× faster |                    1.1× faster |            1.1× faster |
| uint32_t: Lookup miss in 10 000              |              10 ns |             2.91 ns |          1.81 ns |      2.45 ns |                   4.1× faster |                    1.2× faster |            1.4× faster |
| uint32_t: Lookup miss in 1 000 000           |            25.5 ns |             5.23 ns |          5.84 ns |      5.19 ns |                   4.9× faster |                           same |            1.1× slower |
| uint32_t: Lookup then compute in 100         |            22.9 ns |             24.3 ns |          24.2 ns |      23.2 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |              25 ns |             24.1 ns |          23.9 ns |      24.1 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            63.6 ns |             29.9 ns |          29.9 ns |      38.2 ns |                   1.7× faster |                    1.3× slower |            1.3× faster |
| uint32_t: Erase + insert in 100              |            25.5 ns |             14.5 ns |            10 ns |      10.7 ns |                   2.4× faster |                    1.4× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            54.9 ns |               45 ns |          9.45 ns |      10.7 ns |                   5.2× faster |                    4.2× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             103 ns |             41.9 ns |          25.5 ns |      25.8 ns |                   4.0× faster |                    1.6× faster |                   same |
| uint32_t: Lookup hit in 36 400, new          |            13.8 ns |             2.73 ns |          3.24 ns |      3.27 ns |                   4.2× faster |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 36 400, churned      |            13.8 ns |             2.69 ns |          5.29 ns |      5.25 ns |                   2.6× faster |                    1.9× slower |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            24.3 ns |             6.51 ns |             8 ns |      8.96 ns |                   2.7× faster |                    1.4× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |              24 ns |              6.5 ns |          10.6 ns |      11.6 ns |                   2.1× faster |                    1.8× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, new         |            19.7 ns |             3.32 ns |          3.04 ns |      3.28 ns |                   6.0× faster |                           same |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            20.3 ns |             10.1 ns |          6.06 ns |       6.4 ns |                   3.2× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            31.2 ns |             5.82 ns |          7.64 ns |      6.42 ns |                   4.9× faster |                    1.1× slower |            1.2× slower |
| uint32_t: Lookup miss in 1 165 000, churned  |            30.6 ns |             12.6 ns |            11 ns |      10.7 ns |                   2.9× faster |                    1.2× faster |                   same |
| uint32_t: Iterate 100                        |            1.11 ns |             0.82 ns |          1.63 ns |      0.36 ns |                   3.1× faster |                    2.3× faster |            4.5× slower |
| uint32_t: Iterate 10 000                     |            4.32 ns |             1.16 ns |          1.83 ns |      0.35 ns |                    12× faster |                    3.3× faster |            5.2× slower |
| uint32_t: Iterate 1 000 000                  |              24 ns |             7.87 ns |          1.89 ns |      0.38 ns |                    64× faster |                     21× faster |            5.0× slower |
| std::string: Build 100                       |            57.5 ns |             54.3 ns |                  |      37.1 ns |                   1.5× faster |                    1.5× faster |                        |
| std::string: Build 10 000                    |            98.7 ns |               69 ns |                  |      75.7 ns |                   1.3× faster |                    1.1× slower |                        |
| std::string: Build 1 000 000                 |             329 ns |              240 ns |                  |      83.5 ns |                   3.9× faster |                    2.9× faster |                        |
| std::string: Lookup hit in 100               |              11 ns |             7.26 ns |                  |      10.6 ns |                          same |                    1.5× slower |                        |
| std::string: Lookup hit in 10 000            |            30.9 ns |             13.6 ns |                  |      18.5 ns |                   1.7× faster |                    1.4× slower |                        |
| std::string: Lookup hit in 1 000 000         |             141 ns |             88.3 ns |                  |       115 ns |                   1.2× faster |                    1.3× slower |                        |
| std::string: Lookup miss in 100              |            9.02 ns |             4.59 ns |                  |      7.18 ns |                   1.3× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 10 000           |            35.2 ns |             9.01 ns |                  |      14.5 ns |                   2.4× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 1 000 000        |             135 ns |             35.1 ns |                  |      31.1 ns |                   4.3× faster |                    1.1× faster |                        |
| std::string: Erase + insert in 100 000       |             159 ns |              128 ns |                  |      67.9 ns |                   2.3× faster |                    1.9× faster |                        |
| Complex values: Build 100 000                |             433 ns |              277 ns |           264 ns |       206 ns |                   2.1× faster |                    1.3× faster |            1.3× slower |
| Complex values: Erase + insert in 100 000    |             180 ns |              112 ns |            62 ns |      50.7 ns |                   3.5× faster |                    2.2× faster |            1.2× slower |
| uint32_t set: Insert 1 000, erase half       |            32.1 ns |               15 ns |            11 ns |       9.9 ns |                   3.2× faster |                    1.5× faster |            1.1× slower |
| uint32_t set: Insert 100 000, erase half     |            76.4 ns |             13.6 ns |          14.5 ns |      19.2 ns |                   4.0× faster |                    1.4× slower |            1.3× faster |

</details>

<details><summary>SmallHashMap (time per map), GCC 15 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.37 µs |              615 ns |           378 ns |       400 ns |                                   293 ns |                        4.7× faster |
| uint32_t: 90 % small |             581 ns |              263 ns |           201 ns |       214 ns |                                   136 ns |                        4.3× faster |

</details>

<!-- END benchmark tables -->
