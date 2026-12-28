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

The [tables](#numbers) of MSVC 19.51 and of Clang 23 for Windows (`clang++` with the standard library of MSVC) come from an Intel Core i7-6700 under Windows 10, measured on 27 December 2026 with the version of amc of that day, without pinning: compare them with each other rather than with the other results. On this Skylake, the microcode fix of the JCC erratum makes times depend on the placement of the code (up to 48 % for `Iterate<AMCInt>` with MSVC, 21 to 34 % for `Equal<AMCFlatInt>` and `EraseRange<AMCInt>` with Clang), which `/QIntel-jcc-erratum` and `-mbranches-within-32B-boundaries` (Clang) remove. The small sets are noisy: between two runs, on 8 and 12 December, the times of the standard ones differ by 5 % with Clang and 12 % with MSVC (medians), and by up to 3.3 times.

There, the lookups of integers in the amc maps are 1.03 to 2.05 times slower than the ones of `absl::flat_hash_map` with Clang, and from 1.4 times slower to 1.15 times faster with MSVC (from 1.3 times slower to 1.5 times faster on Zen 5). In a map of 100 integers, they are 1.7 to 2.3 times slower than the ones of `std::unordered_map`. Part of it comes from `std::hash` of the standard library of MSVC, FNV-1a over the bytes of the integer, which the amc maps use and `absl::flat_hash_map` does not: on Zen 5, FNV-1a makes the lookups in an `amc::HashMap` of 100 integers twice as slow. After churn, their misses slow down less than the ones of Abseil (1.25 to 1.55 times as long as in a new map, against 1.55 to 2.4 times): those of `amc::FlatHashMap` then take 0.8 to 0.97 times as long as the ones of Abseil, those of `amc::HashMap` 0.95 to 1.31 times.

The tables of GCC 15 and Clang 21 come from virtual machines, whose hash map results are described in [Intel Xeon](#intel-xeon) and [aarch64](#aarch64), and the ones of Apple Clang 21 from an Apple M5 Pro (see [aarch64](#aarch64)).

## Vectors

![amc::vector vs std::vector](bench_vectors.svg)

The gains come from trivially relocatable types, whose elements are shifted with one `memmove` instead of one move per element. `std::vector` already does this for trivially copyable types like `uint32_t`. Other types get the same algorithms as with `std::vector`.

`amc::vector` doubles its capacity up to 4 KiB, then grows it by 1.5 to save memory, like the MSVC standard library. Beyond 1 KiB, trivially relocatable types grow with `realloc`, which can extend a block without copying it: growing a `uint32_t` vector to 1 million elements is 2.5 times faster than with `std::vector`. For the other types, the smaller factor costs time in large vectors.

For the complex types, inserting at the end and erasing at the front is slower than with `std::vector`, an effect of glibc: each iteration allocates and frees about 2 400 element buffers, and the temporary copy which libstdc++ makes before inserting happens to keep glibc from returning the top of the heap to the system (`M_TRIM_THRESHOLD`). `amc::vector` takes about 34 page faults per iteration, `std::vector` about 1. With the trimming disabled (`GLIBC_TUNABLES=glibc.malloc.trim_threshold=1073741824`), `amc::vector` is 1.2 times faster for the trivially relocatable type, and as fast for the other one.

## SmallVector

![amc::SmallVector vs std::vector](bench_smallvector.svg)

`amc::SmallVector<T, N>` stores up to `N` elements in the object itself, without allocating. Here, vectors are filled by `emplace_back`, read and destroyed: a given share of them stays within the inline capacity of 16 elements, the others grow to 17 to 64 elements, on the heap. The more vectors stay small, the bigger the gain: up to 3.65 to 4.15 times for `uint32_t`, and 1.35 to 1.6 times for the complex types. When all of them outgrow the inline storage, `SmallVector` is still 1.05 to 1.2 times faster than `std::vector` for the complex types.

`amc::vector` is 1.09 to 1.55 times faster than `std::vector` here, 1.01 to 1.12 times for the complex type which is not trivially relocatable.

## FlatSet

![amc::FlatSet and the hash sets vs std::set and std::unordered_set](bench_sets.svg)

`amc::FlatSet` is a sorted vector: an insertion or an erasure shifts the following elements. This is fast for small sets of trivially relocatable types, but its cost grows with the size: erasing all the elements of a `uint32_t` set in random order is competitive with `std::set` up to 10 000 elements, and 4.4 times slower with 100 000. For types which are not trivially relocatable, `std::set` inserts and erases faster.

When the order does not matter, `amc::HashSet` and `amc::FlatHashSet` (see [Hash maps](#hash-maps)) insert 200 values 2.4 to 2.65 times faster than `amc::FlatSet`, and `amc::HashSet` erases all the elements 2.3 to 147 times faster (100 to 100 000 elements), `amc::FlatHashSet` 1.25 to 1.85 times faster still.

![uint32_t set lookups by number of elements](bench_set_lookups.svg)

Lookup time mostly depends on where the set fits in the cache hierarchy: per element, `amc::FlatSet<uint32_t>` takes 4 bytes, `std::set` and `std::unordered_set` 40 to 50 bytes. The values are pseudo random (consecutive integers never collide with the identity hash of libstdc++). **Independent** lookups measure a throughput, as the CPU overlaps their cache misses; in **chained** lookups, each value depends on the previous result, which gives the latency of one lookup.

- With 1 000 000 elements, `amc::FlatSet` (4 MB) still fits in the L3 cache, the node based sets (40 to 50 MB) do not: its lookup latency is 6 times lower than the one of `std::unordered_set`.
- The hash sets are 1.8 to 5.6 times faster than `amc::FlatSet` for independent lookups, and up to 2.3 times faster for chained ones, up to 1 000 000 elements. Beyond the L3 cache (10 000 000 elements), a chained lookup of `amc::HashSet` waits for two cache misses (index, then element) and takes 1.35 times as long as one of `amc::FlatSet`, while `amc::FlatHashSet`, whose elements are in its index, is 1.2 to 1.3 times faster than `amc::FlatSet`.
- For scalar types ordered by `std::less` or `std::greater`, the binary search of `amc::FlatSet` is branchless: a conditional move, never mispredicted, selects the next half, and beyond the L1 cache each step prefetches the 4 elements which the next two steps may compare. With costlier comparisons (strings, comparators dereferencing pointers), it keeps `std::lower_bound`.
- GCC compiles the tree search of `std::set` with branches, Clang with conditional moves: with GCC, mispredictions serialize the independent lookups of `std::set`, barely faster than chained ones.

## SmallSet

![amc::SmallSet vs std::set](bench_smallset.svg)

`amc::SmallSet<T, N>` keeps up to `N` elements unsorted in an inline vector: an insertion is a linear search and a `push_back`, without allocation. Beyond `N`, it moves them to its set type, `std::set` by default. The charts compare `N = 16` to the other sets, among them `amc::FlatHashSet` (not for strings, which are not trivially relocatable with libstdc++) and `amc::SmallHashSet<T, 16>`, which searches up to 16 elements inline like `SmallSet`, then indexes them like a `HashSet`.

For `uint32_t`:

- **Mostly small sets**: filling a `SmallSet` of up to 16 elements costs 1.5 to 2.8 ns per element, 3.3 to 10 times less than `std::set`, `amc::FlatSet` and `amc::HashSet`. With 10 % of large sets though, the default `SmallSet<T, 16>`, which then allocates a `std::set` node per element, is already 2.1 to 2.4 times slower than a `SmallSet` whose set type is an `amc::FlatSet`.
- **`SmallSet<T, N, std::less<T>, amc::allocator<T>, amc::FlatSet<T>>`** is the fastest from 99 % (GCC) or 100 % (Clang) of small sets: 6.6 to 8.4 times faster than `std::set` when all the sets are small, 2.9 to 3.5 times when all are large.
- **`amc::SmallHashSet<T, 16>`** is the fastest below this share: 1.5 to 2.55 times faster than a `SmallSet` with an `amc::FlatSet` up to 90 % of small sets, and 1.14 to 1.7 times faster than `amc::HashSet`. When all the sets are small, it is as fast as `SmallSet` with Clang, 1.17 times slower with GCC.
- **`amc::HashSet`** is 2.2 times faster than a `SmallSet` with an `amc::FlatSet` when all the sets are large, and 2.5 to 3.9 times faster than `std::unordered_set`. `amc::FlatHashSet` is within 1.2 times of it.
- **Lookups**: up to 16 elements, `amc::SmallHashSet` compares the keys without branches, 1.5 to 4.45 times faster than the linear search of `SmallSet`. With GCC, the one of `SmallSet` is up to 1.9 times faster than `std::set` and 1.05 to 1.35 times faster than `amc::HashSet` and `amc::FlatHashSet`, but the branchless binary search of `amc::FlatSet` is 1.5 to 2.5 times faster from 4 elements. With Clang, these three are within 1.5 times of each other.

For short `std::string`:

- From C++20, the linear search compares the key once per element, with `operator<=>`, instead of twice with the comparator (conditions in [SmallSet](containers.md#smallset)): in C++17, lookups are about twice as slow with Clang 23.
- Filling a `SmallSet` of up to 16 strings costs 2.8 to 3.55 times less per element than a `std::set`, and its lookups are up to 1.6 times faster (3 % slower at 2 elements with GCC). It is faster than `std::set` from 50 % of small sets, and 2.2 to 2.55 times faster when all are small (then also 1.7 times faster than `std::unordered_set`). Strings are not trivially relocatable, though: a large `SmallSet` with an `amc::FlatSet` fills 1.7 to 2.1 times slower than with a `std::set` at 256 elements, and 10.5 to 16.5 times at 4096.
- **`amc::HashSet<std::string>`** is the fastest whatever the share of small sets: 1.25 to 1.35 times faster than `SmallSet` when all the sets are small, 5.1 to 5.2 times when all are large, 2.1 to 2.4 times faster than `std::unordered_set` and 1.08 to 1.4 times faster than `amc::SmallHashSet`. Its lookups take 12 to 15 ns at any size, against 9 to 22 ns for the linear searches of `SmallSet` and `SmallHashSet` up to 16 elements, but its fills cost 1.04 to 3.7 times as much per element there.

![Sets by number of elements](bench_smallset_sizes.svg)

In short, for integers, enumerations, pointers or small trivially relocatable types, choose `amc::SmallHashSet<T, N>` when the sets need no ordered iteration, and a `SmallSet` with an `amc::FlatSet` when nearly all of them are small (99 to 100 % here). Like for `SmallVector`, choose `N` to cover most of them. For strings, choose `amc::HashSet`, or the default `SmallSet` for ordered sets which are mostly small. Keep `std::set` for ordered sets of strings which are mostly large, and for other types with costly comparisons.

## Hash maps

![amc::HashMap and FlatHashMap vs std::unordered_map and absl::flat_hash_map](bench_hashmaps.svg)

[benchmark/hashmaps_benchmark.cpp](../benchmark/hashmaps_benchmark.cpp) compares `amc::HashMap` and `amc::FlatHashMap` with `std::unordered_map` and [`absl::flat_hash_map`](https://abseil.io/docs/cpp/guides/container) ("Abseil" below), the Swiss table of [Abseil](https://github.com/abseil/abseil-cpp) 20260817, each with its default hash function: `std::hash` for `std::unordered_map` and the amc maps (the identity for integers in libstdc++, which the amc maps mix), `absl::Hash` for Abseil. Abseil keeps its elements in its slots, beside one control byte per slot, and grows when 87.5 % full. `amc::FlatHashMap` only takes trivially relocatable elements (not `std::string` with libstdc++). Their design is described in [hashtables.md](hashtables.md).

The keys are pseudo random. Build inserts them one by one, without reserving. Build from a vector and Build from a FlatHashMap call the constructor from the iterators of a `std::vector` of pairs or of an `amc::FlatHashMap`. Hits and misses are independent lookups (a throughput). Lookup then compute follows each lookup, half of them hits, by 16 multiply-xorshifts of its result (about 80 cycles), like code using what it finds. The new and churned maps hold 36 400 or 1 165 000 elements, 74 % of the index of the amc maps, near their maximum load: churned ones after 20 generations of churn, each erasing the oldest key and inserting a new one as many times as the map has elements. With both compilers:

- **Large maps** (1 million `uint32_t`): `amc::HashMap` builds 13.5 to 14.5 times faster than `std::unordered_map`, and erases and inserts at constant size 15 to 16.5 times faster; against Abseil, 1.3 and 2.9 to 3.3 times faster. Its misses usually stop at the home group: 9.9 to 10.4 times faster than `std::unordered_map`, 1.04 to 1.11 times faster than Abseil. Its hits read the index, then the element: 2.4 times faster than `std::unordered_map`, but 1.1 to 1.3 times slower than Abseil. `amc::FlatHashMap` hits 1.35 to 1.55 times faster than `amc::HashMap` (1.06 times faster than Abseil with Clang, 1.4 times with GCC), but erases and inserts 1.35 to 1.4 times slower.
- **Small maps** (up to 10 000 `uint32_t`): the lookups of `amc::HashMap` are 1.3 to 1.7 times faster than the ones of `std::unordered_map` when they succeed, 1.95 to 2.05 times when they fail. Against Abseil, they take 0.83 to 1.13 times its time when they succeed, 0.79 to 1.06 times when they fail. Building 10 000 elements is 3.1 times faster than with `std::unordered_map` and 1.07 times faster than with Abseil (1.5 to 1.55 times for 100), and erasing and inserting is 4.8 to 5.5 times faster than with Abseil (1.4 to 1.65 times for 100).
- **Construction from a vector** of pairs, for which the amc maps and Abseil reserve room: it is 1.9 to 2.55 times faster than inserting one by one for `amc::HashMap`, 1.5 to 5.75 times for `amc::FlatHashMap` and 1.4 to 3.2 times for Abseil, and changes `std::unordered_map` by less than 10 %. `amc::HashMap` is then 5.5 to 6.1 times (100 elements) to 27 to 27.5 times (a million) faster than `std::unordered_map`, and from 1.2 times slower (10 000 elements) to 2.5 times faster (100) than Abseil. The elements of an `amc::FlatHashMap` come in the order of their home groups, but the salt of each table and the reserved room keep them from piling up: `amc::HashMap` builds from one within 1.42 times of its time from a vector.
- **Lookup then compute**: up to 10 000 elements, all the maps take 16 ns per lookup, the computation hiding the lookups. At a million, `amc::FlatHashMap`, which asks for the cache line of the element with the one of the fingerprints, takes 21 ns: 1.6 times less than `amc::HashMap` (index, then element), 1.35 times less than Abseil and 6.05 times less than `std::unordered_map`.
- **Churn near the maximum load**: after 20 generations, the misses of `amc::HashMap` take 1.6 to 1.75 times as long as in a new map in the L2 cache (36 400 elements), 1.65 times beyond the L3 cache (1 165 000), and slow down no more. The ones of Abseil, at 56 % load, take 3.25 to 3.75 times as long in the L2 cache, 2.1 to 2.15 times beyond the L3 cache: it marks the slots it frees as deleted, which lengthens its misses until it rehashes in place, every 45 generations here (from 1.5 to 12 ns with Clang in the L2 cache). The churned misses of `amc::HashMap` are then 2.1 to 2.3 times as fast as the ones of Abseil in the L2 cache, 1.15 to 1.4 times beyond the L3 cache. Hits change less: up to 1.21 times as long for the amc maps, up to 1.02 times for Abseil.
- **Iteration**: `amc::HashMap` reads its array of elements, 0.23 to 0.25 ns per element at any size with Clang, 0.4 ns with GCC, whose loop crosses a cache line in this build (0.21 ns when it does not, with the same instructions): 1.9 to 200 times faster than `std::unordered_map` (100 to 1 million elements), and from 1.45 times slower (100 elements with GCC) to 23 times faster than Abseil. `amc::FlatHashMap` visits all the slots of its index, 2.2 to 5.7 times slower than `amc::HashMap`.
- **Strings** of 20 to 30 characters (`amc::HashMap` only): building a million is 9.4 to 9.55 times faster than with `std::unordered_map` and 4.15 to 4.25 times faster than with Abseil, which hashes the keys again when it grows (`amc::HashMap` stores the hashes). Erasing and inserting at constant size (100 000 strings) is 2.5 to 2.6 and 2.15 times faster. The lookups are 1.5 to 1.8 times slower than the ones of Abseil, because `std::hash` of libstdc++ is slower than `absl::Hash` for such strings: with a common hash function ([below](#against-other-hash-maps)), the hits are within 1.15 times of the ones of Abseil, and the misses faster.
- **Complex values**, trivially relocatable: `amc::HashMap` builds within 5 % of Abseil and 1.13 times slower than `std::unordered_map`, and erases and inserts 1.35 times faster than Abseil, 1.5 to 1.8 times faster than `std::unordered_map`.
- **Sets** of `uint32_t` (insertions, a fifth of them duplicates, then erasure of half of the values): `amc::HashSet` is 3.55 to 4.1 times faster than `std::unordered_set`, 1.35 to 1.5 times faster than `absl::flat_hash_set` with 1 000 values and 1.3 times slower with 100 000. `amc::FlatHashSet` is 1.02 to 1.1 times slower than `amc::HashSet` with 1 000 values, and 1.25 to 1.3 times faster with 100 000.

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

`amc::SmallHashMap<K, V, N>` neither hashes nor allocates up to `N` elements. For short-lived maps, filled, looked up and iterated, 90 % of them with 8 keys and the others 32, `SmallHashMap<uint32_t, uint32_t, 8>` takes 64 to 71 ns per map: 4.8 to 4.85 times less than `std::unordered_map`, 1.65 to 1.9 times less than `amc::HashMap` and `amc::FlatHashMap`, and 2.6 times less than Abseil.

### Against other hash maps

A separate program (not in this repository) compares the hash tables of this version of amc with Boost 1.92 (`boost::unordered_flat_map`, "Boost" below, and `boost::unordered_node_map`), Abseil 20260817, `ankerl::unordered_dense` 5.3.3, emhash8 1.3.0, `tsl::robin_map` 1.4.1, `ska::bytell_hash_map` (Malte Skarupke, 2018) and `std::unordered_map`:

- `uint64_t` values, and the hash function of `ankerl::unordered_dense` (wyhash), declared avalanching: Boost, `ankerl::unordered_dense` and `amc::HashMap` use its results as they are, while `amc::FlatHashMap` still salts them, with one 64-bit multiplication by an odd number drawn from its salt.
- Random `uint64_t` keys (1 000, 100 000 and 10 million elements), or strings of 20 to 30 characters (1 000, 100 000 and 1 million, without `amc::FlatHashMap`).
- The workloads above, plus Churn, which erases the oldest key and inserts a new one, and Iterate, which sums the values.
- GCC 13 and Clang 23, `-O3 -march=x86-64-v3`, Zen 5, pinned to one core, all the benchmarks in one process in a random order, median of 9 repetitions: those of half of the cells are within 6 % of each other, the builds vary the most.

Geometric mean of the time divided by the one of the fastest map, for each workload, key type and size, with GCC 13 (lower is better; `amc::FlatHashMap` over the `uint64_t` keys only):

| Map                         | All  | `uint64_t` | Strings | All but Iterate | Build | Build from a vector | FindHit | FindMiss | Lookup then compute | Churn | Iterate |
| --------------------------- | ---: | ---------: | ------: | --------------: | ----: | ------------------: | ------: | -------: | ------------------: | ----: | ------: |
| `amc::HashMap`              | 1.16 | 1.21       | 1.12    | 1.12            | 1.11  | 1.00                | 1.24    | 1.11     | 1.18                | 1.08  | 1.45    |
| `ankerl::unordered_dense`   | 1.35 | 1.57       | 1.16    | 1.42            | 1.23  | 1.97                | 1.38    | 1.36     | 1.18                | 1.52  | 1.00    |
| `amc::FlatHashMap`          | 1.61 | 1.61       |         | 1.22            | 1.32  | 1.35                | 1.22    | 1.38     | 1.01                | 1.08  | 8.57    |
| `emhash8::HashMap`          | 1.70 | 1.81       | 1.59    | 1.84            | 2.05  | 2.36                | 1.41    | 2.35     | 1.18                | 2.05  | 1.04    |
| `boost::unordered_flat_map` | 1.79 | 1.93       | 1.66    | 1.49            | 1.69  | 3.11                | 1.19    | 1.09     | 1.02                | 1.58  | 5.43    |
| `absl::flat_hash_map`       | 1.91 | 1.98       | 1.84    | 1.56            | 1.64  | 1.96                | 1.23    | 1.57     | 1.04                | 2.26  | 6.40    |
| `tsl::robin_map`            | 2.47 | 2.53       | 2.42    | 1.92            | 2.42  | 2.29                | 1.36    | 3.27     | 1.10                | 1.86  | 11.30   |
| `boost::unordered_node_map` | 2.69 | 3.48       | 2.08    | 2.20            | 3.70  | 6.82                | 1.40    | 1.23     | 1.22                | 2.11  | 9.08    |
| `ska::bytell_hash_map`      | 2.96 | 3.46       | 2.54    | 2.45            | 3.35  | 6.02                | 1.30    | 3.45     | 1.06                | 2.27  | 9.22    |
| `std::unordered_map`        | 6.34 | 8.06       | 4.99    | 4.47            | 5.82  | 10.80               | 2.12    | 7.38     | 1.65                | 4.89  | 51.91   |

With Clang 23, the means are within 0.16 of these (`amc::HashMap` 1.17, `ankerl::unordered_dense` 1.34, `amc::FlatHashMap` 1.70, emhash8 1.73, Boost 1.84, Abseil 1.93). Times of some cells, with GCC 13:

| ns per operation                           | `amc::HashMap` | `amc::FlatHashMap` | `ankerl::unordered_dense` | `boost::unordered_flat_map` | `absl::flat_hash_map` | `std::unordered_map` |
| ------------------------------------------ | -------------: | -----------------: | ------------------------: | --------------------------: | --------------------: | -------------------: |
| Build, 1 000 `uint64_t`                    | 5.18           | 6.23               | 9.38                      | 11.7                        | 7.25                  | 31.2                 |
| Build, 10 000 000 `uint64_t`               | 53.7           | 53.0               | 57.6                      | 37.9                        | 44.8                  | 382                  |
| Build from a vector, 10 000 000 `uint64_t` | 17.8           | 22.8               | 38.2                      | 35.7                        | 39.8                  | 382                  |
| FindHit, 1 000 `uint64_t`                  | 1.27           | 1.50               | 1.76                      | 1.66                        | 1.49                  | 2.96                 |
| FindHit, 10 000 000 `uint64_t`             | 29.4           | 25.1               | 36.9                      | 28.0                        | 26.9                  | 52.4                 |
| FindMiss, 1 000 `uint64_t`                 | 1.38           | 1.63               | 1.54                      | 1.31                        | 1.99                  | 12.3                 |
| FindMiss, 10 000 000 `uint64_t`            | 15.9           | 18.9               | 17.8                      | 11.7                        | 15.6                  | 63.6                 |
| Lookup then compute, 10 000 000 `uint64_t` | 143            | 81.4               | 145                       | 89.0                        | 84.6                  | 234                  |
| Churn, 1 000 `uint64_t`                    | 6.69           | 5.78               | 13.3                      | 4.90                        | 8.90                  | 26.4                 |
| Churn, 100 000 `uint64_t`                  | 8.75           | 8.95               | 18.5                      | 27.1                        | 46.0                  | 50.4                 |
| Churn, 10 000 000 `uint64_t`               | 66.7           | 67.4               | 87.1                      | 65.4                        | 108                   | 428                  |
| Iterate, 10 000 000 `uint64_t`             | 0.38           | 2.04               | 0.34                      | 1.25                        | 3.69                  | 80.6                 |
| Build, 1 000 000 strings                   | 77.4           |                    | 74.4                      | 252                         | 268                   | 686                  |
| FindHit, 1 000 000 strings                 | 112            |                    | 114                       | 95.0                        | 116                   | 145                  |
| FindMiss, 1 000 000 strings                | 8.92           |                    | 12.9                      | 8.91                        | 12.5                  | 125                  |
| Churn, 100 000 strings                     | 46.0           |                    | 53.6                      | 94.4                        | 88.0                  | 115                  |
| Churn, 1 000 000 strings                   | 60.9           |                    | 73.1                      | 148                         | 176                   | 566                  |

`amc::HashMap` is the fastest of these maps on average: 1.15 times faster than `ankerl::unordered_dense`, 1.55 times faster than Boost, 1.65 times faster than Abseil and 2.5 to 2.55 times faster than `ska::bytell_hash_map` (geometric means of the ratios of their times, GCC 13 and Clang 23).

- **Churn**, the usual pattern of long-lived maps, is what it is built for: 1.4 times faster than `ankerl::unordered_dense`, 1.45 to 1.7 times faster than Boost and 2.1 to 2.3 times faster than Abseil, thanks to its overflow counters (no tombstones) and to the reuse of the holes of its dense storage.
- **Build**: from a vector of pairs, 1.85 to 3.1 times faster than these three maps. Key by key, 1.1 to 1.25 times faster than `ankerl::unordered_dense` and 1.45 to 1.75 times faster than Boost and Abseil, but 1.15 to 1.4 times slower than them for 10 million `uint64_t`, and 3.25 to 3.65 times faster for a million strings, which they hash again when they grow.
- **Lookups**: its hits, which read the index and then the element, are 1.01 to 1.19 times slower than the ones of Boost and Abseil; `ankerl::unordered_dense`, which also keeps its elements in an array apart from its index, hits 1.01 to 1.11 times slower. Its misses are 1.02 to 1.12 times slower than the ones of Boost, the fastest, and 1.35 to 1.4 times faster than the ones of Abseil.
- **Iteration**: 1.4 to 1.5 times slower than `ankerl::unordered_dense` and emhash8 (0.21 to 0.39 ns per `uint64_t` element), 3.75 to 4.4 times faster than Boost and Abseil.
- `ska::bytell_hash_map`, which follows a chain of slots without SIMD, hits 1.05 times slower than `amc::HashMap`, misses 2.75 to 3.1 times slower and builds 3.0 to 3.25 times slower.

`amc::FlatHashMap`, whose elements are in the slots of its index, is slower than `amc::HashMap` in the caches, as it mixes the hashes (1.50 against 1.27 ns per hit at 1 000 elements), and faster beyond (25.1 against 29.4 ns at 10 million). When a computation depends on each lookup, its hits wait for one memory access instead of two: 81 ns at 10 million elements, 1.75 to 1.8 times less than `amc::HashMap` and `ankerl::unordered_dense`, 4 to 9 % less than Boost and Abseil. Its iteration visits all the slots: 5.0 to 5.2 times slower than `amc::HashMap`.

At a million `uint64_t` keys and values, `amc::HashMap` takes 26.2 bytes per element, `amc::FlatHashMap` 27.3, `ankerl::unordered_dense` 28.3, Boost 33.6, Abseil and `ska::bytell_hash_map` 35.7, emhash8 and `std::unordered_map` 43.6, `tsl::robin_map` 50.3.

**Structured keys**: the same program builds maps of a million `uint64_t` keys chosen, or inserted in an order, which some tables handle badly, and looks them up. The table gives the times with random keys (the ones of Build), then the time of each scenario divided by the one with random keys for the same map (GCC 13), and the worst of these ratios with each compiler:

- From a map: the constructor from the iterators of a map of the same type holding the random keys, or a loop of insertions in their order.
- Grouped: the random keys sorted by the 12 low bits of their hash, or by its 12 high bits (about sorted by hash).
- Low shard: other random keys, those whose hash is a multiple of 16, like a shard of a partitioning by the low bits of the same hash. High shard: those whose hash is below 2^60 (a partitioning by its 4 high bits).

| Map                         | Random keys, ns: build / hit | From a map: constructor / insertions | Grouped: low / high bits | Low shard: build / hits | High shard: build / hits | Worst: GCC 13 / Clang 23 |
| --------------------------- | ---------------------------: | -----------------------------------: | -----------------------: | ----------------------: | -----------------------: | -----------------------: |
| `amc::FlatHashMap`          | 13.5 / 18.9                  | 0.55 / 1.00                          | 1.00 / 1.00              | 1.00 / 1.00             | 1.00 / 1.00              | 1.00 / 1.01              |
| `std::unordered_map`        | 244 / 43.2                   | 0.81 / 0.54                          | 1.02 / 1.00              | 1.01 / 1.00             | 1.01 / 1.00              | 1.02 / 1.01              |
| `amc::HashMap`              | 13.8 / 19.8                  | 0.85 / 1.08                          | 0.99 / 1.02              | 1.01 / 0.98             | 1.01 / 1.00              | 1.08 / 1.01              |
| `ska::bytell_hash_map`      | 70.1 / 18.1                  | 1.26 / 1.17                          | 0.99 / 1.00              | 0.98 / 1.00             | 0.98 / 1.00              | 1.26 / 1.41              |
| `absl::flat_hash_map`       | 26.5 / 19.1                  | 1.09 / 0.95                          | 1.69 / 0.99              | 1.05 / 1.07             | 1.49 / 1.13              | 1.69 / 2.10              |
| `emhash8::HashMap`          | 52.0 / 27.9                  | 0.73 / 0.96                          | 0.87 / 0.96              | 1.39 / 1.82             | 0.98 / 1.00              | 1.82 / 1.83              |
| `tsl::robin_map`            | 58.9 / 18.5                  | 0.44 / 0.54                          | 3.14 / 0.99              | 1.36 / 2.79             | 0.98 / 0.99              | 3.14 / 3.63              |
| `boost::unordered_flat_map` | 26.8 / 16.1                  | 5.96 / 6.09                          | 0.98 / 6.12              | 1.33 / 1.16             | 26.5 / 28.3              | 28.3 / 38.0              |
| `boost::unordered_node_map` | 172 / 29.8                   | 1.93 / 1.09                          | 1.02 / 1.25              | 1.15 / 1.31             | 7.50 / 39.8              | 39.8 / 37.5              |
| `ankerl::unordered_dense`   | 18.0 / 26.0                  | 0.77 / 1.00                          | 0.98 / 7.58              | 1.71 / 1.24             | 49.7 / 23.5              | 49.7 / 54.9              |

Boost and `ankerl::unordered_dense` take the home group from the high bits of an avalanching hash, as it is: a high shard fills only the first sixteenth of the groups, and keys sorted by hash, like the elements of a Boost map, pile up in the first groups of a new map which grows. `tsl::robin_map`, emhash8 and Abseil take the bucket or the position from the low bits (and Abseil the fingerprint from the 7 high bits), `ska::bytell_hash_map` from the high bits of the product of the hash with 2^64 / φ. `amc::HashMap` takes the home group and the fingerprint of an avalanching hash from its bits 16 to 43, and iterates in allocation order; `amc::FlatHashMap` salts and mixes the hashes. Builds of large maps also depend on the state of `malloc`: in a new process, those of Boost, Abseil, emhash8 and `tsl::robin_map` took up to 1.4 times longer.

**Relocation** matters less than in a vector: the dense storage moves its elements only when its array doubles, never when its index grows. With 48 byte values owning memory (a string and a `std::vector`), declaring them trivially relocatable makes the builds of `amc::HashMap` take 3 to 13 % less time (41 % for 100 000 elements with GCC), and changes nothing when it erases and inserts, where it is 1.5 to 2.0 times faster than `ankerl::unordered_dense` and 2.8 to 5.1 times faster than Boost and Abseil. `amc::FlatHashMap`, whose slots hold these 56 byte elements, builds 1.6 to 2.8 times slower than `amc::HashMap`, and erases and inserts 1.4 to 3.9 times slower: it is meant for small elements.

### Intel Xeon

![amc::HashMap and FlatHashMap vs std::unordered_map and absl::flat_hash_map, GCC 15 on Intel Xeon Platinum 8581C](bench_hashmaps_gcc15.svg)

On a Google Cloud `c4-standard-2` virtual machine (Intel Xeon Platinum 8581C, one core of two hardware threads), with GCC 15 and Clang 21 of Ubuntu 26.04 and libstdc++ 15, measured on 27 December 2026 (medians of 5 repetitions). Against `absl::flat_hash_map`, with `uint32_t` keys and values and 100 to a million elements:

- **Lookups**: the hits of `amc::HashMap` take 0.89 to 1.24 times as long with GCC, 0.92 to 1.37 times with Clang, and its misses 0.83 to 0.95 times with GCC, 0.9 to 1.04 times with Clang. The hits of `amc::FlatHashMap` take 1.04 to 1.36 times as long, its misses 0.71 to 1.17 times.
- **Builds and churn**: inserting one by one, `amc::HashMap` is 1.55 to 1.6 times faster with 100 elements, 1.03 to 1.07 times with 10 000, and 1.1 (GCC) and 2 times (Clang) with a million. Built from a `std::vector`, it is 1.5 to 2.45 times faster. It erases and inserts at constant size 4.6 to 5.25 times faster with 10 000 elements, 1.6 to 2.2 times faster with 100 or a million.
- **Churned lookups**: after 20 generations, the misses of the amc maps take 1.35 to 2.2 times as long as in a new map, against 2.1 to 3.1 times for Abseil, and 0.58 to 1.08 times as long as the ones of Abseil. Their churned hits take 1.1 to 1.8 times as long as the ones of Abseil, which do not slow down.
- **Strings**: building a million is 3.9 times faster than with Abseil, erasing and inserting at constant size (100 000 strings) 2.25 to 2.3 times faster, but the hits take 1.25 to 1.55 times as long, and the misses 0.53 to 1.9 times.

### aarch64

![amc::HashMap and FlatHashMap vs std::unordered_map and absl::flat_hash_map, GCC 15 on Google Axion](bench_hashmaps_gccarm15.svg)

NEON has no equivalent of the `movemask` of SSE2, so the lookups of the amc maps take a few more instructions than on x86-64. Reading the overflow counters with a scalar load rather than from the vector register, and dropping a bound test which Clang kept in every miss, made the misses of a `HashMap` of 100 to 10 000 `uint32_t` take 14 to 24 % less time on an Apple M5 Pro (Apple Clang 21, libc++) and on Neoverse V2 (Google Axion, Clang 23), and telling Clang that the bit of a NEON lane is a multiple of 4 made the hits 3 to 5 % faster on Neoverse V2. Since 23 December 2026, an insertion writes the header of its group with a single 16-byte store instead of a byte, and the lanes are tested without masking their bits first: on Neoverse V2 (GCC 16 and Clang 23), erasing and inserting at constant size among 100 `uint32_t` takes 24 to 32 % less time, building a map of 100 elements from a vector 46 to 59 % less, and the hits take 5 to 10 % less. Since 29 December 2026, the loop over the lanes which match needs two registers fewer during the comparison of the keys: the hits of strings take 14 to 20 % less time on the M5 Pro and 3 to 5 % less on Neoverse V2 with GCC 15 (the same time with Clang 21).

On Neoverse V2 (a Google Cloud `c4a-standard-2` virtual machine, GCC 15 and Clang 21 of Ubuntu 26.04 and libstdc++ 15, 27 December 2026, medians of 5 repetitions), against `absl::flat_hash_map` with `uint32_t` keys and values:

- **Lookups**: the hits of `amc::HashMap` take 1.05 to 1.2 times as long with 100 and 10 000 elements, 1.5 to 1.6 times with a million, and the ones of `amc::FlatHashMap` 1.02 to 1.2 times. Up to 10 000 elements, their misses take 0.75 to 1.02 times as long. With a million, those of `amc::HashMap` take 1.3 times as long, those of `amc::FlatHashMap` 1.35 times. Beyond the private caches, these ratios depend on the virtual machine: in two others, on 12 December, the hits of `amc::HashMap` with a million elements took 1.7 to 2 times as long as the ones of Abseil, and its misses 2 to 2.6 times.
- **Builds and churn**: inserting one by one, `amc::HashMap` builds 1.05 to 1.3 times faster than Abseil. It erases and inserts at constant size 4.15 to 4.25 times faster with 10 000 elements, 1.8 to 2 times faster with a million. Built from a `std::vector`, it is 2 to 3 times faster, except with 10 000 pairs and Clang (1.04 times slower).
- **Churned lookups**: after 20 generations, the misses of `amc::HashMap` take 0.78 to 0.92 times as long as the ones of Abseil with 36 400 elements, 1.15 times with 1 165 000, and its hits 1.7 to 1.95 times as long.
- **Strings**: building a million is 2.15 to 2.5 times faster than with Abseil and 4.5 to 5 times faster than with `std::unordered_map`, erasing and inserting at constant size (100 000 strings) 2.8 times faster than with Abseil, but the lookups take 1.1 to 2 times as long.

The [tables](#numbers) of Apple Clang 21 (libc++) come from an Apple M5 Pro under macOS 27.3, with 5 super cores (16 MiB of L2 cache) and 10 performance cores (8 MiB): medians of 3 runs of [benchmark/hashmaps_benchmark.cpp](../benchmark/hashmaps_benchmark.cpp), without pinning. The amc maps were measured on 30 December 2026, with the version of 29 December, `std::unordered_map` and Abseil on 28 December: 7 benchmarks of Abseil measured on both days are 2 % apart at most, one of `std::unordered_map` 7 %. The tables of the other machines come from the version of amc of 27 December, whose code is the same on x86-64. Against the version of 12 December, measured under macOS 26.7, building a map of 100 `uint32_t` from a `std::vector` takes 43 % less time with `amc::HashMap` and 41 % less with `amc::FlatHashMap`, and erasing and inserting at constant size among 100 elements 24 and 27 % less. But building an `amc::HashMap` from a vector of 10 000 or a million pairs takes 7 to 12 % more time, and an `amc::SmallHashMap` 8 to 26 % more. In these benchmarks, the times of Abseil moved by 3 % at most, except its build from a million pairs (10 % less). Against `absl::flat_hash_map`:

- **Lookups** of `uint32_t`: the hits of `amc::HashMap` and `amc::FlatHashMap` take 1.15 to 1.5 times as long, their misses 0.71 to 1.03 times. With 100 elements, `std::unordered_map`, whose hash of an integer is the identity, hits 1.12 times faster than `amc::HashMap`, and misses 1.1 times slower.
- **Builds and churn** of `uint32_t`: `amc::HashMap` builds 1.15 to 1.6 times faster, and erases and inserts at constant size 3.2 to 6 times faster from 10 000 elements, 1.4 times faster with 100. Built from a `std::vector` of 100 to a million pairs, it is 1.5 to 2.4 times faster.
- **Churned lookups**: after 20 generations, the misses of `amc::HashMap` take 1.2 times as long as in a new map of 36 400 elements, the ones of `amc::FlatHashMap` 1.1 times, against 1.3 times for Abseil in this run (up to 1.8 in others), which then misses 1.05 times slower than `amc::HashMap` and 1.3 times slower than `amc::FlatHashMap`. These misses of 36 400 elements move by about 25 % from one build of the benchmark to another. With 1 165 000 elements, the three take 1.75 to 1.9 times as long, and the hits of the amc maps 1.4 times (Abseil 1.1 times).
- **Strings**, with `std::hash` of libc++: building a million is 2.1 times faster than with Abseil and 6.4 times faster than with `std::unordered_map`, erasing and inserting at constant size (100 000 strings) 2.2 times faster than both, but the hits take 1.3 to 1.6 times as long as the ones of Abseil, and the misses 1.25 to 1.4 times.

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
| Complex trivially relocatable type: Assign a count or a range         |     6.93 µs |     6.96 µs |        same |
| Complex trivially relocatable type: Construct and swap                |      292 ns |      298 ns |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |     48.3 µs |     64.8 µs | 1.3× slower |
| Complex trivially relocatable type: Insert N copies                   |     2.35 µs |      169 ns |  14× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     19.5 µs |     13.8 µs | 1.4× faster |
| Complex trivially relocatable type: Insert a std::set range           |       30 µs |       20 µs | 1.5× faster |
| uint32_t: Assign a count or a range                                   |     12.6 ns |     14.6 ns | 1.2× slower |
| uint32_t: Construct and swap                                          |     12.8 ns |      9.7 ns | 1.3× faster |
| uint32_t: Insert at end, erase at front                               |      227 ns |      212 ns | 1.1× faster |
| uint32_t: Insert N copies                                             |     28.1 ns |     31.8 ns | 1.1× slower |
| uint32_t: Insert a range of pointers                                  |       89 ns |     82.3 ns | 1.1× faster |
| uint32_t: Insert a std::set range                                     |      4.5 µs |     4.31 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     2.68 ms |     1.06 ms | 2.5× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     7.02 µs |     7.03 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |      311 ns |      313 ns |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |     47.4 µs |     71.4 µs | 1.5× slower |
| Complex non trivially relocatable type: Insert N copies               |     2.35 µs |     1.68 µs | 1.4× faster |
| Complex non trivially relocatable type: Insert a range of pointers    |       19 µs |     17.9 µs | 1.1× faster |
| Complex non trivially relocatable type: Insert a std::set range       |       30 µs |     24.9 µs | 1.2× faster |

</details>

<details><summary>Vectors, Clang 23</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     6.74 µs |     6.74 µs |        same |
| Complex trivially relocatable type: Construct and swap                |      288 ns |      285 ns |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |     47.6 µs |     64.6 µs | 1.4× slower |
| Complex trivially relocatable type: Insert N copies                   |     1.65 µs |      157 ns |  10× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     17.9 µs |     13.9 µs | 1.3× faster |
| Complex trivially relocatable type: Insert a std::set range           |     28.7 µs |     19.9 µs | 1.4× faster |
| uint32_t: Assign a count or a range                                   |     12.2 ns |       10 ns | 1.2× faster |
| uint32_t: Construct and swap                                          |     8.66 ns |     9.63 ns | 1.1× slower |
| uint32_t: Insert at end, erase at front                               |      226 ns |      211 ns | 1.1× faster |
| uint32_t: Insert N copies                                             |     29.9 ns |     29.1 ns |        same |
| uint32_t: Insert a range of pointers                                  |     83.1 ns |     79.3 ns |        same |
| uint32_t: Insert a std::set range                                     |     4.57 µs |     4.34 µs | 1.1× faster |
| uint32_t: Grow to 1M by emplace_back                                  |     2.57 ms |     1.02 ms | 2.5× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     6.75 µs |     6.73 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |      281 ns |      282 ns |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |       48 µs |     70.8 µs | 1.5× slower |
| Complex non trivially relocatable type: Insert N copies               |     1.49 µs |     1.49 µs |        same |
| Complex non trivially relocatable type: Insert a range of pointers    |     17.9 µs |     17.9 µs |        same |
| Complex non trivially relocatable type: Insert a std::set range       |     28.9 µs |     25.1 µs | 1.2× faster |

</details>

<details><summary>Vectors, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     27.1 µs |     26.4 µs |        same |
| Complex trivially relocatable type: Construct and swap                |     2.45 µs |     2.44 µs |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |      235 µs |      197 µs | 1.2× faster |
| Complex trivially relocatable type: Insert N copies                   |     3.41 µs |      944 ns | 3.6× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     48.2 µs |     43.4 µs | 1.1× faster |
| Complex trivially relocatable type: Insert a std::set range           |       93 µs |     76.1 µs | 1.2× faster |
| uint32_t: Assign a count or a range                                   |     17.3 ns |     17.8 ns |        same |
| uint32_t: Construct and swap                                          |     69.2 ns |     63.3 ns | 1.1× faster |
| uint32_t: Insert at end, erase at front                               |      552 ns |      614 ns | 1.1× slower |
| uint32_t: Insert N copies                                             |      110 ns |      146 ns | 1.3× slower |
| uint32_t: Insert a range of pointers                                  |      267 ns |      404 ns | 1.5× slower |
| uint32_t: Insert a std::set range                                     |     9.23 µs |     9.24 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     5.48 ms |     4.05 ms | 1.4× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     24.9 µs |     24.6 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |     2.54 µs |     2.44 µs |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |      213 µs |      249 µs | 1.2× slower |
| Complex non trivially relocatable type: Insert N copies               |     3.86 µs |     9.17 µs | 2.4× slower |
| Complex non trivially relocatable type: Insert a range of pointers    |     49.9 µs |     52.1 µs |        same |
| Complex non trivially relocatable type: Insert a std::set range       |     95.6 µs |      104 µs | 1.1× slower |

</details>

<details><summary>Vectors, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     28.4 µs |     26.6 µs | 1.1× faster |
| Complex trivially relocatable type: Construct and swap                |     2.98 µs |     2.66 µs | 1.1× faster |
| Complex trivially relocatable type: Insert at end, erase at front     |      227 µs |      208 µs | 1.1× faster |
| Complex trivially relocatable type: Insert N copies                   |     3.21 µs |      960 ns | 3.3× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     51.9 µs |     42.3 µs | 1.2× faster |
| Complex trivially relocatable type: Insert a std::set range           |     98.7 µs |     75.8 µs | 1.3× faster |
| uint32_t: Assign a count or a range                                   |     24.3 ns |     21.8 ns | 1.1× faster |
| uint32_t: Construct and swap                                          |     72.4 ns |     60.1 ns | 1.2× faster |
| uint32_t: Insert at end, erase at front                               |      495 ns |     1.07 µs | 2.2× slower |
| uint32_t: Insert N copies                                             |      116 ns |      100 ns | 1.2× faster |
| uint32_t: Insert a range of pointers                                  |      296 ns |      271 ns | 1.1× faster |
| uint32_t: Insert a std::set range                                     |     8.94 µs |     8.87 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     5.52 ms |     4.08 ms | 1.4× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     27.1 µs |     24.4 µs | 1.1× faster |
| Complex non trivially relocatable type: Construct and swap            |     2.89 µs |     2.84 µs |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |      223 µs |      216 µs |        same |
| Complex non trivially relocatable type: Insert N copies               |     3.17 µs |     3.13 µs |        same |
| Complex non trivially relocatable type: Insert a range of pointers    |     47.6 µs |     46.9 µs |        same |
| Complex non trivially relocatable type: Insert a std::set range       |     88.9 µs |     91.1 µs |        same |

</details>

<details><summary>SmallVector, GCC 13</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |      394 ns |      363 ns |                  329 ns |                1.2× faster |
| Complex trivially relocatable type: 50 % small     |      250 ns |      229 ns |                  204 ns |                1.2× faster |
| Complex trivially relocatable type: 80 % small     |      165 ns |      146 ns |                  122 ns |                1.4× faster |
| Complex trivially relocatable type: 90 % small     |      132 ns |      119 ns |                 92.7 ns |                1.4× faster |
| Complex trivially relocatable type: 95 % small     |      119 ns |      103 ns |                 78.7 ns |                1.5× faster |
| Complex trivially relocatable type: 99 % small     |      103 ns |     94.4 ns |                 68.7 ns |                1.5× faster |
| Complex trivially relocatable type: All small      |     98.7 ns |     87.2 ns |                 62.8 ns |                1.6× faster |
| uint32_t: All large                                |       83 ns |     53.4 ns |                 34.2 ns |                2.4× faster |
| uint32_t: 50 % small                               |     69.3 ns |     48.7 ns |                 28.5 ns |                2.4× faster |
| uint32_t: 80 % small                               |     55.8 ns |       39 ns |                 18.8 ns |                3.0× faster |
| uint32_t: 90 % small                               |     53.6 ns |     35.2 ns |                 14.9 ns |                3.6× faster |
| uint32_t: 95 % small                               |     48.6 ns |     33.5 ns |                   13 ns |                3.7× faster |
| uint32_t: 99 % small                               |     46.4 ns |     32.1 ns |                 11.4 ns |                4.1× faster |
| uint32_t: All small                                |     45.3 ns |     31.9 ns |                 10.9 ns |                4.1× faster |
| Complex non trivially relocatable type: All large  |      389 ns |      381 ns |                  344 ns |                1.1× faster |
| Complex non trivially relocatable type: 50 % small |      253 ns |      245 ns |                  216 ns |                1.2× faster |
| Complex non trivially relocatable type: 80 % small |      161 ns |      151 ns |                  128 ns |                1.3× faster |
| Complex non trivially relocatable type: 90 % small |      131 ns |      120 ns |                  101 ns |                1.3× faster |
| Complex non trivially relocatable type: 95 % small |      116 ns |      103 ns |                 82.9 ns |                1.4× faster |
| Complex non trivially relocatable type: 99 % small |      102 ns |     90.6 ns |                 69.9 ns |                1.5× faster |
| Complex non trivially relocatable type: All small  |     97.8 ns |     88.6 ns |                 66.3 ns |                1.5× faster |

</details>

<details><summary>SmallVector, Clang 23</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |      384 ns |      352 ns |                  338 ns |                1.1× faster |
| Complex trivially relocatable type: 50 % small     |      246 ns |      223 ns |                  212 ns |                1.2× faster |
| Complex trivially relocatable type: 80 % small     |      159 ns |      142 ns |                  122 ns |                1.3× faster |
| Complex trivially relocatable type: 90 % small     |      129 ns |      115 ns |                   94 ns |                1.4× faster |
| Complex trivially relocatable type: 95 % small     |      117 ns |     99.3 ns |                 78.9 ns |                1.5× faster |
| Complex trivially relocatable type: 99 % small     |      103 ns |       88 ns |                 72.1 ns |                1.4× faster |
| Complex trivially relocatable type: All small      |      100 ns |     84.8 ns |                 63.5 ns |                1.6× faster |
| uint32_t: All large                                |     72.2 ns |     58.2 ns |                 38.4 ns |                1.9× faster |
| uint32_t: 50 % small                               |     64.8 ns |     52.4 ns |                 30.4 ns |                2.1× faster |
| uint32_t: 80 % small                               |     55.8 ns |     41.4 ns |                 20.2 ns |                2.8× faster |
| uint32_t: 90 % small                               |     47.7 ns |     37.9 ns |                   16 ns |                3.0× faster |
| uint32_t: 95 % small                               |     47.9 ns |     37.2 ns |                 13.8 ns |                3.5× faster |
| uint32_t: 99 % small                               |     40.6 ns |     35.4 ns |                 12.1 ns |                3.3× faster |
| uint32_t: All small                                |     42.7 ns |       34 ns |                 11.6 ns |                3.7× faster |
| Complex non trivially relocatable type: All large  |      398 ns |      376 ns |                  381 ns |                       same |
| Complex non trivially relocatable type: 50 % small |      245 ns |      242 ns |                  230 ns |                1.1× faster |
| Complex non trivially relocatable type: 80 % small |      157 ns |      155 ns |                  135 ns |                1.2× faster |
| Complex non trivially relocatable type: 90 % small |      127 ns |      124 ns |                  104 ns |                1.2× faster |
| Complex non trivially relocatable type: 95 % small |      117 ns |      110 ns |                   87 ns |                1.3× faster |
| Complex non trivially relocatable type: 99 % small |     99.6 ns |     96.2 ns |                 74.8 ns |                1.3× faster |
| Complex non trivially relocatable type: All small  |     96.3 ns |     91.2 ns |                   72 ns |                1.3× faster |

</details>

<details><summary>SmallVector, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |     3.62 µs |     3.29 µs |                  2.4 µs |                1.5× faster |
| Complex trivially relocatable type: 50 % small     |     2.76 µs |        2 µs |                 1.55 µs |                1.8× faster |
| Complex trivially relocatable type: 80 % small     |     1.51 µs |     1.12 µs |                  867 ns |                1.7× faster |
| Complex trivially relocatable type: 90 % small     |     1.15 µs |      995 ns |                  705 ns |                1.6× faster |
| Complex trivially relocatable type: 95 % small     |      969 ns |      760 ns |                  566 ns |                1.7× faster |
| Complex trivially relocatable type: 99 % small     |      922 ns |      740 ns |                  493 ns |                1.9× faster |
| Complex trivially relocatable type: All small      |     1.07 µs |      642 ns |                  534 ns |                2.0× faster |
| uint32_t: All large                                |      718 ns |      353 ns |                  166 ns |                4.3× faster |
| uint32_t: 50 % small                               |      536 ns |      322 ns |                  108 ns |                5.0× faster |
| uint32_t: 80 % small                               |      394 ns |      244 ns |                 51.3 ns |                7.7× faster |
| uint32_t: 90 % small                               |      387 ns |      256 ns |                 38.4 ns |                 10× faster |
| uint32_t: 95 % small                               |      354 ns |      249 ns |                 31.9 ns |                 11× faster |
| uint32_t: 99 % small                               |      327 ns |      235 ns |                 26.6 ns |                 12× faster |
| uint32_t: All small                                |      359 ns |      207 ns |                 24.2 ns |                 15× faster |
| Complex non trivially relocatable type: All large  |      3.4 µs |     2.94 µs |                 2.74 µs |                1.2× faster |
| Complex non trivially relocatable type: 50 % small |     1.96 µs |     1.81 µs |                 1.57 µs |                1.3× faster |
| Complex non trivially relocatable type: 80 % small |     1.38 µs |     1.43 µs |                  995 ns |                1.4× faster |
| Complex non trivially relocatable type: 90 % small |     1.11 µs |      840 ns |                  755 ns |                1.5× faster |
| Complex non trivially relocatable type: 95 % small |     1.06 µs |      762 ns |                  576 ns |                1.8× faster |
| Complex non trivially relocatable type: 99 % small |      1.1 µs |      684 ns |                  538 ns |                2.0× faster |
| Complex non trivially relocatable type: All small  |      818 ns |      750 ns |                  506 ns |                1.6× faster |

</details>

<details><summary>SmallVector, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |     4.45 µs |     4.62 µs |                 4.47 µs |                       same |
| Complex trivially relocatable type: 50 % small     |     3.17 µs |     2.77 µs |                 2.06 µs |                1.5× faster |
| Complex trivially relocatable type: 80 % small     |     1.81 µs |     2.96 µs |                 1.23 µs |                1.5× faster |
| Complex trivially relocatable type: 90 % small     |     1.39 µs |     1.98 µs |                  932 ns |                1.5× faster |
| Complex trivially relocatable type: 95 % small     |     1.16 µs |     1.85 µs |                  729 ns |                1.6× faster |
| Complex trivially relocatable type: 99 % small     |     1.19 µs |     1.16 µs |                  651 ns |                1.8× faster |
| Complex trivially relocatable type: All small      |     1.17 µs |     1.31 µs |                  595 ns |                2.0× faster |
| uint32_t: All large                                |      915 ns |      816 ns |                  537 ns |                1.7× faster |
| uint32_t: 50 % small                               |      855 ns |      579 ns |                  307 ns |                2.8× faster |
| uint32_t: 80 % small                               |      562 ns |      426 ns |                  145 ns |                3.9× faster |
| uint32_t: 90 % small                               |      554 ns |      304 ns |                 82.4 ns |                6.7× faster |
| uint32_t: 95 % small                               |      498 ns |      357 ns |                 58.9 ns |                8.5× faster |
| uint32_t: 99 % small                               |      428 ns |      299 ns |                 35.7 ns |                 12× faster |
| uint32_t: All small                                |      540 ns |      304 ns |                 28.2 ns |                 19× faster |
| Complex non trivially relocatable type: All large  |      4.6 µs |     4.41 µs |                 3.78 µs |                1.2× faster |
| Complex non trivially relocatable type: 50 % small |     2.91 µs |     2.88 µs |                 1.93 µs |                1.5× faster |
| Complex non trivially relocatable type: 80 % small |     1.75 µs |     1.73 µs |                 1.11 µs |                1.6× faster |
| Complex non trivially relocatable type: 90 % small |     1.29 µs |     1.51 µs |                  810 ns |                1.6× faster |
| Complex non trivially relocatable type: 95 % small |     1.18 µs |     1.18 µs |                  778 ns |                1.5× faster |
| Complex non trivially relocatable type: 99 % small |     1.09 µs |     1.12 µs |                  624 ns |                1.7× faster |
| Complex non trivially relocatable type: All small  |      959 ns |     1.13 µs |                  529 ns |                1.8× faster |

</details>

<details><summary>Sets, GCC 13</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |  4.58 µs |                    |              |                  |      3.14 µs |         1.5× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   110 µs |                    |              |                  |      73.9 µs |         1.5× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |  1.14 µs |                    |              |                  |       181 ns |         6.3× faster |                               |
| uint32_t: Insert 200 random values                               |  3.02 µs |            3.73 µs |      1.28 µs |          1.28 µs |      3.17 µs |         1.1× slower |                   2.9× faster |
| uint32_t: Copy, erase all of 100                                 |  1.51 µs |            1.26 µs |       547 ns |           373 ns |      1.27 µs |         1.2× faster |                   2.3× faster |
| uint32_t: Copy, erase all of 1 000                               |  17.3 µs |            25.2 µs |      2.73 µs |          1.85 µs |      21.4 µs |         1.2× slower |                   9.2× faster |
| uint32_t: Copy, erase all of 10 000                              |   819 µs |             300 µs |      28.3 µs |          17.9 µs |       711 µs |         1.2× faster |                    11× faster |
| uint32_t: Copy, erase all of 100 000                             |  15.1 ms |            4.73 ms |       454 µs |           244 µs |      66.6 ms |         4.4× slower |                    10× faster |
| Complex non trivially relocatable type: Insert 200 random values |  4.63 µs |                    |              |                  |        19 µs |         4.1× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   110 µs |                    |              |                  |       396 µs |         3.6× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |   229 ns |                    |              |                  |        98 ns |         2.3× faster |                               |

</details>

<details><summary>Sets, Clang 23</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |  4.96 µs |                    |              |                  |      3.17 µs |         1.6× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   112 µs |                    |              |                  |      73.1 µs |         1.5× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |   460 ns |                    |              |                  |       124 ns |         3.7× faster |                               |
| uint32_t: Insert 200 random values                               |  3.44 µs |            3.19 µs |      1.17 µs |           1.3 µs |       3.1 µs |         1.1× faster |                   2.7× faster |
| uint32_t: Copy, erase all of 100                                 |  1.51 µs |            1.16 µs |       479 ns |           381 ns |      1.29 µs |         1.2× faster |                   2.4× faster |
| uint32_t: Copy, erase all of 1 000                               |  18.6 µs |            23.9 µs |      2.53 µs |          2.01 µs |      21.7 µs |         1.2× slower |                   9.5× faster |
| uint32_t: Copy, erase all of 10 000                              |   842 µs |             287 µs |      27.9 µs |          20.6 µs |       711 µs |         1.2× faster |                    10× faster |
| uint32_t: Copy, erase all of 100 000                             |    15 ms |            4.65 ms |       459 µs |           280 µs |      66.8 ms |         4.4× slower |                    10× faster |
| Complex non trivially relocatable type: Insert 200 random values |  5.12 µs |                    |              |                  |      22.8 µs |         4.5× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   112 µs |                    |              |                  |       207 µs |         1.8× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |  90.9 ns |                    |              |                  |      76.9 ns |         1.2× faster |                               |

</details>

<details><summary>Sets, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |  53.6 µs |                    |              |                  |      43.9 µs |         1.2× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   302 µs |                    |              |                  |       219 µs |         1.4× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |   425 ns |                    |              |                  |       187 ns |         2.3× faster |                               |
| uint32_t: Insert 200 random values                               |  19.7 µs |              16 µs |      4.15 µs |          3.69 µs |      4.96 µs |         4.0× faster |                   3.8× faster |
| uint32_t: Copy, erase all of 100                                 |  9.67 µs |            7.34 µs |       830 ns |           595 ns |      2.28 µs |         4.2× faster |                   8.8× faster |
| uint32_t: Copy, erase all of 1 000                               |   156 µs |            70.3 µs |      6.44 µs |          5.11 µs |        37 µs |         4.2× faster |                    11× faster |
| uint32_t: Copy, erase all of 10 000                              |   2.5 ms |             956 µs |        71 µs |          55.3 µs |       1.2 ms |         2.1× faster |                    13× faster |
| uint32_t: Copy, erase all of 100 000                             |  37.2 ms |              14 ms |      1.36 ms |          1.08 ms |       145 ms |         3.9× slower |                    10× faster |
| Complex non trivially relocatable type: Insert 200 random values |  54.6 µs |                    |              |                  |      69.1 µs |         1.3× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   327 µs |                    |              |                  |      1.05 ms |         3.2× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |   132 ns |                    |              |                  |       103 ns |         1.3× faster |                               |

</details>

<details><summary>Sets, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                        | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet vs std::set | HashSet vs std::unordered_set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | ------------------: | ----------------------------: |
| Complex trivially relocatable type: Insert 200 random values     |  57.5 µs |                    |              |                  |        52 µs |         1.1× faster |                               |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   383 µs |                    |              |                  |       282 µs |         1.4× faster |                               |
| Complex trivially relocatable type: Lookup in 1 000 000          |   791 ns |                    |              |                  |       308 ns |         2.6× faster |                               |
| uint32_t: Insert 200 random values                               |  21.3 µs |            16.8 µs |      5.51 µs |           5.6 µs |      6.25 µs |         3.4× faster |                   3.0× faster |
| uint32_t: Copy, erase all of 100                                 |  10.2 µs |            8.31 µs |      1.04 µs |           726 ns |      2.81 µs |         3.6× faster |                   8.0× faster |
| uint32_t: Copy, erase all of 1 000                               |   166 µs |            87.5 µs |      7.68 µs |           7.2 µs |      42.8 µs |         3.9× faster |                    11× faster |
| uint32_t: Copy, erase all of 10 000                              |     3 ms |             1.1 ms |      85.1 µs |          80.7 µs |      1.33 ms |         2.3× faster |                    13× faster |
| uint32_t: Copy, erase all of 100 000                             |  38.9 ms |            16.4 ms |      1.68 ms |          1.32 ms |       158 ms |         4.1× slower |                   9.7× faster |
| Complex non trivially relocatable type: Insert 200 random values |  57.2 µs |                    |              |                  |      79.1 µs |         1.4× slower |                               |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   368 µs |                    |              |                  |      1.18 ms |         3.2× slower |                               |
| Complex non trivially relocatable type: Lookup in 100 000        |   314 ns |                    |              |                  |       214 ns |         1.5× faster |                               |

</details>

<details><summary>uint32_t lookups (independent / chained), GCC 13</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 22.6 ns / 24.1 ns |   7.2 ns / 13.9 ns | 2.63 ns / 12.4 ns | 2.65 ns / 16.7 ns | 5.08 ns / 17.2 ns |
| 1 000      | 34.5 ns / 34.6 ns |  7.78 ns / 14.3 ns | 2.79 ns / 12.6 ns | 2.95 ns / 16.9 ns | 7.02 ns / 21.9 ns |
| 10 000     | 57.6 ns / 57.6 ns |  9.46 ns / 20.3 ns | 2.89 ns / 14.8 ns | 3.06 ns / 18.8 ns | 10.3 ns / 28.3 ns |
| 100 000    |   109 ns / 109 ns |  9.28 ns / 39.1 ns | 4.17 ns / 21.4 ns | 3.74 ns / 20.3 ns | 18.4 ns / 33.1 ns |
| 1 000 000  |   494 ns / 497 ns |   54.4 ns / 289 ns | 9.33 ns / 34.7 ns | 4.98 ns / 26.5 ns | 27.8 ns / 48.6 ns |
| 10 000 000 |  1.1 µs / 1.16 µs |   74.8 ns / 458 ns |  50.4 ns / 257 ns |  33.7 ns / 153 ns |   158 ns / 190 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), Clang 23</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 13.8 ns / 22.5 ns |  7.67 ns / 14.2 ns | 2.64 ns / 12.6 ns | 2.78 ns / 11.6 ns | 5.01 ns / 17.2 ns |
| 1 000      |   21.8 ns / 31 ns |  8.57 ns / 14.6 ns | 2.97 ns / 12.8 ns | 3.07 ns / 11.8 ns | 6.86 ns / 21.9 ns |
| 10 000     | 32.6 ns / 51.7 ns |  10.2 ns / 20.7 ns | 3.05 ns / 14.9 ns | 3.17 ns / 13.5 ns | 9.86 ns / 28.3 ns |
| 100 000    |  58.2 ns / 103 ns |  9.62 ns / 39.3 ns | 4.41 ns / 21.2 ns | 3.95 ns / 14.8 ns | 16.7 ns / 32.9 ns |
| 1 000 000  |   237 ns / 507 ns |   55.3 ns / 290 ns | 9.32 ns / 33.8 ns |  5.5 ns / 21.2 ns | 26.9 ns / 48.3 ns |
| 10 000 000 |  576 ns / 1.17 µs |   76.2 ns / 459 ns |  50.4 ns / 257 ns |  34.2 ns / 148 ns |   147 ns / 189 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 23.5 ns / 34.3 ns |  5.42 ns / 16.8 ns | 7.31 ns / 21.5 ns | 7.96 ns / 20.1 ns | 9.31 ns / 23.4 ns |
| 1 000      | 38.4 ns / 49.7 ns |  12.3 ns / 21.4 ns | 7.62 ns / 21.7 ns |  8.3 ns / 20.3 ns | 12.4 ns / 29.5 ns |
| 10 000     | 72.2 ns / 95.6 ns |  12.9 ns / 32.7 ns | 7.88 ns / 23.9 ns | 8.14 ns / 22.5 ns | 17.9 ns / 38.3 ns |
| 100 000    |   116 ns / 165 ns |  17.1 ns / 43.1 ns |   11.9 ns / 38 ns | 10.6 ns / 28.3 ns | 32.8 ns / 52.5 ns |
| 1 000 000  |   343 ns / 561 ns |   58.8 ns / 184 ns | 33.5 ns / 82.3 ns | 15.6 ns / 40.9 ns | 50.7 ns / 79.8 ns |
| 10 000 000 |   562 ns / 961 ns |   59.3 ns / 206 ns |  57.2 ns / 174 ns |  37.2 ns / 102 ns |   204 ns / 243 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements   | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: |
| 100        | 42.5 ns / 43.4 ns |  6.96 ns / 17.8 ns | 10.7 ns / 23.3 ns |   11 ns / 23.1 ns | 12.9 ns / 25.4 ns |
| 1 000      | 62.4 ns / 63.2 ns |  13.6 ns / 23.5 ns | 11.4 ns / 22.4 ns | 11.2 ns / 21.6 ns | 17.3 ns / 34.2 ns |
| 10 000     |   110 ns / 114 ns |  14.6 ns / 35.5 ns | 10.4 ns / 27.1 ns |   11.6 ns / 26 ns | 26.1 ns / 44.8 ns |
| 100 000    |   182 ns / 190 ns |  19.1 ns / 50.4 ns | 15.4 ns / 41.6 ns | 13.5 ns / 32.6 ns | 37.8 ns / 57.9 ns |
| 1 000 000  |   560 ns / 657 ns |   68.9 ns / 194 ns | 42.4 ns / 99.3 ns |   22 ns / 45.4 ns | 55.3 ns / 90.9 ns |
| 10 000 000 |   971 ns / 1.1 µs |   66.2 ns / 226 ns |  66.5 ns / 190 ns |  39.5 ns / 104 ns |   231 ns / 247 ns |

</details>

<details><summary>SmallSet, GCC 13</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  3.26 µs |            1.57 µs |       427 ns |           466 ns |       911 ns |                      883 ns |         2.97 µs |                   932 ns |              374 ns |                       3.5× faster |
| uint32_t: 50 % small                     |   1.9 µs |             943 ns |       276 ns |           297 ns |       547 ns |                      518 ns |         1.52 µs |                   503 ns |              228 ns |                       3.8× faster |
| uint32_t: 80 % small                     |  1.06 µs |             551 ns |       180 ns |           190 ns |       327 ns |                      297 ns |          640 ns |                   235 ns |              130 ns |                       4.5× faster |
| uint32_t: 90 % small                     |   777 ns |             424 ns |       147 ns |           151 ns |       252 ns |                      222 ns |          353 ns |                   147 ns |             98.1 ns |                       5.3× faster |
| uint32_t: 95 % small                     |   631 ns |             359 ns |       132 ns |           132 ns |       216 ns |                      185 ns |          204 ns |                   102 ns |             81.7 ns |                       6.2× faster |
| uint32_t: 99 % small                     |   501 ns |             305 ns |       118 ns |           115 ns |       184 ns |                      155 ns |         85.8 ns |                  64.6 ns |             68.6 ns |                       7.7× faster |
| uint32_t: All small                      |   464 ns |             289 ns |       115 ns |           110 ns |       180 ns |                      148 ns |         55.7 ns |                  55.4 ns |             65.2 ns |                       8.4× faster |
| std::string of 12 characters: All large  |  5.71 µs |            2.51 µs |      1.07 µs |                  |       5.2 µs |                     5.14 µs |         5.55 µs |                  5.34 µs |             1.15 µs |                       1.1× faster |
| std::string of 12 characters: 50 % small |   3.3 µs |            1.52 µs |       659 ns |                  |         3 µs |                     2.94 µs |         2.96 µs |                  2.84 µs |              744 ns |                       1.2× faster |
| std::string of 12 characters: 80 % small |  1.83 µs |             920 ns |       410 ns |                  |      1.63 µs |                      1.6 µs |         1.37 µs |                  1.33 µs |              472 ns |                       1.4× faster |
| std::string of 12 characters: 90 % small |  1.31 µs |             729 ns |       328 ns |                  |      1.16 µs |                     1.13 µs |          834 ns |                   823 ns |              396 ns |                       1.6× faster |
| std::string of 12 characters: 95 % small |  1.06 µs |             623 ns |       281 ns |                  |       910 ns |                      886 ns |          573 ns |                   565 ns |              356 ns |                       1.9× faster |
| std::string of 12 characters: 99 % small |   838 ns |             546 ns |       252 ns |                  |       707 ns |                      683 ns |          354 ns |                   367 ns |              319 ns |                       2.3× faster |
| std::string of 12 characters: All small  |   776 ns |             517 ns |       239 ns |                  |       646 ns |                      625 ns |          302 ns |                   307 ns |              334 ns |                       2.5× faster |

</details>

<details><summary>SmallSet, Clang 23</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  2.51 µs |            1.58 µs |       404 ns |           475 ns |       882 ns |                      887 ns |         2.39 µs |                   877 ns |              344 ns |                       2.9× faster |
| uint32_t: 50 % small                     |  1.45 µs |             947 ns |       270 ns |           303 ns |       527 ns |                      523 ns |         1.23 µs |                   473 ns |              209 ns |                       3.1× faster |
| uint32_t: 80 % small                     |   801 ns |             558 ns |       178 ns |           192 ns |       308 ns |                      300 ns |          530 ns |                   221 ns |              117 ns |                       3.6× faster |
| uint32_t: 90 % small                     |   590 ns |             429 ns |       149 ns |           154 ns |       237 ns |                      225 ns |          293 ns |                   140 ns |             87.3 ns |                       4.2× faster |
| uint32_t: 95 % small                     |   470 ns |             362 ns |       132 ns |           135 ns |       200 ns |                      187 ns |          176 ns |                  96.8 ns |             71.9 ns |                       4.9× faster |
| uint32_t: 99 % small                     |   380 ns |             305 ns |       118 ns |           118 ns |       171 ns |                      157 ns |         81.1 ns |                  63.2 ns |             59.4 ns |                       6.0× faster |
| uint32_t: All small                      |   357 ns |             291 ns |       115 ns |           113 ns |       166 ns |                      149 ns |         57.1 ns |                  53.8 ns |             55.6 ns |                       6.6× faster |
| std::string of 12 characters: All large  |  5.39 µs |            2.55 µs |      1.07 µs |                  |      5.42 µs |                     5.41 µs |         5.44 µs |                  5.65 µs |             1.21 µs |                              same |
| std::string of 12 characters: 50 % small |  3.11 µs |            1.56 µs |       663 ns |                  |      3.12 µs |                     3.08 µs |         2.89 µs |                  3.01 µs |              769 ns |                              same |
| std::string of 12 characters: 80 % small |   1.7 µs |             933 ns |       414 ns |                  |      1.72 µs |                     1.68 µs |         1.36 µs |                  1.39 µs |              490 ns |                       1.2× faster |
| std::string of 12 characters: 90 % small |  1.22 µs |             731 ns |       328 ns |                  |      1.21 µs |                     1.19 µs |          841 ns |                   839 ns |              401 ns |                       1.5× faster |
| std::string of 12 characters: 95 % small |   976 ns |             657 ns |       286 ns |                  |       951 ns |                      927 ns |          587 ns |                   623 ns |              352 ns |                       1.6× faster |
| std::string of 12 characters: 99 % small |   779 ns |             533 ns |       251 ns |                  |       724 ns |                      710 ns |          379 ns |                   390 ns |              316 ns |                       2.0× faster |
| std::string of 12 characters: All small  |   729 ns |             547 ns |       241 ns |                  |       661 ns |                      650 ns |          328 ns |                   327 ns |              303 ns |                       2.2× faster |

</details>

<details><summary>SmallSet, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  6.47 µs |            3.92 µs |      2.17 µs |          1.17 µs |      1.88 µs |                     1.55 µs |         5.67 µs |                  1.61 µs |             1.17 µs |                       4.0× faster |
| uint32_t: 50 % small                     |  3.72 µs |            2.53 µs |      1.36 µs |           758 ns |      1.21 µs |                      859 ns |         3.01 µs |                   888 ns |              595 ns |                       4.2× faster |
| uint32_t: 80 % small                     |  2.15 µs |            1.38 µs |      1.07 µs |           461 ns |       781 ns |                      481 ns |         1.34 µs |                   413 ns |              335 ns |                       5.2× faster |
| uint32_t: 90 % small                     |  1.53 µs |            1.16 µs |       960 ns |           373 ns |       527 ns |                      366 ns |          775 ns |                   268 ns |              242 ns |                       5.7× faster |
| uint32_t: 95 % small                     |  1.35 µs |             959 ns |       983 ns |           360 ns |       569 ns |                      303 ns |          436 ns |                   185 ns |              186 ns |                       7.3× faster |
| uint32_t: 99 % small                     |  1.08 µs |             840 ns |       823 ns |           304 ns |       476 ns |                      247 ns |          212 ns |                   123 ns |              145 ns |                       8.8× faster |
| uint32_t: All small                      |   964 ns |             894 ns |       799 ns |           283 ns |       498 ns |                      226 ns |          152 ns |                   105 ns |              134 ns |                       9.2× faster |
| std::string of 12 characters: All large  |  9.45 µs |            5.38 µs |      2.63 µs |                  |      8.79 µs |                     7.73 µs |         9.93 µs |                  9.87 µs |             3.12 µs |                              same |
| std::string of 12 characters: 50 % small |  5.58 µs |            3.61 µs |       1.8 µs |                  |      4.62 µs |                     4.86 µs |         8.21 µs |                  7.65 µs |             1.93 µs |                       1.4× slower |
| std::string of 12 characters: 80 % small |  3.93 µs |            2.71 µs |      1.18 µs |                  |      3.11 µs |                     3.65 µs |         2.82 µs |                  2.89 µs |             2.15 µs |                       1.4× faster |
| std::string of 12 characters: 90 % small |  3.01 µs |            1.99 µs |       959 ns |                  |      1.93 µs |                     1.99 µs |         1.87 µs |                   2.7 µs |             1.36 µs |                       1.1× faster |
| std::string of 12 characters: 95 % small |  2.23 µs |             1.8 µs |       810 ns |                  |      1.76 µs |                     1.77 µs |         1.42 µs |                   1.3 µs |                2 µs |                       1.7× faster |
| std::string of 12 characters: 99 % small |  2.15 µs |            1.84 µs |       838 ns |                  |      1.29 µs |                     1.28 µs |          1.4 µs |                  2.18 µs |              934 ns |                              same |
| std::string of 12 characters: All small  |  1.49 µs |            1.59 µs |       688 ns |                  |      1.82 µs |                      983 ns |         1.49 µs |                  1.18 µs |             1.91 µs |                       1.3× faster |

</details>

<details><summary>SmallSet, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Sets                                     | std::set | std::unordered_set | amc::HashSet | amc::FlatHashSet | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | ---------------: | -----------: | --------------------------: | --------------: | -----------------------: | ------------------: | --------------------------------: |
| uint32_t: All large                      |  7.58 µs |             3.8 µs |      2.17 µs |          1.46 µs |      2.16 µs |                     2.26 µs |         7.27 µs |                  1.95 µs |             1.41 µs |                       3.9× faster |
| uint32_t: 50 % small                     |  4.59 µs |            2.41 µs |      1.63 µs |           893 ns |      1.31 µs |                     1.39 µs |         3.85 µs |                  1.04 µs |              743 ns |                       4.4× faster |
| uint32_t: 80 % small                     |   2.4 µs |            1.45 µs |       1.2 µs |           570 ns |       787 ns |                      687 ns |         1.71 µs |                   495 ns |              392 ns |                       4.9× faster |
| uint32_t: 90 % small                     |  1.84 µs |             1.1 µs |      1.03 µs |           455 ns |       611 ns |                      515 ns |          874 ns |                   316 ns |              286 ns |                       5.8× faster |
| uint32_t: 95 % small                     |  1.67 µs |             963 ns |       952 ns |           397 ns |       558 ns |                      384 ns |          551 ns |                   220 ns |              217 ns |                       7.6× faster |
| uint32_t: 99 % small                     |  1.38 µs |             854 ns |       963 ns |           351 ns |       524 ns |                      300 ns |          250 ns |                   145 ns |              169 ns |                       9.5× faster |
| uint32_t: All small                      |  1.13 µs |             920 ns |       874 ns |           341 ns |       428 ns |                      279 ns |          180 ns |                   125 ns |              156 ns |                       9.0× faster |
| std::string of 12 characters: All large  |  11.4 µs |            6.65 µs |       3.2 µs |                  |      13.5 µs |                     9.89 µs |         14.2 µs |                  10.1 µs |             3.37 µs |                       1.1× faster |
| std::string of 12 characters: 50 % small |  8.81 µs |            4.16 µs |      2.01 µs |                  |      7.44 µs |                     6.11 µs |           10 µs |                  6.08 µs |             2.93 µs |                       1.4× faster |
| std::string of 12 characters: 80 % small |  4.37 µs |             2.9 µs |      1.47 µs |                  |      4.44 µs |                     3.53 µs |         3.91 µs |                  4.06 µs |             2.59 µs |                       1.1× faster |
| std::string of 12 characters: 90 % small |  3.24 µs |            2.35 µs |      1.14 µs |                  |      3.68 µs |                     2.58 µs |         3.06 µs |                  2.22 µs |             1.34 µs |                       1.5× faster |
| std::string of 12 characters: 95 % small |  3.34 µs |            1.98 µs |       1.1 µs |                  |      2.34 µs |                     2.37 µs |         3.18 µs |                  1.83 µs |             1.22 µs |                       1.8× faster |
| std::string of 12 characters: 99 % small |   1.9 µs |            2.03 µs |       838 ns |                  |      2.15 µs |                     1.41 µs |         1.57 µs |                  1.34 µs |              1.1 µs |                       1.4× faster |
| std::string of 12 characters: All small  |  2.39 µs |            1.98 µs |       862 ns |                  |      2.15 µs |                      1.7 µs |         1.86 µs |                  1.19 µs |             2.04 µs |                       2.0× faster |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), GCC 13</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         | 10.7 ns / 5.14 ns |   17.9 ns / 6.9 ns | 12.5 ns / 7.12 ns |  12.4 ns / 7.1 ns | 10.4 ns / 6.53 ns |           4.33 ns / 6.66 ns | 1.55 ns / 5.29 ns |         1.64 ns / 5.2 ns |   1.35 ns / 1.39 ns |
| uint32_t: 4                         | 14.2 ns / 8.36 ns |  13.8 ns / 6.92 ns | 8.91 ns / 7.14 ns | 8.75 ns / 7.12 ns | 13.6 ns / 3.64 ns |            7.1 ns / 8.31 ns |  1.5 ns / 5.49 ns |         1.5 ns / 5.39 ns |    1.43 ns / 1.8 ns |
| uint32_t: 8                         | 17.9 ns / 9.11 ns |  13.8 ns / 9.38 ns | 8.99 ns / 7.14 ns |  7.32 ns / 7.1 ns | 13.6 ns / 2.69 ns |           9.25 ns / 8.87 ns |  1.8 ns / 6.74 ns |        1.79 ns / 5.66 ns |   1.83 ns / 2.62 ns |
| uint32_t: 16                        | 25.9 ns / 12.4 ns |      20 ns / 13 ns | 9.49 ns / 7.46 ns | 6.96 ns / 7.39 ns | 14.5 ns / 3.98 ns |           11.8 ns / 10.3 ns | 2.66 ns / 6.47 ns |         2.9 ns / 6.34 ns |   2.71 ns / 4.32 ns |
| uint32_t: 32                        | 31.6 ns / 14.7 ns |  24.6 ns / 11.9 ns | 6.61 ns / 7.38 ns | 5.01 ns / 7.33 ns | 15.6 ns / 3.97 ns |             14.4 ns / 11 ns | 28.9 ns / 14.4 ns |        14.1 ns / 3.94 ns |   4.76 ns / 7.51 ns |
| uint32_t: 64                        |   35.9 ns / 18 ns |  25.1 ns / 12.4 ns | 6.22 ns / 7.52 ns | 5.39 ns / 7.45 ns | 16.8 ns / 4.42 ns |             16.4 ns / 12 ns | 33.9 ns / 18.1 ns |         16.1 ns / 4.5 ns |   5.31 ns / 7.63 ns |
| uint32_t: 128                       | 38.6 ns / 20.9 ns |  25.8 ns / 12.2 ns | 4.91 ns / 7.48 ns | 4.15 ns / 7.49 ns | 18.4 ns / 5.12 ns |           18.8 ns / 12.9 ns | 38.1 ns / 20.7 ns |        18.1 ns / 5.06 ns |   4.39 ns / 7.62 ns |
| uint32_t: 256                       | 40.5 ns / 24.2 ns |  27.5 ns / 14.1 ns | 5.29 ns / 7.52 ns | 4.91 ns / 7.46 ns | 20.8 ns / 5.56 ns |           21.3 ns / 13.7 ns | 40.6 ns / 23.9 ns |        20.3 ns / 5.57 ns |   5.57 ns / 7.58 ns |
| uint32_t: 512                       | 42.4 ns / 27.5 ns |  30.9 ns / 14.3 ns | 5.21 ns / 7.56 ns |  5.17 ns / 7.5 ns |    23 ns / 6.4 ns |           23.4 ns / 14.9 ns | 42.7 ns / 27.2 ns |        22.8 ns / 6.37 ns |   5.03 ns / 7.61 ns |
| uint32_t: 1 024                     | 44.4 ns / 32.8 ns |    32 ns / 14.7 ns | 5.09 ns / 7.69 ns | 5.26 ns / 7.67 ns |    26.4 ns / 7 ns |             26.8 ns / 16 ns | 44.8 ns / 33.1 ns |        26.2 ns / 7.01 ns |    4.9 ns / 7.73 ns |
| uint32_t: 2 048                     | 48.4 ns / 40.8 ns |  32.9 ns / 15.2 ns | 4.85 ns / 7.65 ns | 5.23 ns / 7.62 ns | 31.9 ns / 7.63 ns |           32.3 ns / 16.9 ns |   49 ns / 40.3 ns |        31.8 ns / 7.67 ns |   4.87 ns / 7.71 ns |
| uint32_t: 4 096                     | 52.3 ns / 48.4 ns |  33.2 ns / 15.3 ns | 4.93 ns / 7.94 ns | 5.22 ns / 7.68 ns | 41.8 ns / 8.46 ns |           42.3 ns / 18.2 ns | 53.1 ns / 47.4 ns |        41.6 ns / 8.41 ns |    4.8 ns / 7.95 ns |
| std::string of 12 characters: 2     | 16.7 ns / 10.3 ns |  25.1 ns / 9.21 ns | 20.5 ns / 12.3 ns |                   | 14.3 ns / 10.9 ns |           9.72 ns / 11.2 ns | 5.77 ns / 10.6 ns |        5.55 ns / 10.6 ns |    5.7 ns / 8.97 ns |
| std::string of 12 characters: 4     | 21.2 ns / 17.5 ns |  22.2 ns / 10.1 ns |   14 ns / 12.3 ns |                   | 17.9 ns / 16.8 ns |             15 ns / 17.2 ns |   7.35 ns / 11 ns |        7.35 ns / 11.1 ns |   6.67 ns / 10.2 ns |
| std::string of 12 characters: 8     | 27.4 ns / 20.3 ns |  23.1 ns / 13.3 ns | 14.2 ns / 12.3 ns |                   | 22.4 ns / 19.5 ns |           20.7 ns / 20.1 ns | 9.03 ns / 13.8 ns |        8.76 ns / 13.9 ns |   7.79 ns / 13.2 ns |
| std::string of 12 characters: 16    | 39.1 ns / 25.6 ns |  34.4 ns / 20.4 ns | 14.6 ns / 12.6 ns |                   | 29.9 ns / 27.5 ns |           29.4 ns / 27.8 ns | 14.1 ns / 20.6 ns |        13.1 ns / 20.4 ns |     12 ns / 20.2 ns |
| std::string of 12 characters: 32    |   49.9 ns / 30 ns |  39.7 ns / 17.7 ns | 13.5 ns / 12.8 ns |                   | 42.4 ns / 31.9 ns |           41.8 ns / 32.2 ns | 53.2 ns / 30.2 ns |        44.3 ns / 33.2 ns |   15.6 ns / 12.8 ns |
| std::string of 12 characters: 64    | 59.1 ns / 37.1 ns |  37.8 ns / 16.7 ns | 13.7 ns / 12.8 ns |                   | 58.7 ns / 40.1 ns |           58.9 ns / 39.7 ns |   61 ns / 37.5 ns |        59.9 ns / 40.7 ns |   14.5 ns / 12.8 ns |
| std::string of 12 characters: 128   | 66.3 ns / 43.9 ns |  37.2 ns / 17.2 ns |   12.2 ns / 13 ns |                   | 82.7 ns / 48.3 ns |           84.7 ns / 46.6 ns | 69.4 ns / 43.8 ns |        83.6 ns / 48.4 ns |     12.6 ns / 13 ns |
| std::string of 12 characters: 256   | 73.4 ns / 49.8 ns |  37.5 ns / 21.6 ns | 12.5 ns / 12.9 ns |                   |  124 ns / 54.3 ns |            126 ns / 53.5 ns | 76.2 ns / 50.6 ns |         125 ns / 55.8 ns |   12.7 ns / 12.9 ns |
| std::string of 12 characters: 512   | 79.9 ns / 57.7 ns |  40.7 ns / 21.9 ns | 12.3 ns / 13.1 ns |                   |  195 ns / 61.3 ns |              200 ns / 60 ns | 82.8 ns / 59.6 ns |         198 ns / 64.1 ns |   12.5 ns / 13.1 ns |
| std::string of 12 characters: 1 024 | 89.2 ns / 68.6 ns |    42.9 ns / 23 ns | 12.3 ns / 13.5 ns |                   |    357 ns / 73 ns |            384 ns / 72.2 ns | 91.7 ns / 70.6 ns |         335 ns / 75.8 ns |   12.4 ns / 13.6 ns |
| std::string of 12 characters: 2 048 |   98.1 ns / 80 ns |  43.2 ns / 23.4 ns | 12.1 ns / 13.9 ns |                   |  605 ns / 84.7 ns |            702 ns / 84.7 ns |  101 ns / 81.5 ns |         603 ns / 86.3 ns |   12.3 ns / 13.9 ns |
| std::string of 12 characters: 4 096 |  108 ns / 92.7 ns |    43.4 ns / 24 ns | 12.2 ns / 14.4 ns |                   | 1.14 µs / 99.6 ns |           1.34 µs / 98.8 ns |  112 ns / 93.5 ns |        1.14 µs / 99.2 ns |   12.4 ns / 14.4 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), Clang 23</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         | 11.2 ns / 6.87 ns |  18.1 ns / 6.54 ns | 13.6 ns / 7.35 ns | 12.3 ns / 7.65 ns | 9.63 ns / 6.69 ns |           6.88 ns / 6.78 ns | 1.73 ns / 6.53 ns |        1.77 ns / 6.72 ns |   1.24 ns / 1.47 ns |
| uint32_t: 4                         | 14.9 ns / 5.64 ns |  14.5 ns / 7.13 ns |  9.4 ns / 7.25 ns | 9.12 ns / 7.65 ns | 10.8 ns / 8.24 ns |           9.11 ns / 8.29 ns | 1.64 ns / 6.51 ns |        1.68 ns / 6.82 ns |   1.16 ns / 1.85 ns |
| uint32_t: 8                         |  19.2 ns / 6.9 ns |  15.2 ns / 10.3 ns | 9.13 ns / 7.26 ns | 7.59 ns / 7.66 ns | 11.7 ns / 8.86 ns |           10.7 ns / 9.03 ns |     2 ns / 6.9 ns |        2.06 ns / 7.01 ns |   1.37 ns / 2.61 ns |
| uint32_t: 16                        |   27.8 ns / 11 ns |  20.9 ns / 13.2 ns | 9.12 ns / 7.58 ns | 7.22 ns / 7.94 ns | 13.3 ns / 10.1 ns |           12.6 ns / 10.2 ns |  2.8 ns / 7.49 ns |        2.89 ns / 7.91 ns |   1.83 ns / 4.05 ns |
| uint32_t: 32                        | 34.7 ns / 12.6 ns |  25.2 ns / 11.9 ns | 6.65 ns / 7.48 ns | 5.15 ns / 7.93 ns | 14.8 ns / 10.9 ns |               15 ns / 11 ns | 31.1 ns / 10.4 ns |        14.4 ns / 11.9 ns |    4.34 ns / 7.5 ns |
| uint32_t: 64                        | 39.4 ns / 12.6 ns |  26.3 ns / 12.7 ns | 6.05 ns / 7.63 ns | 5.65 ns / 8.01 ns | 16.2 ns / 11.8 ns |           16.6 ns / 11.9 ns |   36.6 ns / 14 ns |        16.2 ns / 12.8 ns |   4.85 ns / 7.63 ns |
| uint32_t: 128                       | 43.3 ns / 13.5 ns |  26.6 ns / 12.5 ns |  4.59 ns / 7.6 ns | 4.25 ns / 7.99 ns |   18 ns / 12.8 ns |           18.8 ns / 12.9 ns | 41.2 ns / 14.7 ns |          18 ns / 13.8 ns |   4.03 ns / 7.62 ns |
| uint32_t: 256                       | 46.7 ns / 16.5 ns |  27.8 ns / 14.6 ns | 5.12 ns / 7.64 ns | 5.16 ns / 8.02 ns | 20.8 ns / 13.9 ns |           21.1 ns / 13.9 ns |   44.8 ns / 18 ns |        20.2 ns / 14.8 ns |   4.93 ns / 7.65 ns |
| uint32_t: 512                       | 49.3 ns / 20.4 ns |  31.6 ns / 14.6 ns | 4.92 ns / 7.69 ns | 5.48 ns / 8.09 ns |   23 ns / 14.8 ns |             23.4 ns / 15 ns |   48 ns / 19.7 ns |        22.9 ns / 15.9 ns |   4.76 ns / 7.69 ns |
| uint32_t: 1 024                     | 52.3 ns / 22.2 ns |  32.9 ns / 14.9 ns |  4.69 ns / 7.8 ns | 5.35 ns / 8.17 ns | 26.2 ns / 15.8 ns |             26.6 ns / 16 ns | 51.1 ns / 21.3 ns |        26.4 ns / 16.9 ns |   4.71 ns / 7.79 ns |
| uint32_t: 2 048                     | 57.5 ns / 25.9 ns |  33.5 ns / 15.5 ns | 4.58 ns / 7.77 ns | 5.35 ns / 8.14 ns |   31.9 ns / 17 ns |           32.3 ns / 17.1 ns | 55.9 ns / 25.6 ns |        32.1 ns / 18.1 ns |    4.6 ns / 7.74 ns |
| uint32_t: 4 096                     | 61.6 ns / 29.5 ns |  33.7 ns / 15.5 ns |    4.56 ns / 8 ns |  5.6 ns / 8.22 ns |   41.8 ns / 18 ns |           42.1 ns / 18.3 ns |   60.4 ns / 29 ns |        42.1 ns / 19.2 ns |    4.6 ns / 8.01 ns |
| std::string of 12 characters: 2     | 17.4 ns / 12.6 ns |  26.1 ns / 9.92 ns | 20.7 ns / 12.9 ns |                   | 16.2 ns / 11.3 ns |           9.97 ns / 11.6 ns |   5.59 ns / 11 ns |        5.47 ns / 10.3 ns |   5.84 ns / 9.66 ns |
| std::string of 12 characters: 4     |   23 ns / 18.8 ns |  23.3 ns / 11.3 ns | 14.3 ns / 12.9 ns |                   | 19.4 ns / 16.5 ns |           15.1 ns / 17.2 ns | 7.06 ns / 12.6 ns |        7.05 ns / 11.5 ns |   6.81 ns / 11.2 ns |
| std::string of 12 characters: 8     |   31 ns / 24.8 ns |  23.6 ns / 14.3 ns | 13.4 ns / 12.9 ns |                   | 24.1 ns / 19.2 ns |           21.3 ns / 19.9 ns |  8.7 ns / 15.9 ns |        8.71 ns / 14.5 ns |   8.61 ns / 13.9 ns |
| std::string of 12 characters: 16    | 44.2 ns / 30.9 ns |  34.5 ns / 21.5 ns | 14.6 ns / 13.1 ns |                   | 33.4 ns / 26.7 ns |           31.8 ns / 27.4 ns | 13.1 ns / 22.4 ns |        18.4 ns / 21.5 ns |       14 ns / 22 ns |
| std::string of 12 characters: 32    | 55.9 ns / 37.7 ns |  40.2 ns / 18.3 ns | 13.2 ns / 13.3 ns |                   | 47.9 ns / 30.9 ns |             48 ns / 32.3 ns | 54.8 ns / 35.7 ns |        50.5 ns / 31.1 ns |   17.4 ns / 13.5 ns |
| std::string of 12 characters: 64    | 65.5 ns / 43.2 ns |  38.7 ns / 17.4 ns | 13.3 ns / 13.3 ns |                   | 71.2 ns / 38.4 ns |             72 ns / 39.4 ns | 62.7 ns / 45.2 ns |        71.2 ns / 38.3 ns |     16 ns / 13.5 ns |
| std::string of 12 characters: 128   | 73.9 ns / 49.3 ns |  38.1 ns / 17.9 ns | 12.1 ns / 13.6 ns |                   |  107 ns / 45.9 ns |            110 ns / 45.8 ns | 71.4 ns / 50.6 ns |           107 ns / 46 ns |   13.6 ns / 13.6 ns |
| std::string of 12 characters: 256   | 81.2 ns / 56.8 ns |  38.2 ns / 22.2 ns | 12.4 ns / 13.4 ns |                   |    174 ns / 52 ns |            175 ns / 52.8 ns | 78.7 ns / 58.2 ns |         172 ns / 52.3 ns |   13.8 ns / 13.6 ns |
| std::string of 12 characters: 512   |   89.3 ns / 66 ns |  41.8 ns / 22.6 ns | 12.2 ns / 13.7 ns |                   |    311 ns / 59 ns |            299 ns / 59.5 ns | 86.4 ns / 66.2 ns |           297 ns / 61 ns |   13.8 ns / 13.8 ns |
| std::string of 12 characters: 1 024 |     98 ns / 75 ns |    44 ns / 23.8 ns | 12.1 ns / 14.1 ns |                   |    565 ns / 70 ns |            556 ns / 70.9 ns | 95.5 ns / 75.1 ns |         537 ns / 70.4 ns |   13.6 ns / 14.3 ns |
| std::string of 12 characters: 2 048 |  109 ns / 85.2 ns |  43.9 ns / 24.2 ns |   12 ns / 14.6 ns |                   |   1.01 µs / 81 ns |           1.04 µs / 85.2 ns |  106 ns / 85.2 ns |        1.01 µs / 82.5 ns |   13.7 ns / 14.7 ns |
| std::string of 12 characters: 4 096 |  119 ns / 97.1 ns |  44.3 ns / 25.1 ns | 12.2 ns / 15.1 ns |                   | 1.96 µs / 98.7 ns |            1.97 µs / 101 ns |  117 ns / 97.1 ns |        1.97 µs / 96.6 ns |   13.6 ns / 15.2 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         |  367 ns / 11.1 ns |   113 ns / 11.4 ns | 68.6 ns / 12.6 ns |   43 ns / 13.1 ns | 52.4 ns / 9.14 ns |            9.81 ns / 9.4 ns | 27.9 ns / 8.01 ns |        2.56 ns / 7.92 ns |    8.5 ns / 2.87 ns |
| uint32_t: 4                         |  214 ns / 15.7 ns |  95.4 ns / 14.5 ns | 48.6 ns / 12.6 ns | 26.8 ns / 13.1 ns | 59.6 ns / 11.5 ns |           12.7 ns / 11.8 ns | 16.2 ns / 8.55 ns |        2.82 ns / 8.61 ns |    5.7 ns / 3.55 ns |
| uint32_t: 8                         |  164 ns / 16.9 ns |  83.6 ns / 13.8 ns |  106 ns / 12.6 ns | 15.5 ns / 13.1 ns | 36.1 ns / 12.6 ns |           15.5 ns / 12.8 ns | 10.2 ns / 9.31 ns |        3.33 ns / 9.18 ns |   4.87 ns / 4.83 ns |
| uint32_t: 16                        | 90.2 ns / 21.6 ns |  71.8 ns / 12.3 ns | 66.9 ns / 12.7 ns | 18.2 ns / 13.1 ns | 31.4 ns / 14.3 ns |           17.1 ns / 14.5 ns | 8.01 ns / 13.5 ns |        4.81 ns / 11.2 ns |   5.08 ns / 7.27 ns |
| uint32_t: 32                        | 99.7 ns / 24.4 ns |  74.1 ns / 14.2 ns |   43.6 ns / 13 ns | 14.1 ns / 13.5 ns | 27.6 ns / 15.4 ns |           21.8 ns / 15.7 ns | 86.8 ns / 23.1 ns |        24.2 ns / 15.6 ns |   15.1 ns / 13.1 ns |
| uint32_t: 64                        |  112 ns / 26.1 ns |  83.7 ns / 16.2 ns |   28.2 ns / 13 ns | 14.4 ns / 13.4 ns | 29.1 ns / 16.9 ns |             26 ns / 17.1 ns |  106 ns / 27.8 ns |          27.7 ns / 17 ns |     16.9 ns / 13 ns |
| uint32_t: 128                       |    126 ns / 29 ns |  76.7 ns / 11.9 ns |   19 ns / 13.1 ns |   11 ns / 13.5 ns | 30.9 ns / 18.4 ns |             32 ns / 18.5 ns |  118 ns / 30.3 ns |        31.8 ns / 18.4 ns |   12.2 ns / 13.1 ns |
| uint32_t: 256                       |  124 ns / 32.9 ns |  76.4 ns / 14.9 ns |   17.8 ns / 13 ns | 13.1 ns / 13.5 ns | 36.6 ns / 19.8 ns |             35 ns / 19.8 ns |  126 ns / 35.3 ns |        35.8 ns / 19.8 ns |   14.2 ns / 13.1 ns |
| uint32_t: 512                       |  119 ns / 37.8 ns |    76 ns / 17.3 ns | 15.7 ns / 13.1 ns | 13.8 ns / 13.5 ns | 40.1 ns / 21.4 ns |           40.9 ns / 21.5 ns |    119 ns / 38 ns |        41.4 ns / 21.4 ns |   13.9 ns / 13.2 ns |
| uint32_t: 1 024                     |  124 ns / 44.4 ns |  82.5 ns / 18.5 ns | 14.7 ns / 13.3 ns | 14.1 ns / 13.8 ns | 48.7 ns / 22.8 ns |           49.5 ns / 23.2 ns |  120 ns / 44.7 ns |          50.3 ns / 23 ns |   13.8 ns / 13.3 ns |
| uint32_t: 2 048                     |    135 ns / 52 ns |    72 ns / 19.3 ns | 13.7 ns / 13.8 ns | 14.5 ns / 13.8 ns | 65.7 ns / 24.4 ns |           66.4 ns / 24.8 ns |    127 ns / 53 ns |        66.9 ns / 24.7 ns |   13.6 ns / 13.8 ns |
| uint32_t: 4 096                     |  141 ns / 60.5 ns |  71.4 ns / 20.3 ns | 13.7 ns / 14.3 ns | 14.3 ns / 14.2 ns | 99.1 ns / 26.4 ns |            100 ns / 26.8 ns |  143 ns / 61.4 ns |         101 ns / 26.7 ns |   13.6 ns / 14.3 ns |
| std::string of 12 characters: 2     |    106 ns / 28 ns |   386 ns / 20.4 ns | 94.9 ns / 25.5 ns |                   | 75.5 ns / 20.6 ns |           19.1 ns / 24.5 ns | 33.8 ns / 26.1 ns |        8.21 ns / 15.8 ns |   13.7 ns / 14.9 ns |
| std::string of 12 characters: 4     | 95.7 ns / 29.1 ns |     223 ns / 23 ns | 50.4 ns / 24.3 ns |                   |   71.8 ns / 31 ns |           30.6 ns / 32.9 ns | 33.5 ns / 38.3 ns |        12.4 ns / 24.2 ns |   15.3 ns / 20.8 ns |
| std::string of 12 characters: 8     | 91.3 ns / 36.9 ns |   153 ns / 30.6 ns | 42.6 ns / 26.6 ns |                   | 68.2 ns / 42.5 ns |           36.3 ns / 39.6 ns | 44.6 ns / 37.2 ns |        25.5 ns / 37.1 ns |   37.8 ns / 62.9 ns |
| std::string of 12 characters: 16    |    102 ns / 44 ns |   133 ns / 21.5 ns | 50.1 ns / 26.2 ns |                   | 56.4 ns / 58.8 ns |           49.8 ns / 49.1 ns |   64 ns / 73.2 ns |        54.3 ns / 55.2 ns |    49.5 ns / 119 ns |
| std::string of 12 characters: 32    |  123 ns / 70.7 ns |   105 ns / 26.1 ns | 37.1 ns / 26.7 ns |                   | 76.9 ns / 52.4 ns |           64.2 ns / 52.9 ns |  143 ns / 50.6 ns |        82.5 ns / 53.1 ns |   66.6 ns / 24.7 ns |
| std::string of 12 characters: 64    |  164 ns / 81.1 ns |   104 ns / 28.9 ns | 31.7 ns / 26.6 ns |                   | 87.2 ns / 96.8 ns |            119 ns / 75.9 ns |  185 ns / 82.6 ns |         141 ns / 84.6 ns |   37.1 ns / 25.4 ns |
| std::string of 12 characters: 128   |  150 ns / 64.1 ns |   102 ns / 23.2 ns | 26.6 ns / 24.8 ns |                   |  135 ns / 89.7 ns |            160 ns / 93.3 ns |  166 ns / 77.9 ns |         152 ns / 71.4 ns |   28.6 ns / 26.4 ns |
| std::string of 12 characters: 256   |  161 ns / 96.8 ns |    88 ns / 29.3 ns |   26 ns / 26.4 ns |                   |  204 ns / 95.4 ns |            233 ns / 81.3 ns |   168 ns / 102 ns |         189 ns / 79.8 ns |   31.8 ns / 27.6 ns |
| std::string of 12 characters: 512   |  190 ns / 95.8 ns |  98.1 ns / 33.4 ns |   26 ns / 28.2 ns |                   |  330 ns / 89.8 ns |             316 ns / 121 ns |  159 ns / 91.9 ns |         319 ns / 90.2 ns |     27.8 ns / 26 ns |
| std::string of 12 characters: 1 024 |   177 ns / 111 ns |   104 ns / 32.8 ns | 24.9 ns / 28.9 ns |                   |   572 ns / 134 ns |             601 ns / 104 ns |    157 ns / 95 ns |          601 ns / 149 ns |   27.2 ns / 29.3 ns |
| std::string of 12 characters: 2 048 |   212 ns / 132 ns |   106 ns / 34.9 ns | 25.1 ns / 27.6 ns |                   |  1.09 µs / 120 ns |            1.08 µs / 148 ns |   208 ns / 131 ns |          1.1 µs / 159 ns |   27.9 ns / 29.8 ns |
| std::string of 12 characters: 4 096 |   195 ns / 149 ns |  97.3 ns / 41.2 ns | 25.8 ns / 32.9 ns |                   |  2.08 µs / 129 ns |            2.09 µs / 133 ns |   209 ns / 144 ns |         2.08 µs / 163 ns |   27.9 ns / 33.2 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements                            | std::set          | std::unordered_set | amc::HashSet      | amc::FlatHashSet  | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> | SmallHashSet<T, 16> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | ----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: | ------------------: |
| uint32_t: 2                         | 78.9 ns / 8.66 ns |   108 ns / 13.3 ns | 82.4 ns / 15.1 ns | 47.7 ns / 15.2 ns | 57.6 ns / 11.7 ns |           11.3 ns / 11.7 ns |   31 ns / 8.31 ns |        2.93 ns / 9.89 ns |   5.85 ns / 9.03 ns |
| uint32_t: 4                         | 72.2 ns / 14.9 ns |  84.5 ns / 14.8 ns | 42.5 ns / 15.1 ns | 26.3 ns / 15.2 ns | 48.4 ns / 12.6 ns |             13.7 ns / 14 ns | 14.5 ns / 9.29 ns |        2.81 ns / 9.82 ns |   5.23 ns / 9.71 ns |
| uint32_t: 8                         |  168 ns / 16.9 ns |  81.5 ns / 14.1 ns | 98.5 ns / 15.1 ns | 16.6 ns / 15.2 ns | 37.4 ns / 13.7 ns |           17.5 ns / 15.4 ns | 8.65 ns / 10.3 ns |        3.35 ns / 11.3 ns |   4.78 ns / 11.1 ns |
| uint32_t: 16                        |  157 ns / 24.6 ns |    77.9 ns / 13 ns | 70.7 ns / 15.1 ns | 21.7 ns / 15.2 ns | 31.6 ns / 15.8 ns |           19.6 ns / 16.9 ns | 6.82 ns / 13.1 ns |        3.73 ns / 13.6 ns |   5.63 ns / 13.4 ns |
| uint32_t: 32                        |  138 ns / 24.2 ns |  70.6 ns / 14.4 ns | 42.1 ns / 15.5 ns |   15 ns / 15.5 ns | 30.8 ns / 17.3 ns |           25.4 ns / 18.4 ns |   90.1 ns / 26 ns |        26.6 ns / 19.2 ns |   14.6 ns / 14.9 ns |
| uint32_t: 64                        |  111 ns / 31.4 ns |    72.9 ns / 17 ns | 32.8 ns / 15.5 ns | 18.3 ns / 15.4 ns |   39 ns / 18.8 ns |           38.8 ns / 20.2 ns |  112 ns / 32.8 ns |        31.9 ns / 21.5 ns |   19.1 ns / 14.9 ns |
| uint32_t: 128                       |  126 ns / 45.5 ns |  80.9 ns / 12.6 ns | 20.9 ns / 15.6 ns | 13.7 ns / 15.6 ns | 43.4 ns / 20.4 ns |             38.9 ns / 22 ns |  138 ns / 45.9 ns |        35.7 ns / 22.9 ns |   14.7 ns / 15.1 ns |
| uint32_t: 256                       |  130 ns / 45.8 ns |  85.8 ns / 15.3 ns | 21.1 ns / 15.7 ns | 17.3 ns / 15.6 ns | 43.7 ns / 22.2 ns |             39.8 ns / 24 ns |  127 ns / 52.4 ns |        40.2 ns / 25.2 ns |       16 ns / 15 ns |
| uint32_t: 512                       |  130 ns / 51.1 ns |  73.6 ns / 18.1 ns | 17.9 ns / 15.6 ns | 18.7 ns / 15.7 ns | 45.3 ns / 23.9 ns |           47.3 ns / 28.1 ns |  129 ns / 53.8 ns |        52.1 ns / 24.9 ns |     17 ns / 15.1 ns |
| uint32_t: 1 024                     |  135 ns / 60.8 ns |  75.8 ns / 20.9 ns | 17.9 ns / 15.9 ns | 19.5 ns / 15.9 ns |   53.6 ns / 26 ns |           55.4 ns / 29.6 ns |  133 ns / 68.5 ns |        55.5 ns / 29.4 ns |   16.8 ns / 15.3 ns |
| uint32_t: 2 048                     |  142 ns / 70.5 ns |  74.7 ns / 20.6 ns | 17.4 ns / 16.4 ns |   19.8 ns / 16 ns | 71.1 ns / 27.7 ns |           73.3 ns / 29.4 ns |  140 ns / 76.7 ns |        73.4 ns / 29.8 ns |   16.5 ns / 15.8 ns |
| uint32_t: 4 096                     |    155 ns / 96 ns |  74.8 ns / 21.6 ns |     17 ns / 17 ns | 20.3 ns / 16.5 ns |  103 ns / 35.8 ns |            107 ns / 32.2 ns |  153 ns / 86.3 ns |         107 ns / 33.8 ns |   16.7 ns / 16.5 ns |
| std::string of 12 characters: 2     |  101 ns / 29.4 ns |   397 ns / 22.5 ns |  116 ns / 26.4 ns |                   | 78.7 ns / 22.7 ns |           21.7 ns / 25.5 ns | 38.6 ns / 17.4 ns |        12.5 ns / 17.2 ns |   17.3 ns / 17.9 ns |
| std::string of 12 characters: 4     | 87.2 ns / 33.1 ns |   268 ns / 24.7 ns | 60.4 ns / 27.3 ns |                   | 71.6 ns / 32.4 ns |           30.5 ns / 32.9 ns | 27.7 ns / 42.3 ns |        18.1 ns / 24.7 ns |   19.4 ns / 25.8 ns |
| std::string of 12 characters: 8     |  110 ns / 51.3 ns |   185 ns / 34.8 ns | 51.5 ns / 28.5 ns |                   |  149 ns / 51.9 ns |             42 ns / 51.8 ns | 36.9 ns / 42.3 ns |        35.2 ns / 61.6 ns |     25 ns / 44.9 ns |
| std::string of 12 characters: 16    |  127 ns / 57.8 ns |   154 ns / 24.4 ns | 52.7 ns / 27.7 ns |                   |  117 ns / 59.9 ns |           68.5 ns / 68.6 ns |  93.6 ns / 106 ns |        52.3 ns / 84.9 ns |   57.9 ns / 80.7 ns |
| std::string of 12 characters: 32    |  120 ns / 62.5 ns |   119 ns / 27.9 ns | 42.4 ns / 26.5 ns |                   |    112 ns / 69 ns |           85.3 ns / 56.4 ns |  162 ns / 73.2 ns |         158 ns / 61.7 ns |   50.4 ns / 27.5 ns |
| std::string of 12 characters: 64    |   171 ns / 101 ns |   116 ns / 31.3 ns | 43.5 ns / 26.8 ns |                   |  129 ns / 65.4 ns |             116 ns / 100 ns |    209 ns / 71 ns |         145 ns / 65.4 ns |     44.3 ns / 27 ns |
| std::string of 12 characters: 128   |   181 ns / 104 ns |   120 ns / 26.1 ns | 34.4 ns / 26.9 ns |                   |  179 ns / 83.4 ns |            166 ns / 84.6 ns |  181 ns / 80.3 ns |         186 ns / 76.8 ns |   40.1 ns / 26.8 ns |
| std::string of 12 characters: 256   |   226 ns / 129 ns |   111 ns / 30.6 ns |     35 ns / 27 ns |                   |  260 ns / 88.7 ns |             245 ns / 113 ns |  199 ns / 88.4 ns |           268 ns / 90 ns |   37.3 ns / 27.2 ns |
| std::string of 12 characters: 512   |   177 ns / 124 ns |     109 ns / 34 ns | 34.2 ns / 28.5 ns |                   |   404 ns / 100 ns |             404 ns / 109 ns |   212 ns / 107 ns |         425 ns / 99.4 ns |   36.6 ns / 28.1 ns |
| std::string of 12 characters: 1 024 |   236 ns / 164 ns |   124 ns / 35.7 ns | 34.1 ns / 31.3 ns |                   |   659 ns / 112 ns |             697 ns / 128 ns |   194 ns / 115 ns |          645 ns / 112 ns |   35.8 ns / 28.6 ns |
| std::string of 12 characters: 2 048 |   236 ns / 132 ns |   119 ns / 37.2 ns | 34.4 ns / 30.2 ns |                   |  1.33 µs / 129 ns |            1.26 µs / 127 ns |   195 ns / 142 ns |         1.26 µs / 123 ns |   37.2 ns / 30.5 ns |
| std::string of 12 characters: 4 096 |   251 ns / 156 ns |   108 ns / 43.9 ns | 37.8 ns / 32.7 ns |                   |  2.53 µs / 143 ns |            2.49 µs / 148 ns |   266 ns / 187 ns |          2.6 µs / 168 ns |   35.9 ns / 32.7 ns |

</details>

<details><summary>Hash maps (time per operation or element), GCC 13</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            12.9 ns |             7.65 ns |          4.33 ns |      5.15 ns |                   2.5× faster |                    1.5× faster |            1.2× faster |
| uint32_t: Build 10 000                       |            29.6 ns |             10.3 ns |          12.5 ns |      9.53 ns |                   3.1× faster |                    1.1× faster |            1.3× slower |
| uint32_t: Build 1 000 000                    |             230 ns |             21.7 ns |          17.6 ns |      16.9 ns |                    14× faster |                    1.3× faster |                   same |
| uint32_t: Build 100 from a vector            |              13 ns |             5.22 ns |          2.87 ns |      2.35 ns |                   5.5× faster |                    2.2× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            29.4 ns |             3.19 ns |          2.36 ns |      3.84 ns |                   7.7× faster |                    1.2× slower |            1.6× faster |
| uint32_t: Build 1 000 000 from a vector      |             231 ns |             9.28 ns |          3.65 ns |      8.53 ns |                    27× faster |                    1.1× faster |            2.3× faster |
| uint32_t: Build 100 from a FlatHashMap       |            13.5 ns |             7.62 ns |          3.45 ns |       3.1 ns |                   4.3× faster |                    2.5× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            30.4 ns |             8.77 ns |          3.52 ns |      3.44 ns |                   8.8× faster |                    2.6× faster |                   same |
| uint32_t: Build 1 000 000 from a FlatHashMap |             235 ns |             13.6 ns |          5.72 ns |      7.14 ns |                    33× faster |                    1.9× faster |            1.2× faster |
| uint32_t: Lookup hit in 100                  |            1.99 ns |             1.43 ns |          1.17 ns |      1.18 ns |                   1.7× faster |                    1.2× faster |                   same |
| uint32_t: Lookup hit in 10 000               |            2.38 ns |             1.51 ns |           1.5 ns |      1.59 ns |                   1.5× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 000 000            |            33.3 ns |             12.6 ns |          9.09 ns |        14 ns |                   2.4× faster |                    1.1× slower |            1.5× faster |
| uint32_t: Lookup miss in 100                 |            2.57 ns |              1.6 ns |          1.06 ns |      1.27 ns |                   2.0× faster |                    1.3× faster |            1.2× faster |
| uint32_t: Lookup miss in 10 000              |            2.88 ns |             1.68 ns |          1.19 ns |      1.41 ns |                   2.0× faster |                    1.2× faster |            1.2× faster |
| uint32_t: Lookup miss in 1 000 000           |            32.6 ns |             3.67 ns |          3.09 ns |       3.3 ns |                   9.9× faster |                    1.1× faster |            1.1× faster |
| uint32_t: Lookup then compute in 100         |            16.1 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.1 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             128 ns |             28.7 ns |          21.1 ns |      34.1 ns |                   3.8× faster |                    1.2× slower |            1.6× faster |
| uint32_t: Erase + insert in 100              |            16.7 ns |             8.95 ns |          5.46 ns |      6.42 ns |                   2.6× faster |                    1.4× faster |            1.2× faster |
| uint32_t: Erase + insert in 10 000           |            36.9 ns |             29.4 ns |          5.15 ns |      6.09 ns |                   6.1× faster |                    4.8× faster |            1.2× faster |
| uint32_t: Erase + insert in 1 000 000        |             228 ns |             42.9 ns |            20 ns |      14.9 ns |                    15× faster |                    2.9× faster |            1.3× slower |
| uint32_t: Lookup hit in 36 400, new          |            7.07 ns |             1.61 ns |          1.58 ns |      1.84 ns |                   3.8× faster |                    1.1× slower |            1.2× faster |
| uint32_t: Lookup hit in 36 400, churned      |            6.88 ns |             1.63 ns |          1.65 ns |      1.94 ns |                   3.5× faster |                    1.2× slower |            1.2× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            35.6 ns |             11.4 ns |          9.87 ns |      15.6 ns |                   2.3× faster |                    1.4× slower |            1.6× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            35.9 ns |             11.3 ns |          11.9 ns |      16.7 ns |                   2.2× faster |                    1.5× slower |            1.4× faster |
| uint32_t: Lookup miss in 36 400, new         |            11.5 ns |             1.97 ns |          1.54 ns |      1.62 ns |                   7.1× faster |                    1.2× faster |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            11.6 ns |             6.41 ns |          2.62 ns |       2.8 ns |                   4.1× faster |                    2.3× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            40.1 ns |             4.26 ns |          3.57 ns |      3.86 ns |                    10× faster |                    1.1× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            39.7 ns |             8.87 ns |          5.61 ns |      6.32 ns |                   6.3× faster |                    1.4× faster |            1.1× faster |
| uint32_t: Iterate 100                        |            0.77 ns |             0.27 ns |          0.86 ns |       0.4 ns |                   1.9× faster |                    1.5× slower |            2.2× slower |
| uint32_t: Iterate 10 000                     |            1.82 ns |             0.32 ns |             1 ns |       0.4 ns |                   4.6× faster |                    1.2× slower |            2.5× slower |
| uint32_t: Iterate 1 000 000                  |            46.3 ns |             5.34 ns |           1.3 ns |       0.4 ns |                   116× faster |                     13× faster |            3.3× slower |
| std::string: Build 100                       |            27.1 ns |             35.4 ns |                  |      27.6 ns |                          same |                    1.3× faster |                        |
| std::string: Build 10 000                    |            66.3 ns |             41.6 ns |                  |      37.4 ns |                   1.8× faster |                    1.1× faster |                        |
| std::string: Build 1 000 000                 |             661 ns |              293 ns |                  |      69.2 ns |                   9.5× faster |                    4.2× faster |                        |
| std::string: Lookup hit in 100               |            7.47 ns |             4.32 ns |                  |       7.2 ns |                          same |                    1.7× slower |                        |
| std::string: Lookup hit in 10 000            |            21.2 ns |             10.2 ns |                  |      16.3 ns |                   1.3× faster |                    1.6× slower |                        |
| std::string: Lookup hit in 1 000 000         |             218 ns |              117 ns |                  |       182 ns |                   1.2× faster |                    1.5× slower |                        |
| std::string: Lookup miss in 100              |             6.4 ns |             3.02 ns |                  |      4.99 ns |                   1.3× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 10 000           |            23.6 ns |             4.27 ns |                  |      7.04 ns |                   3.4× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 1 000 000        |             201 ns |             44.7 ns |                  |      81.3 ns |                   2.5× faster |                    1.8× slower |                        |
| std::string: Erase + insert in 100 000       |             108 ns |             93.9 ns |                  |      43.5 ns |                   2.5× faster |                    2.2× faster |                        |
| Complex values: Build 100 000                |             273 ns |              294 ns |           283 ns |       309 ns |                   1.1× slower |                    1.1× slower |            1.1× faster |
| Complex values: Erase + insert in 100 000    |             150 ns |              133 ns |           117 ns |        99 ns |                   1.5× faster |                    1.3× faster |            1.2× slower |
| uint32_t set: Insert 1 000, erase half       |            20.6 ns |             7.85 ns |          5.88 ns |      5.77 ns |                   3.6× faster |                    1.4× faster |                   same |
| uint32_t set: Insert 100 000, erase half     |            43.8 ns |             8.73 ns |          8.52 ns |      11.1 ns |                   3.9× faster |                    1.3× slower |            1.3× faster |

</details>

<details><summary>SmallHashMap (time per map), GCC 13</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |             752 ns |              417 ns |           220 ns |       222 ns |                                   169 ns |                        4.4× faster |
| uint32_t: 90 % small |             342 ns |              184 ns |           116 ns |       122 ns |                                  70.5 ns |                        4.8× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 23</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            12.5 ns |              7.7 ns |          4.91 ns |      4.98 ns |                   2.5× faster |                    1.5× faster |                   same |
| uint32_t: Build 10 000                       |            28.9 ns |             10.1 ns |          12.7 ns |       9.4 ns |                   3.1× faster |                    1.1× faster |            1.4× slower |
| uint32_t: Build 1 000 000                    |             230 ns |             21.5 ns |          17.5 ns |      16.1 ns |                    14× faster |                    1.3× faster |            1.1× slower |
| uint32_t: Build 100 from a vector            |            13.4 ns |             5.49 ns |          2.65 ns |       2.2 ns |                   6.1× faster |                    2.5× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            30.3 ns |             3.42 ns |          2.22 ns |      3.67 ns |                   8.2× faster |                    1.1× slower |            1.7× faster |
| uint32_t: Build 1 000 000 from a vector      |             233 ns |             10.1 ns |          4.12 ns |      8.49 ns |                    27× faster |                    1.2× faster |            2.1× faster |
| uint32_t: Build 100 from a FlatHashMap       |            13.6 ns |             7.91 ns |          3.51 ns |      3.13 ns |                   4.4× faster |                    2.5× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            31.7 ns |                9 ns |          3.77 ns |      3.45 ns |                   9.2× faster |                    2.6× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             235 ns |             14.7 ns |          6.19 ns |      7.29 ns |                    32× faster |                    2.0× faster |            1.2× faster |
| uint32_t: Lookup hit in 100                  |            1.78 ns |             1.26 ns |          1.38 ns |      1.27 ns |                   1.4× faster |                           same |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            2.08 ns |             1.43 ns |          1.68 ns |      1.61 ns |                   1.3× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            32.1 ns |             10.4 ns |           9.8 ns |      13.4 ns |                   2.4× faster |                    1.3× slower |            1.4× faster |
| uint32_t: Lookup miss in 100                 |            2.33 ns |             1.22 ns |          1.15 ns |      1.14 ns |                   2.0× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 10 000              |            2.62 ns |             1.27 ns |          1.23 ns |      1.35 ns |                   1.9× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 1 000 000           |            35.1 ns |             3.53 ns |          3.13 ns |      3.38 ns |                    10× faster |                           same |            1.1× faster |
| uint32_t: Lookup then compute in 100         |              16 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.1 ns |             15.9 ns |          15.9 ns |      15.9 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             128 ns |             28.7 ns |          21.1 ns |      34.2 ns |                   3.7× faster |                    1.2× slower |            1.6× faster |
| uint32_t: Erase + insert in 100              |            16.1 ns |             9.58 ns |          5.55 ns |      5.86 ns |                   2.8× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            36.2 ns |             29.6 ns |          5.08 ns |      5.36 ns |                   6.8× faster |                    5.5× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             226 ns |             44.8 ns |          19.4 ns |      13.7 ns |                    16× faster |                    3.3× faster |            1.4× slower |
| uint32_t: Lookup hit in 36 400, new          |            6.24 ns |             1.44 ns |          1.97 ns |      1.74 ns |                   3.6× faster |                    1.2× slower |            1.1× slower |
| uint32_t: Lookup hit in 36 400, churned      |             6.4 ns |             1.46 ns |          2.18 ns |      1.81 ns |                   3.5× faster |                    1.2× slower |            1.2× slower |
| uint32_t: Lookup hit in 1 165 000, new       |            33.5 ns |              9.5 ns |          9.29 ns |        15 ns |                   2.2× faster |                    1.6× slower |            1.6× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            33.9 ns |             9.73 ns |          10.3 ns |      16.7 ns |                   2.0× faster |                    1.7× slower |            1.6× faster |
| uint32_t: Lookup miss in 36 400, new         |            11.1 ns |             1.54 ns |          1.49 ns |       1.7 ns |                   6.5× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            11.3 ns |             5.75 ns |          2.63 ns |      2.76 ns |                   4.1× faster |                    2.1× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            39.2 ns |             3.69 ns |          3.61 ns |      4.15 ns |                   9.4× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |              38 ns |             7.97 ns |          5.83 ns |      6.86 ns |                   5.5× faster |                    1.2× faster |            1.2× faster |
| uint32_t: Iterate 100                        |            0.62 ns |             0.43 ns |          0.92 ns |      0.24 ns |                   2.6× faster |                    1.8× faster |            3.9× slower |
| uint32_t: Iterate 10 000                     |            1.82 ns |             0.46 ns |          1.05 ns |      0.25 ns |                   7.1× faster |                    1.8× faster |            4.1× slower |
| uint32_t: Iterate 1 000 000                  |            46.3 ns |             5.37 ns |          1.32 ns |      0.23 ns |                   199× faster |                     23× faster |            5.7× slower |
| std::string: Build 100                       |            28.1 ns |             36.2 ns |                  |        28 ns |                          same |                    1.3× faster |                        |
| std::string: Build 10 000                    |            65.6 ns |             40.2 ns |                  |      37.7 ns |                   1.7× faster |                    1.1× faster |                        |
| std::string: Build 1 000 000                 |             662 ns |              291 ns |                  |      70.6 ns |                   9.4× faster |                    4.1× faster |                        |
| std::string: Lookup hit in 100               |            7.52 ns |             4.26 ns |                  |      7.63 ns |                          same |                    1.8× slower |                        |
| std::string: Lookup hit in 10 000            |            21.2 ns |             9.48 ns |                  |        17 ns |                   1.3× faster |                    1.8× slower |                        |
| std::string: Lookup hit in 1 000 000         |             220 ns |              112 ns |                  |       190 ns |                   1.2× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 100              |             6.8 ns |             3.21 ns |                  |      5.46 ns |                   1.2× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 10 000           |            22.2 ns |             4.82 ns |                  |      7.28 ns |                   3.1× faster |                    1.5× slower |                        |
| std::string: Lookup miss in 1 000 000        |             211 ns |             45.4 ns |                  |      81.7 ns |                   2.6× faster |                    1.8× slower |                        |
| std::string: Erase + insert in 100 000       |             118 ns |             96.7 ns |                  |      45.3 ns |                   2.6× faster |                    2.1× faster |                        |
| Complex values: Build 100 000                |             270 ns |              319 ns |           298 ns |       305 ns |                   1.1× slower |                           same |                   same |
| Complex values: Erase + insert in 100 000    |             162 ns |              122 ns |           108 ns |      90.9 ns |                   1.8× faster |                    1.3× faster |            1.2× slower |
| uint32_t set: Insert 1 000, erase half       |            20.8 ns |              8.3 ns |          5.99 ns |      5.47 ns |                   3.8× faster |                    1.5× faster |            1.1× slower |
| uint32_t set: Insert 100 000, erase half     |            44.4 ns |             8.25 ns |          8.65 ns |      10.9 ns |                   4.1× faster |                    1.3× slower |            1.3× faster |

</details>

<details><summary>SmallHashMap (time per map), Clang 23</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |             695 ns |              391 ns |           211 ns |       216 ns |                                   161 ns |                        4.3× faster |
| uint32_t: 90 % small |             309 ns |              168 ns |           116 ns |       121 ns |                                  64.4 ns |                        4.8× faster |

</details>

<details><summary>Hash maps (time per operation or element), Apple Clang 21 on Apple M5 Pro</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            12.9 ns |             7.27 ns |          5.43 ns |       6.2 ns |                   2.1× faster |                    1.2× faster |            1.1× faster |
| uint32_t: Build 10 000                       |            20.2 ns |             7.07 ns |          6.32 ns |      5.34 ns |                   3.8× faster |                    1.3× faster |            1.2× slower |
| uint32_t: Build 1 000 000                    |            88.9 ns |               10 ns |          6.51 ns |      6.17 ns |                    14× faster |                    1.6× faster |            1.1× slower |
| uint32_t: Build 100 from a vector            |            13.4 ns |             5.23 ns |          2.37 ns |      2.16 ns |                   6.2× faster |                    2.4× faster |            1.1× slower |
| uint32_t: Build 10 000 from a vector         |            20.5 ns |             2.66 ns |             2 ns |      1.77 ns |                    12× faster |                    1.5× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a vector      |            88.9 ns |              4.1 ns |          2.32 ns |      1.88 ns |                    47× faster |                    2.2× faster |            1.2× slower |
| uint32_t: Build 100 from a FlatHashMap       |            13.8 ns |             7.39 ns |          3.75 ns |      3.81 ns |                   3.6× faster |                    1.9× faster |                   same |
| uint32_t: Build 10 000 from a FlatHashMap    |            21.1 ns |              8.8 ns |           3.7 ns |      3.56 ns |                   5.9× faster |                    2.5× faster |                   same |
| uint32_t: Build 1 000 000 from a FlatHashMap |            91.2 ns |             11.3 ns |          4.09 ns |      3.94 ns |                    23× faster |                    2.9× faster |                   same |
| uint32_t: Lookup hit in 100                  |            1.34 ns |             1.29 ns |          1.48 ns |       1.5 ns |                   1.1× slower |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 10 000               |             1.9 ns |             1.42 ns |          1.62 ns |      1.66 ns |                   1.1× faster |                    1.2× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            13.3 ns |             2.24 ns |          2.78 ns |      3.37 ns |                   4.0× faster |                    1.5× slower |            1.2× faster |
| uint32_t: Lookup miss in 100                 |            1.24 ns |             1.57 ns |          1.13 ns |      1.12 ns |                   1.1× faster |                    1.4× faster |                   same |
| uint32_t: Lookup miss in 10 000              |               2 ns |              1.4 ns |          1.21 ns |      1.15 ns |                   1.7× faster |                    1.2× faster |            1.1× slower |
| uint32_t: Lookup miss in 1 000 000           |            16.9 ns |             1.99 ns |          2.05 ns |       1.8 ns |                   9.4× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup then compute in 100         |            17.7 ns |             17.7 ns |          17.7 ns |      17.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            17.7 ns |             17.7 ns |          17.7 ns |      17.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            45.3 ns |             17.7 ns |          17.7 ns |        18 ns |                   2.5× faster |                           same |                   same |
| uint32_t: Erase + insert in 100              |            16.3 ns |             7.76 ns |          5.48 ns |      5.41 ns |                   3.0× faster |                    1.4× faster |                   same |
| uint32_t: Erase + insert in 10 000           |            31.5 ns |             25.4 ns |          3.77 ns |      4.28 ns |                   7.4× faster |                    6.0× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             110 ns |             27.3 ns |          8.13 ns |      8.52 ns |                    13× faster |                    3.2× faster |                   same |
| uint32_t: Lookup hit in 36 400, new          |            3.68 ns |             1.51 ns |          1.68 ns |      1.81 ns |                   2.0× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            3.26 ns |             1.66 ns |          1.66 ns |      1.73 ns |                   1.9× faster |                           same |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            13.3 ns |             2.27 ns |          2.98 ns |      3.68 ns |                   3.6× faster |                    1.6× slower |            1.2× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            13.2 ns |              2.5 ns |          4.26 ns |      5.13 ns |                   2.6× faster |                    2.1× slower |            1.2× faster |
| uint32_t: Lookup miss in 36 400, new         |            2.83 ns |             1.61 ns |          1.48 ns |       1.7 ns |                   1.7× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            2.77 ns |             2.11 ns |          1.61 ns |         2 ns |                   1.4× faster |                    1.1× faster |            1.2× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            20.9 ns |             2.43 ns |          2.47 ns |      2.25 ns |                   9.3× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup miss in 1 165 000, churned  |            19.5 ns |             4.48 ns |          4.31 ns |      4.19 ns |                   4.7× faster |                    1.1× faster |                   same |
| uint32_t: Iterate 100                        |            0.52 ns |             0.32 ns |          1.24 ns |      0.29 ns |                   1.8× faster |                    1.1× faster |            4.3× slower |
| uint32_t: Iterate 10 000                     |            1.96 ns |             0.71 ns |          1.07 ns |      0.24 ns |                   8.3× faster |                    3.0× faster |            4.5× slower |
| uint32_t: Iterate 1 000 000                  |            19.4 ns |             4.29 ns |          1.36 ns |      0.24 ns |                    80× faster |                     18× faster |            5.7× slower |
| std::string: Build 100                       |            26.1 ns |             20.4 ns |                  |      18.9 ns |                   1.4× faster |                    1.1× faster |                        |
| std::string: Build 10 000                    |            40.7 ns |             34.7 ns |                  |        28 ns |                   1.5× faster |                    1.2× faster |                        |
| std::string: Build 1 000 000                 |             208 ns |             69.9 ns |                  |      32.6 ns |                   6.4× faster |                    2.1× faster |                        |
| std::string: Lookup hit in 100               |            6.61 ns |             5.01 ns |                  |      6.47 ns |                          same |                    1.3× slower |                        |
| std::string: Lookup hit in 10 000            |            10.2 ns |             6.62 ns |                  |      9.44 ns |                   1.1× faster |                    1.4× slower |                        |
| std::string: Lookup hit in 1 000 000         |              94 ns |             47.5 ns |                  |      76.1 ns |                   1.2× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 100              |            3.61 ns |             2.74 ns |                  |      3.65 ns |                          same |                    1.3× slower |                        |
| std::string: Lookup miss in 10 000           |            5.75 ns |             3.39 ns |                  |      4.79 ns |                   1.2× faster |                    1.4× slower |                        |
| std::string: Lookup miss in 1 000 000        |              49 ns |             13.1 ns |                  |      16.6 ns |                   3.0× faster |                    1.3× slower |                        |
| std::string: Erase + insert in 100 000       |            93.5 ns |             94.3 ns |                  |      42.2 ns |                   2.2× faster |                    2.2× faster |                        |
| Complex values: Build 100 000                |              78 ns |             52.1 ns |          54.1 ns |      41.9 ns |                   1.9× faster |                    1.2× faster |            1.3× slower |
| Complex values: Erase + insert in 100 000    |             100 ns |             84.6 ns |          52.9 ns |      48.2 ns |                   2.1× faster |                    1.8× faster |            1.1× slower |
| uint32_t set: Insert 1 000, erase half       |            16.5 ns |              6.2 ns |          5.36 ns |      5.31 ns |                   3.1× faster |                    1.2× faster |                   same |
| uint32_t set: Insert 100 000, erase half     |            28.8 ns |             9.98 ns |          6.93 ns |      5.38 ns |                   5.4× faster |                    1.9× faster |            1.3× slower |

</details>

<details><summary>SmallHashMap (time per map), Apple Clang 21 on Apple M5 Pro</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |             735 ns |              392 ns |           248 ns |       264 ns |                                   177 ns |                        4.1× faster |
| uint32_t: 90 % small |             366 ns |              177 ns |           137 ns |       143 ns |                                  77.5 ns |                        4.7× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 21 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            31.7 ns |             11.6 ns |          7.57 ns |      9.49 ns |                   3.3× faster |                    1.2× faster |            1.3× faster |
| uint32_t: Build 10 000                       |            45.9 ns |             12.3 ns |          12.4 ns |      11.7 ns |                   3.9× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Build 1 000 000                    |             151 ns |             18.4 ns |          14.6 ns |      17.3 ns |                   8.7× faster |                    1.1× faster |            1.2× faster |
| uint32_t: Build 100 from a vector            |            32.7 ns |              7.7 ns |          4.19 ns |      3.81 ns |                   8.6× faster |                    2.0× faster |            1.1× slower |
| uint32_t: Build 10 000 from a vector         |            47.5 ns |             5.01 ns |          5.54 ns |      5.23 ns |                   9.1× faster |                           same |            1.1× slower |
| uint32_t: Build 1 000 000 from a vector      |             154 ns |             12.6 ns |          5.49 ns |      4.47 ns |                    34× faster |                    2.8× faster |            1.2× slower |
| uint32_t: Build 100 from a FlatHashMap       |            33.6 ns |             11.6 ns |          6.83 ns |      6.69 ns |                   5.0× faster |                    1.7× faster |                   same |
| uint32_t: Build 10 000 from a FlatHashMap    |            49.8 ns |             14.4 ns |          7.12 ns |         7 ns |                   7.1× faster |                    2.1× faster |                   same |
| uint32_t: Build 1 000 000 from a FlatHashMap |             157 ns |             19.8 ns |          7.58 ns |       7.5 ns |                    21× faster |                    2.6× faster |                   same |
| uint32_t: Lookup hit in 100                  |            5.52 ns |             2.24 ns |          2.45 ns |      2.53 ns |                   2.2× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 10 000               |            4.97 ns |             2.35 ns |          2.63 ns |      2.79 ns |                   1.8× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 000 000            |            16.1 ns |             7.15 ns |          8.58 ns |      11.6 ns |                   1.4× faster |                    1.6× slower |            1.4× faster |
| uint32_t: Lookup miss in 100                 |            7.22 ns |             2.14 ns |          2.04 ns |      1.91 ns |                   3.8× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup miss in 10 000              |            10.3 ns |             2.28 ns |          2.14 ns |      2.08 ns |                   4.9× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 1 000 000           |            24.5 ns |             4.78 ns |          6.43 ns |      6.05 ns |                   4.1× faster |                    1.3× slower |            1.1× slower |
| uint32_t: Lookup then compute in 100         |            16.5 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.7 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            69.4 ns |             23.6 ns |          23.4 ns |      32.1 ns |                   2.2× faster |                    1.4× slower |            1.4× faster |
| uint32_t: Erase + insert in 100              |            23.9 ns |             16.7 ns |          9.58 ns |      10.2 ns |                   2.3× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            42.1 ns |             39.3 ns |          7.74 ns |      9.21 ns |                   4.6× faster |                    4.3× faster |            1.2× faster |
| uint32_t: Erase + insert in 1 000 000        |             163 ns |             59.6 ns |          26.5 ns |      29.8 ns |                   5.5× faster |                    2.0× faster |            1.1× faster |
| uint32_t: Lookup hit in 36 400, new          |            9.76 ns |             2.73 ns |          2.99 ns |      3.35 ns |                   2.9× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            9.87 ns |             2.87 ns |          4.23 ns |      5.18 ns |                   1.9× faster |                    1.8× slower |            1.2× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            21.6 ns |             7.29 ns |          9.27 ns |        13 ns |                   1.7× faster |                    1.8× slower |            1.4× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            21.2 ns |             7.41 ns |          11.6 ns |      14.5 ns |                   1.5× faster |                    2.0× slower |            1.2× faster |
| uint32_t: Lookup miss in 36 400, new         |            13.7 ns |             2.54 ns |          2.62 ns |      2.68 ns |                   5.1× faster |                    1.1× slower |                   same |
| uint32_t: Lookup miss in 36 400, churned     |            13.9 ns |             5.72 ns |          4.24 ns |      4.46 ns |                   3.1× faster |                    1.3× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            29.1 ns |             5.42 ns |          6.96 ns |      6.95 ns |                   4.2× faster |                    1.3× slower |                   same |
| uint32_t: Lookup miss in 1 165 000, churned  |            28.2 ns |             8.14 ns |          8.74 ns |      9.23 ns |                   3.1× faster |                    1.1× slower |            1.1× faster |
| uint32_t: Iterate 100                        |            1.07 ns |             0.82 ns |           2.1 ns |      0.42 ns |                   2.5× faster |                    1.9× faster |            4.9× slower |
| uint32_t: Iterate 10 000                     |            3.16 ns |             1.03 ns |          2.44 ns |      0.41 ns |                   7.7× faster |                    2.5× faster |            6.0× slower |
| uint32_t: Iterate 1 000 000                  |            31.6 ns |             5.23 ns |           2.3 ns |      0.41 ns |                    77× faster |                     13× faster |            5.6× slower |
| std::string: Build 100                       |            71.4 ns |             48.4 ns |                  |      41.7 ns |                   1.7× faster |                    1.2× faster |                        |
| std::string: Build 10 000                    |            98.6 ns |             76.6 ns |                  |      57.1 ns |                   1.7× faster |                    1.3× faster |                        |
| std::string: Build 1 000 000                 |             427 ns |              213 ns |                  |      84.9 ns |                   5.0× faster |                    2.5× faster |                        |
| std::string: Lookup hit in 100               |            16.7 ns |             8.82 ns |                  |      15.1 ns |                   1.1× faster |                    1.7× slower |                        |
| std::string: Lookup hit in 10 000            |            28.7 ns |             14.2 ns |                  |      22.1 ns |                   1.3× faster |                    1.6× slower |                        |
| std::string: Lookup hit in 1 000 000         |             205 ns |              122 ns |                  |       202 ns |                          same |                    1.7× slower |                        |
| std::string: Lookup miss in 100              |            13.7 ns |             5.67 ns |                  |      9.84 ns |                   1.4× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 10 000           |              32 ns |             7.76 ns |                  |      14.9 ns |                   2.1× faster |                    1.9× slower |                        |
| std::string: Lookup miss in 1 000 000        |             180 ns |             46.1 ns |                  |      74.7 ns |                   2.4× faster |                    1.6× slower |                        |
| std::string: Erase + insert in 100 000       |             214 ns |              164 ns |                  |        59 ns |                   3.6× faster |                    2.8× faster |                        |
| Complex values: Build 100 000                |             331 ns |              139 ns |           157 ns |      92.4 ns |                   3.6× faster |                    1.5× faster |            1.7× slower |
| Complex values: Erase + insert in 100 000    |             181 ns |              128 ns |          78.5 ns |      59.4 ns |                   3.0× faster |                    2.2× faster |            1.3× slower |
| uint32_t set: Insert 1 000, erase half       |            31.4 ns |             15.7 ns |          9.26 ns |      9.45 ns |                   3.3× faster |                    1.7× faster |                   same |
| uint32_t set: Insert 100 000, erase half     |            69.4 ns |             15.8 ns |          12.7 ns |      10.9 ns |                   6.4× faster |                    1.5× faster |            1.2× slower |

</details>

<details><summary>SmallHashMap (time per map), Clang 21 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.07 µs |              589 ns |           368 ns |       390 ns |                                   274 ns |                        3.9× faster |
| uint32_t: 90 % small |             440 ns |              279 ns |           204 ns |       217 ns |                                   118 ns |                        3.7× faster |

</details>

<details><summary>Hash maps (time per operation or element), GCC 15 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            35.2 ns |             12.3 ns |          7.56 ns |      9.61 ns |                   3.7× faster |                    1.3× faster |            1.3× faster |
| uint32_t: Build 10 000                       |            48.9 ns |             13.3 ns |          11.1 ns |      10.1 ns |                   4.9× faster |                    1.3× faster |            1.1× slower |
| uint32_t: Build 1 000 000                    |             152 ns |             19.6 ns |          15.3 ns |      16.7 ns |                   9.1× faster |                    1.2× faster |            1.1× faster |
| uint32_t: Build 100 from a vector            |            33.3 ns |             7.42 ns |          4.25 ns |      3.54 ns |                   9.4× faster |                    2.1× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            47.4 ns |             8.63 ns |          3.62 ns |      2.88 ns |                    16× faster |                    3.0× faster |            1.3× slower |
| uint32_t: Build 1 000 000 from a vector      |             149 ns |             12.3 ns |          5.36 ns |      4.38 ns |                    34× faster |                    2.8× faster |            1.2× slower |
| uint32_t: Build 100 from a FlatHashMap       |            33.7 ns |             12.6 ns |          6.75 ns |      5.97 ns |                   5.6× faster |                    2.1× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            50.4 ns |             15.2 ns |           6.9 ns |      6.23 ns |                   8.1× faster |                    2.4× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             154 ns |             19.7 ns |          7.03 ns |      6.95 ns |                    22× faster |                    2.8× faster |                   same |
| uint32_t: Lookup hit in 100                  |            5.52 ns |             2.33 ns |          2.39 ns |      2.45 ns |                   2.3× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 10 000               |            4.96 ns |             2.34 ns |          2.56 ns |      2.79 ns |                   1.8× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 000 000            |            15.9 ns |             6.93 ns |          8.08 ns |      10.5 ns |                   1.5× faster |                    1.5× slower |            1.3× faster |
| uint32_t: Lookup miss in 100                 |            7.22 ns |             1.96 ns |          1.92 ns |      1.99 ns |                   3.6× faster |                           same |                   same |
| uint32_t: Lookup miss in 10 000              |            8.41 ns |              2.7 ns |          2.03 ns |      2.14 ns |                   3.9× faster |                    1.3× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 000 000           |            25.3 ns |             4.49 ns |          6.05 ns |      5.98 ns |                   4.2× faster |                    1.3× slower |                   same |
| uint32_t: Lookup then compute in 100         |            16.5 ns |             16.7 ns |          16.6 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            16.6 ns |             16.7 ns |          16.7 ns |      16.7 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            72.1 ns |             24.1 ns |          23.2 ns |      31.7 ns |                   2.3× faster |                    1.3× slower |            1.4× faster |
| uint32_t: Erase + insert in 100              |            26.8 ns |             14.6 ns |          9.22 ns |      10.3 ns |                   2.6× faster |                    1.4× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            45.9 ns |             40.8 ns |           7.6 ns |      9.85 ns |                   4.7× faster |                    4.1× faster |            1.3× faster |
| uint32_t: Erase + insert in 1 000 000        |             175 ns |             54.9 ns |          26.3 ns |      30.2 ns |                   5.8× faster |                    1.8× faster |            1.1× faster |
| uint32_t: Lookup hit in 36 400, new          |             9.9 ns |              2.7 ns |          2.93 ns |      3.07 ns |                   3.2× faster |                    1.1× slower |                   same |
| uint32_t: Lookup hit in 36 400, churned      |            9.87 ns |             2.73 ns |          4.41 ns |      4.62 ns |                   2.1× faster |                    1.7× slower |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            25.6 ns |             7.65 ns |          8.74 ns |      12.1 ns |                   2.1× faster |                    1.6× slower |            1.4× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            26.3 ns |             7.95 ns |          11.1 ns |      13.8 ns |                   1.9× faster |                    1.7× slower |            1.2× faster |
| uint32_t: Lookup miss in 36 400, new         |              13 ns |             2.73 ns |          2.46 ns |      2.87 ns |                   4.5× faster |                    1.1× slower |            1.2× faster |
| uint32_t: Lookup miss in 36 400, churned     |            13.2 ns |             5.32 ns |          4.09 ns |      4.92 ns |                   2.7× faster |                    1.1× faster |            1.2× faster |
| uint32_t: Lookup miss in 1 165 000, new      |              32 ns |             5.43 ns |           6.4 ns |      6.88 ns |                   4.7× faster |                    1.3× slower |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            30.4 ns |             7.83 ns |          8.07 ns |      9.14 ns |                   3.3× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Iterate 100                        |            1.05 ns |             0.82 ns |          2.24 ns |      0.42 ns |                   2.5× faster |                    2.0× faster |            5.4× slower |
| uint32_t: Iterate 10 000                     |            3.06 ns |             0.95 ns |          2.57 ns |      0.49 ns |                   6.3× faster |                    2.0× faster |            5.3× slower |
| uint32_t: Iterate 1 000 000                  |            29.9 ns |             5.24 ns |          2.41 ns |       0.4 ns |                    74× faster |                     13× faster |            6.0× slower |
| std::string: Build 100                       |            70.3 ns |             48.3 ns |                  |      39.8 ns |                   1.8× faster |                    1.2× faster |                        |
| std::string: Build 10 000                    |            98.6 ns |               75 ns |                  |      54.5 ns |                   1.8× faster |                    1.4× faster |                        |
| std::string: Build 1 000 000                 |             380 ns |              182 ns |                  |      84.6 ns |                   4.5× faster |                    2.2× faster |                        |
| std::string: Lookup hit in 100               |            16.7 ns |             13.6 ns |                  |        15 ns |                   1.1× faster |                    1.1× slower |                        |
| std::string: Lookup hit in 10 000            |            29.7 ns |             15.5 ns |                  |      22.7 ns |                   1.3× faster |                    1.5× slower |                        |
| std::string: Lookup hit in 1 000 000         |             202 ns |              135 ns |                  |       193 ns |                          same |                    1.4× slower |                        |
| std::string: Lookup miss in 100              |            13.3 ns |             4.82 ns |                  |       8.7 ns |                   1.5× faster |                    1.8× slower |                        |
| std::string: Lookup miss in 10 000           |            27.3 ns |             7.12 ns |                  |      14.4 ns |                   1.9× faster |                    2.0× slower |                        |
| std::string: Lookup miss in 1 000 000        |             174 ns |             47.2 ns |                  |      71.4 ns |                   2.4× faster |                    1.5× slower |                        |
| std::string: Erase + insert in 100 000       |             203 ns |              159 ns |                  |      56.2 ns |                   3.6× faster |                    2.8× faster |                        |
| Complex values: Build 100 000                |             336 ns |              143 ns |           134 ns |       104 ns |                   3.2× faster |                    1.4× faster |            1.3× slower |
| Complex values: Erase + insert in 100 000    |             228 ns |              136 ns |          78.1 ns |      60.6 ns |                   3.8× faster |                    2.3× faster |            1.3× slower |
| uint32_t set: Insert 1 000, erase half       |            31.6 ns |             16.9 ns |          9.06 ns |      9.64 ns |                   3.3× faster |                    1.8× faster |            1.1× faster |
| uint32_t set: Insert 100 000, erase half     |            67.6 ns |             16.2 ns |          13.1 ns |      11.2 ns |                   6.1× faster |                    1.5× faster |            1.2× slower |

</details>

<details><summary>SmallHashMap (time per map), GCC 15 on Google Axion (Neoverse V2) (L2 2 MiB, L3 80 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.23 µs |              627 ns |           338 ns |       347 ns |                                   267 ns |                        4.6× faster |
| uint32_t: 90 % small |             540 ns |              298 ns |           186 ns |       189 ns |                                   121 ns |                        4.4× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            78.6 ns |             16.6 ns |            13 ns |      19.3 ns |                   4.1× faster |                    1.2× slower |            1.5× faster |
| uint32_t: Build 10 000                       |            89.1 ns |             13.9 ns |          19.5 ns |        17 ns |                   5.2× faster |                    1.2× slower |            1.1× slower |
| uint32_t: Build 1 000 000                    |             250 ns |             33.6 ns |          34.3 ns |      29.9 ns |                   8.4× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Build 100 from a vector            |            73.9 ns |              8.5 ns |          7.72 ns |      7.61 ns |                   9.7× faster |                    1.1× faster |                   same |
| uint32_t: Build 10 000 from a vector         |            90.7 ns |             7.25 ns |          7.46 ns |      7.32 ns |                    12× faster |                           same |                   same |
| uint32_t: Build 1 000 000 from a vector      |             248 ns |             36.4 ns |          13.9 ns |      10.6 ns |                    23× faster |                    3.4× faster |            1.3× slower |
| uint32_t: Build 100 from a FlatHashMap       |            85.4 ns |               20 ns |          10.5 ns |      9.77 ns |                   8.7× faster |                    2.0× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            91.8 ns |             19.2 ns |            11 ns |        10 ns |                   9.2× faster |                    1.9× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             253 ns |             41.9 ns |          19.7 ns |      15.8 ns |                    16× faster |                    2.6× faster |            1.2× slower |
| uint32_t: Lookup hit in 100                  |            2.58 ns |             2.75 ns |          4.58 ns |      4.33 ns |                   1.7× slower |                    1.6× slower |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            7.97 ns |             3.04 ns |           5.3 ns |      5.42 ns |                   1.5× faster |                    1.8× slower |                   same |
| uint32_t: Lookup hit in 1 000 000            |            44.6 ns |             14.3 ns |          20.7 ns |      29.3 ns |                   1.5× faster |                    2.0× slower |            1.4× faster |
| uint32_t: Lookup miss in 100                 |            1.89 ns |             2.72 ns |          4.27 ns |      4.21 ns |                   2.2× slower |                    1.5× slower |                   same |
| uint32_t: Lookup miss in 10 000              |            10.4 ns |              3.4 ns |          4.43 ns |      4.57 ns |                   2.3× faster |                    1.3× slower |                   same |
| uint32_t: Lookup miss in 1 000 000           |            37.9 ns |             8.63 ns |          8.89 ns |      13.6 ns |                   2.8× faster |                    1.6× slower |            1.5× faster |
| uint32_t: Lookup then compute in 100         |            20.5 ns |             20.7 ns |          20.8 ns |      20.8 ns |                          same |                           same |                   same |
| uint32_t: Lookup then compute in 10 000      |            26.4 ns |             20.7 ns |          21.3 ns |      21.8 ns |                   1.2× faster |                    1.1× slower |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            95.9 ns |             41.6 ns |          40.4 ns |      62.3 ns |                   1.5× faster |                    1.5× slower |            1.5× faster |
| uint32_t: Erase + insert in 100              |            65.7 ns |             18.3 ns |          14.2 ns |      15.6 ns |                   4.2× faster |                    1.2× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            89.3 ns |             44.5 ns |          15.3 ns |      16.5 ns |                   5.4× faster |                    2.7× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |             281 ns |             79.1 ns |          56.8 ns |      46.2 ns |                   6.1× faster |                    1.7× faster |            1.2× slower |
| uint32_t: Lookup hit in 36 400, new          |              10 ns |             3.77 ns |          7.25 ns |      8.07 ns |                   1.2× faster |                    2.1× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |            10.2 ns |             3.76 ns |          9.01 ns |      10.1 ns |                          same |                    2.7× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            39.7 ns |             14.1 ns |          21.5 ns |      30.7 ns |                   1.3× faster |                    2.2× slower |            1.4× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            39.2 ns |               14 ns |          23.5 ns |      33.2 ns |                   1.2× faster |                    2.4× slower |            1.4× faster |
| uint32_t: Lookup miss in 36 400, new         |            10.3 ns |             3.85 ns |           5.4 ns |      5.81 ns |                   1.8× faster |                    1.5× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            10.4 ns |             9.07 ns |          8.12 ns |      8.93 ns |                   1.2× faster |                           same |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            29.7 ns |             8.77 ns |          10.5 ns |      14.1 ns |                   2.1× faster |                    1.6× slower |            1.3× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |            30.1 ns |             13.7 ns |          13.2 ns |      17.9 ns |                   1.7× faster |                    1.3× slower |            1.4× faster |
| uint32_t: Iterate 100                        |            1.16 ns |              0.7 ns |          1.74 ns |      0.57 ns |                   2.0× faster |                    1.2× faster |            3.0× slower |
| uint32_t: Iterate 10 000                     |            4.44 ns |             2.99 ns |          2.41 ns |      0.51 ns |                   8.7× faster |                    5.8× faster |            4.7× slower |
| uint32_t: Iterate 1 000 000                  |            37.8 ns |             6.68 ns |          2.31 ns |      0.55 ns |                    68× faster |                     12× faster |            4.2× slower |
| std::string: Build 100                       |             185 ns |              100 ns |                  |       122 ns |                   1.5× faster |                    1.2× slower |                        |
| std::string: Build 10 000                    |             306 ns |              116 ns |                  |       123 ns |                   2.5× faster |                    1.1× slower |                        |
| std::string: Build 1 000 000                 |             588 ns |              422 ns |                  |       208 ns |                   2.8× faster |                    2.0× faster |                        |
| std::string: Lookup hit in 100               |            27.7 ns |             15.3 ns |                  |      28.8 ns |                          same |                    1.9× slower |                        |
| std::string: Lookup hit in 10 000            |            55.7 ns |               30 ns |                  |      53.5 ns |                          same |                    1.8× slower |                        |
| std::string: Lookup hit in 1 000 000         |             283 ns |              162 ns |                  |       255 ns |                   1.1× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 100              |            16.8 ns |             7.75 ns |                  |      21.9 ns |                   1.3× slower |                    2.8× slower |                        |
| std::string: Lookup miss in 10 000           |            42.2 ns |             15.7 ns |                  |      32.5 ns |                   1.3× faster |                    2.1× slower |                        |
| std::string: Lookup miss in 1 000 000        |             164 ns |             69.9 ns |                  |       110 ns |                   1.5× faster |                    1.6× slower |                        |
| std::string: Erase + insert in 100 000       |             329 ns |              309 ns |                  |       183 ns |                   1.8× faster |                    1.7× faster |                        |
| Complex values: Build 100 000                |            2.39 µs |             2.46 µs |           2.3 µs |      2.16 µs |                   1.1× faster |                    1.1× faster |            1.1× slower |
| Complex values: Erase + insert in 100 000    |             331 ns |              269 ns |           252 ns |       211 ns |                   1.6× faster |                    1.3× faster |            1.2× slower |
| uint32_t set: Insert 1 000, erase half       |            64.6 ns |             16.7 ns |          16.1 ns |      16.4 ns |                   3.9× faster |                           same |                   same |
| uint32_t set: Insert 100 000, erase half     |             110 ns |             19.1 ns |          28.5 ns |      29.5 ns |                   3.7× faster |                    1.6× slower |                   same |

</details>

<details><summary>SmallHashMap (time per map), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.69 µs |              881 ns |           595 ns |       706 ns |                                   533 ns |                        3.2× faster |
| uint32_t: 90 % small |               1 µs |              430 ns |           321 ns |       510 ns |                                   179 ns |                        5.6× faster |

</details>

<details><summary>Hash maps (time per operation or element), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            74.1 ns |             27.8 ns |          22.3 ns |      21.3 ns |                   3.5× faster |                    1.3× faster |                   same |
| uint32_t: Build 10 000                       |            93.6 ns |             22.3 ns |          29.1 ns |      23.5 ns |                   4.0× faster |                    1.1× slower |            1.2× slower |
| uint32_t: Build 1 000 000                    |             263 ns |             46.7 ns |          41.4 ns |      36.4 ns |                   7.2× faster |                    1.3× faster |            1.1× slower |
| uint32_t: Build 100 from a vector            |            77.9 ns |             17.6 ns |          8.18 ns |      7.91 ns |                   9.8× faster |                    2.2× faster |                   same |
| uint32_t: Build 10 000 from a vector         |            88.1 ns |               15 ns |          8.33 ns |      7.03 ns |                    13× faster |                    2.1× faster |            1.2× slower |
| uint32_t: Build 1 000 000 from a vector      |             260 ns |               72 ns |          13.5 ns |      11.7 ns |                    22× faster |                    6.2× faster |            1.2× slower |
| uint32_t: Build 100 from a FlatHashMap       |            81.6 ns |             28.3 ns |          17.5 ns |        15 ns |                   5.4× faster |                    1.9× faster |            1.2× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            95.5 ns |             25.1 ns |          16.7 ns |      15.4 ns |                   6.2× faster |                    1.6× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             267 ns |             53.5 ns |          20.5 ns |      16.3 ns |                    16× faster |                    3.3× faster |            1.3× slower |
| uint32_t: Lookup hit in 100                  |            3.25 ns |             6.22 ns |          6.58 ns |      6.38 ns |                   2.0× slower |                           same |                   same |
| uint32_t: Lookup hit in 10 000               |            10.2 ns |             6.02 ns |          7.32 ns |      6.61 ns |                   1.5× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup hit in 1 000 000            |            50.3 ns |             28.2 ns |          25.8 ns |      35.1 ns |                   1.4× faster |                    1.2× slower |            1.4× faster |
| uint32_t: Lookup miss in 100                 |            2.44 ns |             5.97 ns |          5.48 ns |      5.44 ns |                   2.2× slower |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 10 000              |            11.3 ns |             6.74 ns |             6 ns |      5.96 ns |                   1.9× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 1 000 000           |              40 ns |             11.8 ns |          11.6 ns |      16.3 ns |                   2.5× faster |                    1.4× slower |            1.4× faster |
| uint32_t: Lookup then compute in 100         |            22.9 ns |             21.6 ns |          23.5 ns |      24.1 ns |                   1.1× slower |                    1.1× slower |                   same |
| uint32_t: Lookup then compute in 10 000      |            34.5 ns |             22.3 ns |          26.7 ns |      27.5 ns |                   1.3× faster |                    1.2× slower |                   same |
| uint32_t: Lookup then compute in 1 000 000   |             134 ns |             47.4 ns |          48.4 ns |      72.3 ns |                   1.9× faster |                    1.5× slower |            1.5× faster |
| uint32_t: Erase + insert in 100              |            72.8 ns |             30.6 ns |          17.7 ns |      19.1 ns |                   3.8× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            93.1 ns |             48.2 ns |          17.5 ns |      21.6 ns |                   4.3× faster |                    2.2× faster |            1.2× faster |
| uint32_t: Erase + insert in 1 000 000        |             298 ns |             86.6 ns |          60.4 ns |      55.9 ns |                   5.3× faster |                    1.6× faster |            1.1× slower |
| uint32_t: Lookup hit in 36 400, new          |            11.7 ns |             7.66 ns |           9.3 ns |      10.1 ns |                   1.2× faster |                    1.3× slower |            1.1× faster |
| uint32_t: Lookup hit in 36 400, churned      |              12 ns |              7.6 ns |          11.3 ns |        13 ns |                   1.1× slower |                    1.7× slower |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, new       |            46.7 ns |             27.3 ns |          28.4 ns |        39 ns |                   1.2× faster |                    1.4× slower |            1.4× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            48.1 ns |             27.3 ns |          29.2 ns |      43.7 ns |                   1.1× faster |                    1.6× slower |            1.5× faster |
| uint32_t: Lookup miss in 36 400, new         |            12.4 ns |             6.72 ns |          7.14 ns |      8.07 ns |                   1.5× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, churned     |            11.8 ns |               12 ns |          10.7 ns |      11.4 ns |                          same |                    1.1× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |            35.4 ns |             12.2 ns |            13 ns |      16.8 ns |                   2.1× faster |                    1.4× slower |            1.3× faster |
| uint32_t: Lookup miss in 1 165 000, churned  |              33 ns |             21.6 ns |          17.3 ns |      23.9 ns |                   1.4× faster |                    1.1× slower |            1.4× faster |
| uint32_t: Iterate 100                        |            1.14 ns |             0.94 ns |          2.25 ns |      0.66 ns |                   1.7× faster |                    1.4× faster |            3.4× slower |
| uint32_t: Iterate 10 000                     |             4.7 ns |             4.55 ns |           2.9 ns |      0.53 ns |                   8.9× faster |                    8.6× faster |            5.5× slower |
| uint32_t: Iterate 1 000 000                  |              39 ns |             6.91 ns |          2.57 ns |      0.61 ns |                    64× faster |                     11× faster |            4.2× slower |
| std::string: Build 100                       |             206 ns |              136 ns |                  |       140 ns |                   1.5× faster |                           same |                        |
| std::string: Build 10 000                    |             317 ns |              162 ns |                  |       133 ns |                   2.4× faster |                    1.2× faster |                        |
| std::string: Build 1 000 000                 |             612 ns |              452 ns |                  |       219 ns |                   2.8× faster |                    2.1× faster |                        |
| std::string: Lookup hit in 100               |              31 ns |             21.4 ns |                  |      35.6 ns |                   1.1× slower |                    1.7× slower |                        |
| std::string: Lookup hit in 10 000            |              65 ns |             47.3 ns |                  |      58.2 ns |                   1.1× faster |                    1.2× slower |                        |
| std::string: Lookup hit in 1 000 000         |             320 ns |              193 ns |                  |       273 ns |                   1.2× faster |                    1.4× slower |                        |
| std::string: Lookup miss in 100              |            22.4 ns |             11.5 ns |                  |        26 ns |                   1.2× slower |                    2.3× slower |                        |
| std::string: Lookup miss in 10 000           |            52.1 ns |             20.5 ns |                  |      38.9 ns |                   1.3× faster |                    1.9× slower |                        |
| std::string: Lookup miss in 1 000 000        |             208 ns |             86.1 ns |                  |       117 ns |                   1.8× faster |                    1.4× slower |                        |
| std::string: Erase + insert in 100 000       |             346 ns |              375 ns |                  |       199 ns |                   1.7× faster |                    1.9× faster |                        |
| Complex values: Build 100 000                |            2.45 µs |              2.5 µs |          2.34 µs |      2.21 µs |                   1.1× faster |                    1.1× faster |            1.1× slower |
| Complex values: Erase + insert in 100 000    |             347 ns |              291 ns |           262 ns |       249 ns |                   1.4× faster |                    1.2× faster |            1.1× slower |
| uint32_t set: Insert 1 000, erase half       |            70.3 ns |             25.5 ns |          23.8 ns |      19.8 ns |                   3.6× faster |                    1.3× faster |            1.2× slower |
| uint32_t set: Insert 100 000, erase half     |             124 ns |             29.8 ns |          40.2 ns |      31.6 ns |                   3.9× faster |                    1.1× slower |            1.3× slower |

</details>

<details><summary>SmallHashMap (time per map), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            2.03 µs |             1.11 µs |          1.36 µs |      1.03 µs |                                   732 ns |                        2.8× faster |
| uint32_t: 90 % small |            1.22 µs |              587 ns |           992 ns |       641 ns |                                   265 ns |                        4.6× faster |

</details>

<details><summary>Hash maps (time per operation or element), Clang 21 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            26.4 ns |             10.4 ns |          6.03 ns |       6.5 ns |                   4.1× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Build 10 000                       |              46 ns |             14.9 ns |          16.1 ns |        14 ns |                   3.3× faster |                    1.1× faster |            1.2× slower |
| uint32_t: Build 1 000 000                    |             123 ns |             35.7 ns |          19.1 ns |      17.7 ns |                   7.0× faster |                    2.0× faster |            1.1× slower |
| uint32_t: Build 100 from a vector            |            26.9 ns |              7.3 ns |          3.52 ns |      2.99 ns |                   9.0× faster |                    2.4× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |              46 ns |             8.82 ns |          3.54 ns |      5.72 ns |                   8.0× faster |                    1.5× faster |            1.6× faster |
| uint32_t: Build 1 000 000 from a vector      |             137 ns |             18.3 ns |          5.45 ns |      8.29 ns |                    17× faster |                    2.2× faster |            1.5× faster |
| uint32_t: Build 100 from a FlatHashMap       |            26.6 ns |             10.7 ns |          5.31 ns |      4.78 ns |                   5.6× faster |                    2.2× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            49.7 ns |             13.9 ns |          5.84 ns |      5.37 ns |                   9.2× faster |                    2.6× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             143 ns |               26 ns |          8.29 ns |       7.3 ns |                    20× faster |                    3.6× faster |            1.1× slower |
| uint32_t: Lookup hit in 100                  |            2.15 ns |             1.89 ns |          1.97 ns |      1.74 ns |                   1.2× faster |                    1.1× faster |            1.1× slower |
| uint32_t: Lookup hit in 10 000               |            3.28 ns |             2.15 ns |          2.53 ns |      2.29 ns |                   1.4× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup hit in 1 000 000            |            17.6 ns |             5.95 ns |           8.1 ns |      8.15 ns |                   2.2× faster |                    1.4× slower |                   same |
| uint32_t: Lookup miss in 100                 |            2.85 ns |             2.12 ns |          1.95 ns |       1.9 ns |                   1.5× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 10 000              |            11.2 ns |             2.26 ns |          2.14 ns |      2.26 ns |                   5.0× faster |                           same |            1.1× faster |
| uint32_t: Lookup miss in 1 000 000           |            25.5 ns |             5.25 ns |           5.9 ns |      5.43 ns |                   4.7× faster |                           same |            1.1× slower |
| uint32_t: Lookup then compute in 100         |            20.6 ns |             22.8 ns |          20.5 ns |      20.5 ns |                          same |                    1.1× faster |                   same |
| uint32_t: Lookup then compute in 10 000      |            21.3 ns |             22.5 ns |          20.7 ns |      20.5 ns |                          same |                    1.1× faster |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            72.5 ns |             37.8 ns |            25 ns |      34.4 ns |                   2.1× faster |                    1.1× faster |            1.4× faster |
| uint32_t: Erase + insert in 100              |            14.5 ns |             14.9 ns |           7.8 ns |      8.25 ns |                   1.8× faster |                    1.8× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            45.1 ns |             41.8 ns |           7.7 ns |      7.94 ns |                   5.7× faster |                    5.3× faster |                   same |
| uint32_t: Erase + insert in 1 000 000        |            86.6 ns |             50.2 ns |          21.9 ns |      22.7 ns |                   3.8× faster |                    2.2× faster |                   same |
| uint32_t: Lookup hit in 36 400, new          |            10.3 ns |             2.46 ns |          2.88 ns |      2.64 ns |                   3.9× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup hit in 36 400, churned      |            10.1 ns |             2.47 ns |          4.45 ns |       4.1 ns |                   2.5× faster |                    1.7× slower |            1.1× slower |
| uint32_t: Lookup hit in 1 165 000, new       |            19.6 ns |             10.2 ns |          8.24 ns |      8.89 ns |                   2.2× faster |                    1.1× faster |            1.1× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            20.3 ns |             9.64 ns |          10.7 ns |      11.6 ns |                   1.8× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup miss in 36 400, new         |            15.9 ns |             3.14 ns |          3.17 ns |      3.27 ns |                   4.9× faster |                           same |                   same |
| uint32_t: Lookup miss in 36 400, churned     |            15.9 ns |             8.98 ns |          5.23 ns |      5.72 ns |                   2.8× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Lookup miss in 1 165 000, new      |              31 ns |             5.57 ns |          7.34 ns |      6.38 ns |                   4.9× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup miss in 1 165 000, churned  |            30.5 ns |             12.4 ns |          10.1 ns |      10.9 ns |                   2.8× faster |                    1.1× faster |            1.1× faster |
| uint32_t: Iterate 100                        |            1.06 ns |             0.74 ns |          1.68 ns |      0.39 ns |                   2.7× faster |                    1.9× faster |            4.3× slower |
| uint32_t: Iterate 10 000                     |            4.09 ns |             1.01 ns |          1.87 ns |      0.38 ns |                    11× faster |                    2.7× faster |            5.0× slower |
| uint32_t: Iterate 1 000 000                  |            75.7 ns |             7.41 ns |          2.16 ns |       0.4 ns |                   188× faster |                     18× faster |            5.4× slower |
| std::string: Build 100                       |            54.7 ns |             52.4 ns |                  |      32.1 ns |                   1.7× faster |                    1.6× faster |                        |
| std::string: Build 10 000                    |            91.4 ns |             59.3 ns |                  |      74.4 ns |                   1.2× faster |                    1.3× slower |                        |
| std::string: Build 1 000 000                 |             366 ns |              329 ns |                  |      83.6 ns |                   4.4× faster |                    3.9× faster |                        |
| std::string: Lookup hit in 100               |            11.1 ns |             6.77 ns |                  |      10.4 ns |                   1.1× faster |                    1.5× slower |                        |
| std::string: Lookup hit in 10 000            |            30.5 ns |             13.6 ns |                  |      18.4 ns |                   1.7× faster |                    1.3× slower |                        |
| std::string: Lookup hit in 1 000 000         |             204 ns |              126 ns |                  |       155 ns |                   1.3× faster |                    1.2× slower |                        |
| std::string: Lookup miss in 100              |            9.47 ns |             5.25 ns |                  |      7.16 ns |                   1.3× faster |                    1.4× slower |                        |
| std::string: Lookup miss in 10 000           |            35.5 ns |             8.39 ns |                  |      13.9 ns |                   2.6× faster |                    1.7× slower |                        |
| std::string: Lookup miss in 1 000 000        |             185 ns |             56.2 ns |                  |      35.4 ns |                   5.2× faster |                    1.6× faster |                        |
| std::string: Erase + insert in 100 000       |             147 ns |              138 ns |                  |      60.2 ns |                   2.4× faster |                    2.3× faster |                        |
| Complex values: Build 100 000                |             405 ns |              343 ns |           280 ns |       207 ns |                   2.0× faster |                    1.7× faster |            1.4× slower |
| Complex values: Erase + insert in 100 000    |             161 ns |              177 ns |          56.4 ns |        44 ns |                   3.7× faster |                    4.0× faster |            1.3× slower |
| uint32_t set: Insert 1 000, erase half       |            27.7 ns |             14.3 ns |          9.09 ns |      8.16 ns |                   3.4× faster |                    1.8× faster |            1.1× slower |
| uint32_t set: Insert 100 000, erase half     |            71.6 ns |             13.1 ns |          12.8 ns |      17.4 ns |                   4.1× faster |                    1.3× slower |            1.4× faster |

</details>

<details><summary>SmallHashMap (time per map), Clang 21 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.12 µs |              550 ns |           326 ns |       305 ns |                                   237 ns |                        4.7× faster |
| uint32_t: 90 % small |             455 ns |              232 ns |           175 ns |       164 ns |                                   105 ns |                        4.3× faster |

</details>

<details><summary>Hash maps (time per operation or element), GCC 15 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Operation                                    | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | HashMap vs std::unordered_map | HashMap vs absl::flat_hash_map | FlatHashMap vs HashMap |
| -------------------------------------------- | -----------------: | ------------------: | ---------------: | -----------: | ----------------------------: | -----------------------------: | ---------------------: |
| uint32_t: Build 100                          |            28.3 ns |             10.6 ns |          5.91 ns |      6.94 ns |                   4.1× faster |                    1.5× faster |            1.2× faster |
| uint32_t: Build 10 000                       |            48.7 ns |             14.6 ns |          16.2 ns |      14.2 ns |                   3.4× faster |                           same |            1.1× slower |
| uint32_t: Build 1 000 000                    |             130 ns |             19.8 ns |          12.5 ns |        18 ns |                   7.2× faster |                    1.1× faster |            1.4× faster |
| uint32_t: Build 100 from a vector            |            26.8 ns |             6.97 ns |          3.48 ns |      2.82 ns |                   9.5× faster |                    2.5× faster |            1.2× slower |
| uint32_t: Build 10 000 from a vector         |            47.3 ns |              8.3 ns |           3.7 ns |      5.46 ns |                   8.7× faster |                    1.5× faster |            1.5× faster |
| uint32_t: Build 1 000 000 from a vector      |             126 ns |             17.3 ns |          5.27 ns |      8.33 ns |                    15× faster |                    2.1× faster |            1.6× faster |
| uint32_t: Build 100 from a FlatHashMap       |            27.5 ns |             10.5 ns |          4.91 ns |      4.27 ns |                   6.5× faster |                    2.5× faster |            1.1× slower |
| uint32_t: Build 10 000 from a FlatHashMap    |            49.7 ns |             12.9 ns |          5.76 ns |      5.26 ns |                   9.5× faster |                    2.5× faster |            1.1× slower |
| uint32_t: Build 1 000 000 from a FlatHashMap |             129 ns |             30.2 ns |          7.76 ns |      6.94 ns |                    19× faster |                    4.4× faster |            1.1× slower |
| uint32_t: Lookup hit in 100                  |            3.64 ns |             1.85 ns |          2.01 ns |      1.66 ns |                   2.2× faster |                    1.1× faster |            1.2× slower |
| uint32_t: Lookup hit in 10 000               |            6.69 ns |             2.09 ns |          2.46 ns |      2.21 ns |                   3.0× faster |                    1.1× slower |            1.1× slower |
| uint32_t: Lookup hit in 1 000 000            |            19.4 ns |             6.14 ns |          7.12 ns |      7.61 ns |                   2.5× faster |                    1.2× slower |            1.1× faster |
| uint32_t: Lookup miss in 100                 |            4.78 ns |             1.84 ns |          1.75 ns |      1.67 ns |                   2.9× faster |                    1.1× faster |                   same |
| uint32_t: Lookup miss in 10 000              |             9.4 ns |              2.7 ns |          1.91 ns |      2.25 ns |                   4.2× faster |                    1.2× faster |            1.2× faster |
| uint32_t: Lookup miss in 1 000 000           |            26.7 ns |             5.34 ns |          6.22 ns |      5.08 ns |                   5.3× faster |                    1.1× faster |            1.2× slower |
| uint32_t: Lookup then compute in 100         |            20.6 ns |             22.5 ns |          20.6 ns |      20.5 ns |                          same |                    1.1× faster |                   same |
| uint32_t: Lookup then compute in 10 000      |            23.3 ns |             22.8 ns |          20.5 ns |      20.6 ns |                   1.1× faster |                    1.1× faster |                   same |
| uint32_t: Lookup then compute in 1 000 000   |            65.4 ns |             43.5 ns |          25.3 ns |      33.9 ns |                   1.9× faster |                    1.3× faster |            1.3× faster |
| uint32_t: Erase + insert in 100              |            16.3 ns |             13.2 ns |          7.17 ns |       8.2 ns |                   2.0× faster |                    1.6× faster |            1.1× faster |
| uint32_t: Erase + insert in 10 000           |            48.4 ns |             42.3 ns |          8.13 ns |      9.14 ns |                   5.3× faster |                    4.6× faster |            1.1× faster |
| uint32_t: Erase + insert in 1 000 000        |            90.5 ns |             48.1 ns |          21.1 ns |      23.3 ns |                   3.9× faster |                    2.1× faster |            1.1× faster |
| uint32_t: Lookup hit in 36 400, new          |            11.6 ns |             2.78 ns |          2.93 ns |      2.81 ns |                   4.1× faster |                           same |                   same |
| uint32_t: Lookup hit in 36 400, churned      |            11.4 ns |             2.76 ns |          4.68 ns |      4.54 ns |                   2.5× faster |                    1.6× slower |                   same |
| uint32_t: Lookup hit in 1 165 000, new       |            24.3 ns |             7.32 ns |          7.43 ns |      8.85 ns |                   2.7× faster |                    1.2× slower |            1.2× faster |
| uint32_t: Lookup hit in 1 165 000, churned   |            22.4 ns |              6.9 ns |          10.5 ns |        11 ns |                   2.0× faster |                    1.6× slower |                   same |
| uint32_t: Lookup miss in 36 400, new         |              18 ns |             3.32 ns |          2.95 ns |      3.47 ns |                   5.2× faster |                           same |            1.2× faster |
| uint32_t: Lookup miss in 36 400, churned     |            18.6 ns |             10.3 ns |          6.44 ns |      6.01 ns |                   3.1× faster |                    1.7× faster |            1.1× slower |
| uint32_t: Lookup miss in 1 165 000, new      |            32.8 ns |             6.41 ns |          10.9 ns |      7.14 ns |                   4.6× faster |                    1.1× slower |            1.5× slower |
| uint32_t: Lookup miss in 1 165 000, churned  |            30.1 ns |             13.4 ns |          14.5 ns |      12.1 ns |                   2.5× faster |                    1.1× faster |            1.2× slower |
| uint32_t: Iterate 100                        |            1.05 ns |              0.7 ns |          1.47 ns |      0.35 ns |                   3.0× faster |                    2.0× faster |            4.3× slower |
| uint32_t: Iterate 10 000                     |            4.12 ns |             0.93 ns |          1.66 ns |      0.34 ns |                    12× faster |                    2.7× faster |            4.9× slower |
| uint32_t: Iterate 1 000 000                  |            70.1 ns |             7.37 ns |          1.76 ns |      0.37 ns |                   189× faster |                     20× faster |            4.7× slower |
| std::string: Build 100                       |            53.2 ns |             49.2 ns |                  |      34.7 ns |                   1.5× faster |                    1.4× faster |                        |
| std::string: Build 10 000                    |            91.1 ns |             57.6 ns |                  |      73.1 ns |                   1.2× faster |                    1.3× slower |                        |
| std::string: Build 1 000 000                 |             325 ns |              320 ns |                  |      81.8 ns |                   4.0× faster |                    3.9× faster |                        |
| std::string: Lookup hit in 100               |            10.5 ns |             6.75 ns |                  |      9.95 ns |                   1.1× faster |                    1.5× slower |                        |
| std::string: Lookup hit in 10 000            |              30 ns |             12.7 ns |                  |      18.1 ns |                   1.7× faster |                    1.4× slower |                        |
| std::string: Lookup hit in 1 000 000         |             170 ns |              116 ns |                  |       150 ns |                   1.1× faster |                    1.3× slower |                        |
| std::string: Lookup miss in 100              |            8.55 ns |             4.37 ns |                  |         7 ns |                   1.2× faster |                    1.6× slower |                        |
| std::string: Lookup miss in 10 000           |            34.4 ns |             7.45 ns |                  |      14.2 ns |                   2.4× faster |                    1.9× slower |                        |
| std::string: Lookup miss in 1 000 000        |             168 ns |             65.8 ns |                  |        35 ns |                   4.8× faster |                    1.9× faster |                        |
| std::string: Erase + insert in 100 000       |             143 ns |              130 ns |                  |      57.7 ns |                   2.5× faster |                    2.2× faster |                        |
| Complex values: Build 100 000                |             415 ns |              342 ns |           261 ns |       219 ns |                   1.9× faster |                    1.6× faster |            1.2× slower |
| Complex values: Erase + insert in 100 000    |             168 ns |              176 ns |          56.9 ns |      44.7 ns |                   3.8× faster |                    3.9× faster |            1.3× slower |
| uint32_t set: Insert 1 000, erase half       |            29.3 ns |               14 ns |          8.63 ns |      8.66 ns |                   3.4× faster |                    1.6× faster |                   same |
| uint32_t set: Insert 100 000, erase half     |            70.3 ns |             12.4 ns |          12.4 ns |      17.4 ns |                   4.0× faster |                    1.4× slower |            1.4× faster |

</details>

<details><summary>SmallHashMap (time per map), GCC 15 on Intel Xeon Platinum 8581C (L2 2 MiB, L3 260 MiB)</summary>

| Maps                 | std::unordered_map | absl::flat_hash_map | amc::FlatHashMap | amc::HashMap | amc::SmallHashMap<uint32_t, uint32_t, 8> | SmallHashMap vs std::unordered_map |
| -------------------- | -----------------: | ------------------: | ---------------: | -----------: | ---------------------------------------: | ---------------------------------: |
| uint32_t: 50 % small |            1.25 µs |              584 ns |           329 ns |       306 ns |                                   282 ns |                        4.4× faster |
| uint32_t: 90 % small |             529 ns |              244 ns |           172 ns |       171 ns |                                   120 ns |                        4.4× faster |

</details>

<!-- END benchmark tables -->
