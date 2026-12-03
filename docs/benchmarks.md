# Benchmarks

How the amc containers compare to the standard ones, as measured by the benchmarks of [benchmark/](../benchmark). The gains come with trade-offs, which are shown as well.

- [Method](#method)
- [Vectors](#vectors)
- [SmallVector](#smallvector)
- [FlatSet](#flatset)
- [SmallSet](#smallset)
- [Re-running the benchmarks](#re-running-the-benchmarks)
- [Numbers](#numbers)

## Method

The charts are drawn by [benchmark/plot_benchmarks.py](../benchmark/plot_benchmarks.py) from the results stored in [docs/benchmarks](benchmarks). Each benchmark runs in its own process, pinned to a single core of an idle machine, and the median of 5 repetitions is kept. The standard library is libstdc++ 13. The `SmallSet` benchmarks are built in C++20 (`-DCMAKE_CXX_STANDARD=20`), which its single comparison per element requires (see [SmallSet](#smallset)), and the other ones in C++17 (`-DCMAKE_CXX_STANDARD=17`, as the default is C++20). Beyond the L3 cache, results vary by about 15 % between runs. Even on an idle machine, a process now and then measures about 10 % more than the other processes of the same executable (once 45 %), whatever the size of the data: its 5 repetitions, which run in this same process, do not reveal it.

The [tables](#numbers) of MSVC 19.51 and of Clang 23 for Windows (`clang++` with the standard library of MSVC) come from another machine, which their titles name: an Intel Core i7-6700 under Windows 10, where the benchmarks are not pinned to a core. They were measured on 29 November 2026 (Clang, before `AMC_LIKELY` and `AMC_UNLIKELY` took effect with Clang for Windows) and 30 November (MSVC), the other results on 2 December: compare them with each other only. On this Skylake, the microcode fix of the JCC erratum keeps the 32-byte blocks of code holding a jump which crosses or ends on their boundary out of the µop cache, so that moving the code of a benchmark changes its time: with MSVC, a change of code which a benchmark did not run made it 40 to 48 % slower, a difference which `/QIntel-jcc-erratum` removes.

One command re-runs the benchmarks this way and refreshes the charts and the [tables](#numbers) of this page, see [Re-running the benchmarks](#re-running-the-benchmarks).

The "complex" types are 16 byte structures owning a dynamically allocated buffer: copying one allocates, and moving one steals the buffer. The first one is declared trivially relocatable, the second one is not.

## Vectors

![amc::vector vs std::vector](bench_vectors.svg)

The gains come from trivially relocatable types, whose elements are shifted with a single `memmove` instead of one move per element. `std::vector` already does this for trivially copyable types like `uint32_t`. For types which are not trivially relocatable, `amc::vector` uses the same algorithms as `std::vector`.

`amc::vector` doubles its capacity while it takes fewer than 4 KiB, like libstdc++ and libc++, as reallocating a small block costs more than the memory left unused. Beyond that, it grows its capacity by a factor of 1.5, like the MSVC standard library, to save memory: a large vector reallocates about 1.7 times more often, and moves each element about twice instead of once on average. For trivially relocatable types, `amc::vector` grows with `realloc`, which can extend large blocks without copying them: growing a `uint32_t` vector to 1 million elements is 2.1 to 2.2 times faster than with `std::vector` despite the smaller factor. Blocks of up to 1 KiB are copied to a new block instead, as `realloc` can seldom extend them in place and bypasses the fast paths of `malloc` and `free` for small blocks. The smaller factor costs time for large vectors of types which are not trivially relocatable. Growing a vector of the complex types is not shown: its time is dominated by the allocations of the elements themselves.

These allocations also dominate inserting at the end and erasing at the front, where `amc::vector` is slower than `std::vector` for the complex types despite the `memmove`. Each iteration allocates and frees about 2 400 element buffers, and glibc returns the free memory at the top of the heap to the system once it exceeds 128 KiB (`M_TRIM_THRESHOLD`): the next allocations take page faults to get it back. Whether this happens depends on the exact sequence of allocations. Before inserting copies of a value, libstdc++ copies it into a temporary, which `amc::vector` does not need. This one extra block per iteration changes which freed blocks glibc keeps in its thread cache, where they are never merged, and one of them then usually sits right below the top of the heap, preventing the trimming: `amc::vector` takes about 34 page faults per iteration, `std::vector` about 1. With the thread cache disabled, `std::vector` takes as many page faults as `amc::vector`. With the trimming disabled instead (`GLIBC_TUNABLES=glibc.malloc.trim_threshold=1073741824`), `amc::vector` is 1.2 times faster than `std::vector` for the trivially relocatable type, and as fast for the other one.

## SmallVector

![amc::SmallVector vs std::vector](bench_smallvector.svg)

`amc::SmallVector<T, N>` stores up to `N` elements in the object itself: a vector which stays small never allocates. In this benchmark, a vector is filled by `emplace_back`, read and destroyed, a given share of the vectors being small (up to the inline capacity of 16 elements) and the others large (17 to 64 elements, which move to the heap). The more vectors stay small, the bigger the gain: up to 3.5 to 3.9 times for `uint32_t`, and 1.5 to 1.6 times for the complex types, whose elements allocate their own buffer. Even when all the vectors outgrow the inline storage, `SmallVector` is still 1.01 to 1.2 times faster than `std::vector` for the complex types, including the one which is not trivially relocatable.

`amc::vector` is faster than `std::vector` here too: 1.10 to 1.37 times for `uint32_t` and 1.03 to 1.15 times for the trivially relocatable complex type. For the other one, it is 1.08 to 1.13 times faster with GCC, and from 7 % slower to 10 % faster with Clang.

## FlatSet

![amc::FlatSet vs std::set and std::unordered_set](bench_sets.svg)

`amc::FlatSet` is a sorted vector: inserting or erasing an element shifts the following ones. This is fast for small sets of trivially relocatable types, but its cost grows linearly with the size of the set: erasing all the elements of a `uint32_t` set in random order is competitive with `std::set` up to 10 000 elements, and 3.7 to 3.8 times slower with 100 000. For types which are not trivially relocatable, the shifts move the elements one by one, and `std::set` inserts and erases faster.

![uint32_t set lookups by number of elements](bench_set_lookups.svg)

Lookup time mostly depends on where the set fits in the cache hierarchy: per element, `amc::FlatSet<uint32_t>` takes 4 bytes, `std::set` and `std::unordered_set` about 40 to 50 bytes (node, allocation overhead and buckets). Values are pseudo random, as consecutive integers never collide with the identity hash of libstdc++.

- **Independent** lookups: the CPU overlaps the cache misses of successive lookups, so this is a throughput, which can be shorter than a memory access.
- **Chained** lookups: each looked up value depends on the element found by the previous lookup, so this is the latency of a single lookup.

Observations:

- With 1 000 000 elements, `amc::FlatSet` (4 MB) still fits in the L3 cache while the node based sets (40 to 50 MB) do not: its lookup latency is 7 times lower than the one of `std::unordered_set`, with both compilers.
- The binary searches of `amc::FlatSet<uint32_t>` are branchless with both compilers: the next half of the range is selected with a conditional move, which, unlike a branch, is never mispredicted. The address of the next element to compare then depends on the result of the current comparison, so in sets larger than the L1 cache, each step prefetches the 4 elements which the two following steps may compare: the cache misses of successive steps overlap. This applies to scalar types (arithmetic, enumerations, pointers) ordered by `std::less` or `std::greater`. With costlier comparisons, like those of `std::string` or of a comparator dereferencing pointers, the branchless search is slower, so `amc::FlatSet` keeps `std::lower_bound` for them.
- GCC compiles the tree search of `std::set` with branches, Clang with conditional moves. Mispredicted branches serialize the lookups, so with GCC, independent lookups of `std::set` are barely faster than chained ones.

## SmallSet

![amc::SmallSet vs std::set](bench_smallset.svg)

`amc::SmallSet<T, N>` keeps up to `N` elements unsorted in an inline vector: an insertion is a linear search followed by a `push_back`, without allocation. Beyond `N` elements, it moves them to its set type, `std::set` by default. The charts compare `N = 16` to the other sets (`amc::FlatSet` uses an `amc::vector`), with elements which are cheap to compare and trivially relocatable (`uint32_t`), or not (short `std::string`):

- **`uint32_t`, mostly small sets**: filling a `SmallSet` of up to 16 elements costs 1.6 to 2.6 ns per element, 6.3 to 10.5 times less than a `std::set` and 5.0 to 8.5 times less than an `amc::FlatSet`. As soon as some sets are large though, those of the default `SmallSet<T, 16>` allocate a `std::set` node per element: with 10 % of large sets, it is already 2.2 to 2.4 times slower than a `SmallSet` whose set type is an `amc::FlatSet`.
- **`SmallSet<T, N, std::less<T>, amc::allocator<T>, amc::FlatSet<T>>`** is the fastest of these sets of `uint32_t` from 50 % of small sets (within 1.1 times of the default `SmallSet` when all of them are small): 6.5 to 8.5 times faster than `std::set` when all the sets are small, and still 2.9 to 3.6 times when they all are large. Its large state is within 10 % of an `amc::FlatSet`, for fills and lookups.
- **Lookups** are not what `SmallSet` speeds up the most: up to 16 elements, the linear search of the small state is up to 1.9 times faster than the one of a `std::set` with GCC, but the branchless binary search of an `amc::FlatSet` is 1.6 to 2.2 times faster from 4 elements. With Clang, the three of them are within 1.5 times of each other.
- **`std::string`**: from C++20, when the comparator calls `operator<` or `operator>` (`std::less`, `std::greater`, transparent or not, or their `std::ranges` versions) and the looked up key is three-way comparable with the elements, the linear search compares it once with each element, with `operator<=>`, instead of twice with the comparator. This applies to strings, to pairs, tuples or containers of them, and to the lookup of a string view or a string literal among strings with a transparent comparator (in C++17, the comparator compares it twice with most elements, which makes these lookups about twice as slow with Clang 23). Filling a `SmallSet` of up to 16 strings costs 3.0 to 3.8 times less per element than a `std::set`, and its lookups are up to 1.5 (GCC) to 1.6 (Clang) times faster, except at 2 and 16 elements with GCC (5 and 6 % slower). `SmallSet` is faster than `std::set` from 50 % of small sets (as fast when they all are large), and 2.3 to 2.4 times faster when all the sets are small, then also 1.5 to 1.7 times faster than `std::unordered_set`, the fastest set of strings up to 90 % of small sets (with GCC, `SmallSet` ties with it at 95 %). `std::string` is not trivially relocatable though: an `amc::FlatSet` moves its elements one by one at each insertion, so the fill of a large `SmallSet` with an `amc::FlatSet` is 1.7 to 2.2 times slower than with a `std::set` at 256 elements, and 10 to 16 times at 4096.

![Sets by number of elements](bench_smallset_sizes.svg)

`SmallSet` with an `amc::FlatSet` is thus the set of choice for sets of integers, enumerations, pointers or small trivially relocatable types which are often built, most of them with at most `N` elements: like for `SmallVector`, choose `N` to cover most of them. For strings, the default `SmallSet` (with a `std::set`) pays off when most sets are small. Keep `std::set` (or `std::unordered_set` when the order of the elements does not matter) for sets of strings which are mostly large, and for other types with costly comparisons.

## Re-running the benchmarks

```bash
python3 benchmark/run_benchmarks.py
```

builds the benchmarks with each compiler, runs them as described in [Method](#method), then redraws the charts (`docs/bench_*.svg`) and rewrites the [tables](#numbers) of this page. It requires Python 3, CMake 3.21 or later, the compilers (`g++` and `clang++-23` by default) and, to pin the benchmarks to a core, `taskset` (Linux). On Windows, the default compiler is MSVC (the `cl` of a Developer Command Prompt, else the Visual Studio which `vswhere` finds), and the benchmarks are not pinned. It uses Ninja if installed, and CMake downloads Google Benchmark at the start unless it is installed. Leave the machine idle: about 600 benchmarks run for each compiler, 5 repetitions of each, which takes tens of minutes per compiler.

It:

1. builds the benchmarks of every compiler before running any, so that a compilation error or a download without network stops it within minutes, not after the benchmarks of the first compiler. Each compiler builds in Release in a temporary directory: `vectors_benchmark` and `sets_benchmark` in C++17, then `smallsets_benchmark` in C++20. The directory is in `$XDG_RUNTIME_DIR`, a RAM disk on most Linux desktops, which spares the SSD about 30 MB of throwaway writes per build, and is removed once the executables are copied into the outputs directory. Google Benchmark is downloaded once, by the first build, whose sources the next ones reuse;
2. runs each benchmark in its own process, pinned to one core, and keeps the JSON output of Google Benchmark. By default, the core is picked among the fastest ones of the machine, from the frequencies and the L3 caches of its CPUs (on a hybrid CPU, the big cores): core 2 on the machine of the stored results.

Then `benchmark/plot_benchmarks.py --import` stores the medians of all the outputs in [docs/benchmarks](benchmarks), one file per benchmark and compiler, and generates the charts and the tables from them.

A run which stops after the builds (Ctrl-C, a failed benchmark, a killed process...) keeps its outputs and prints the command which continues it, `--resume DIR`: it only runs the benchmarks missing from `DIR`, with the executables and the options of the stopped run, then imports the results. The default outputs directory is in `$XDG_RUNTIME_DIR` though, which a reboot wipes.

| Option               | Effect                                                                                                                                       |
| -------------------- | -------------------------------------------------------------------------------------------------------------------------------------------- |
| `--cxx COMPILER`     | Compiler to benchmark, repeatable (default: `g++` and `clang++-23`, MSVC on Windows)                                                         |
| `--kind KIND`        | Only build and run `vectors`, `sets` or `smallsets`, repeatable: the import keeps the stored results of the other ones                       |
| `--cpu CPUS`         | `auto` (default) picks one of the fastest cores. A list like `2,3` runs a benchmark on each of these cores at the same time                  |
| `--jobs N`           | With `--cpu auto`, run `N` benchmarks at the same time, each on its own fast core (default: 1). See [below](#running-benchmarks-in-parallel) |
| `--repetitions N`    | Repetitions of each benchmark, whose median is kept (default: 5)                                                                             |
| `--min-time SECONDS` | Minimum time of a repetition of the benchmarks without a fixed number of iterations (default: 0.5 s). `0.01` for quick checks                |
| `--out DIR`          | Keep the JSON outputs in `DIR` (default: a temporary directory, removed after the import)                                                    |
| `--resume DIR`       | Continue the stopped run of the outputs directory `DIR`, with its executables and options (no other option)                                  |
| `--no-import`        | Only run the benchmarks and keep their outputs: import them later with `plot_benchmarks.py --import DIR`                                     |
| `--filter REGEX`     | Only run the benchmarks matching `REGEX`, for a quick check. Implies `--no-import`                                                           |
| `--main TAG`         | Compiler of the charts of the vectors and sets (default: `gcc13`)                                                                            |

To try it in a minute, without touching `docs/`: `python3 benchmark/run_benchmarks.py --cxx g++ --filter '^Growing<' --repetitions 1`.

Afterwards:

- Check `git diff docs/`: on a desktop, results vary between runs (see [Method](#method)), so rerun the benchmarks whose unchanged series moved.
- The prose of this page quotes figures of the tables (like "2.2 times faster"): they are not generated, update those which changed.
- Results are stored by compiler tag, like `gcc13` or `clang23`, taken from the version of the compiler: a new major version adds results next to the old ones. Delete the old `docs/benchmarks/*-gcc13.json` files to replace them, and pass `--main` if the charts should use another compiler. The compilers for Windows have their own tags, like `msvc1951`, `clangcl23` or `clangwin23` (`clang++`), so that their results do not replace those of Linux.
- To redraw without running anything (after changing the script, for instance): `python3 benchmark/plot_benchmarks.py`.

### Running benchmarks in parallel

`--jobs 4` runs four benchmarks at once, each pinned to its own fast core (never two threads of a core), and takes about a quarter of the time: 41 s instead of 155 to 159 s for 58 of the benchmarks on the 4 fastest cores of the machine of the stored results. The cores share the L3 cache and the memory bandwidth though, which the benchmarks working on large data feel. In that run (GCC 13, 3 repetitions, 4 jobs against 1, the noise being measured by running the single job twice):

- lookups in sets of up to 10 000 elements and the vector benchmarks did not move beyond the noise (0.4 to 5 % at the median);
- lookups in sets of 1 million elements and more were 8 % slower at the median (2.8 % of noise) and up to 28 %, and one lookup in a set of 100 000 elements was 2.1 times slower.

This is why `--jobs` (and a list of CPUs) does not import its results into `docs/`: it prints the command to do so. Use it for quick checks and before / after comparisons (with the same number of jobs for both), and a single job for the numbers of this page. Whatever the number of jobs, the machine should be idle: another benchmark running on a core of the same L3 cache disturbs the results too.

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
| Complex trivially relocatable type: Assign a count or a range         |     27.3 µs |     26.4 µs |        same |
| Complex trivially relocatable type: Construct and swap                |     2.69 µs |     2.61 µs |        same |
| Complex trivially relocatable type: Insert at end, erase at front     |      250 µs |      197 µs | 1.3× faster |
| Complex trivially relocatable type: Insert N copies                   |     3.15 µs |        1 µs | 3.1× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     60.2 µs |     45.4 µs | 1.3× faster |
| Complex trivially relocatable type: Insert a std::set range           |      102 µs |     80.3 µs | 1.3× faster |
| uint32_t: Assign a count or a range                                   |     23.5 ns |     18.6 ns | 1.3× faster |
| uint32_t: Construct and swap                                          |     72.7 ns |     76.5 ns | 1.1× slower |
| uint32_t: Insert at end, erase at front                               |      541 ns |      555 ns |        same |
| uint32_t: Insert N copies                                             |      118 ns |     98.2 ns | 1.2× faster |
| uint32_t: Insert a range of pointers                                  |      394 ns |      278 ns | 1.4× faster |
| uint32_t: Insert a std::set range                                     |     9.18 µs |     9.58 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     5.54 ms |     4.13 ms | 1.3× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     28.4 µs |     26.5 µs | 1.1× faster |
| Complex non trivially relocatable type: Construct and swap            |     2.83 µs |     2.83 µs |        same |
| Complex non trivially relocatable type: Insert at end, erase at front |      243 µs |      227 µs | 1.1× faster |
| Complex non trivially relocatable type: Insert N copies               |     8.28 µs |     7.92 µs |        same |
| Complex non trivially relocatable type: Insert a range of pointers    |     61.3 µs |     59.3 µs |        same |
| Complex non trivially relocatable type: Insert a std::set range       |      108 µs |      102 µs | 1.1× faster |

</details>

<details><summary>Vectors, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                             | std::vector | amc::vector | amc         |
| --------------------------------------------------------------------- | ----------: | ----------: | ----------: |
| Complex trivially relocatable type: Assign a count or a range         |     26.3 µs |     28.3 µs | 1.1× slower |
| Complex trivially relocatable type: Construct and swap                |     3.44 µs |     2.87 µs | 1.2× faster |
| Complex trivially relocatable type: Insert at end, erase at front     |      245 µs |      215 µs | 1.1× faster |
| Complex trivially relocatable type: Insert N copies                   |     7.72 µs |      944 ns | 8.2× faster |
| Complex trivially relocatable type: Insert a range of pointers        |     51.4 µs |     46.2 µs | 1.1× faster |
| Complex trivially relocatable type: Insert a std::set range           |     95.1 µs |     79.2 µs | 1.2× faster |
| uint32_t: Assign a count or a range                                   |     24.6 ns |     17.9 ns | 1.4× faster |
| uint32_t: Construct and swap                                          |     65.9 ns |     72.5 ns | 1.1× slower |
| uint32_t: Insert at end, erase at front                               |      486 ns |     1.04 µs | 2.1× slower |
| uint32_t: Insert N copies                                             |      116 ns |      106 ns | 1.1× faster |
| uint32_t: Insert a range of pointers                                  |      271 ns |      277 ns |        same |
| uint32_t: Insert a std::set range                                     |     8.89 µs |     9.04 µs |        same |
| uint32_t: Grow to 1M by emplace_back                                  |     5.56 ms |     4.25 ms | 1.3× faster |
| Complex non trivially relocatable type: Assign a count or a range     |     27.7 µs |     26.5 µs |        same |
| Complex non trivially relocatable type: Construct and swap            |     2.69 µs |     2.84 µs | 1.1× slower |
| Complex non trivially relocatable type: Insert at end, erase at front |      233 µs |      232 µs |        same |
| Complex non trivially relocatable type: Insert N copies               |     5.18 µs |     3.22 µs | 1.6× faster |
| Complex non trivially relocatable type: Insert a range of pointers    |     67.5 µs |     52.9 µs | 1.3× faster |
| Complex non trivially relocatable type: Insert a std::set range       |     96.8 µs |     98.2 µs |        same |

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
| Complex trivially relocatable type: All large      |     5.33 µs |     3.96 µs |                 3.33 µs |                1.6× faster |
| Complex trivially relocatable type: 50 % small     |     3.04 µs |     2.56 µs |                 1.89 µs |                1.6× faster |
| Complex trivially relocatable type: 80 % small     |     1.85 µs |     1.49 µs |                 1.09 µs |                1.7× faster |
| Complex trivially relocatable type: 90 % small     |     1.45 µs |     1.13 µs |                  803 ns |                1.8× faster |
| Complex trivially relocatable type: 95 % small     |      1.2 µs |      997 ns |                  687 ns |                1.8× faster |
| Complex trivially relocatable type: 99 % small     |     1.15 µs |      987 ns |                  665 ns |                1.7× faster |
| Complex trivially relocatable type: All small      |     1.17 µs |      895 ns |                  549 ns |                2.1× faster |
| uint32_t: All large                                |      759 ns |      517 ns |                  180 ns |                4.2× faster |
| uint32_t: 50 % small                               |      662 ns |      394 ns |                  116 ns |                5.7× faster |
| uint32_t: 80 % small                               |      497 ns |      351 ns |                 59.4 ns |                8.4× faster |
| uint32_t: 90 % small                               |      519 ns |      341 ns |                 42.3 ns |                 12× faster |
| uint32_t: 95 % small                               |      453 ns |      294 ns |                 36.8 ns |                 12× faster |
| uint32_t: 99 % small                               |      463 ns |      305 ns |                 28.7 ns |                 16× faster |
| uint32_t: All small                                |      522 ns |      309 ns |                 26.6 ns |                 20× faster |
| Complex non trivially relocatable type: All large  |     4.78 µs |     3.87 µs |                  3.1 µs |                1.5× faster |
| Complex non trivially relocatable type: 50 % small |     2.89 µs |     2.89 µs |                 1.95 µs |                1.5× faster |
| Complex non trivially relocatable type: 80 % small |     1.78 µs |     1.64 µs |                 1.02 µs |                1.7× faster |
| Complex non trivially relocatable type: 90 % small |     1.42 µs |      1.2 µs |                  835 ns |                1.7× faster |
| Complex non trivially relocatable type: 95 % small |     1.15 µs |      1.1 µs |                  661 ns |                1.7× faster |
| Complex non trivially relocatable type: 99 % small |     1.15 µs |      848 ns |                  644 ns |                1.8× faster |
| Complex non trivially relocatable type: All small  |     1.11 µs |      815 ns |                  588 ns |                1.9× faster |

</details>

<details><summary>SmallVector, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Vectors                                            | std::vector | amc::vector | amc::SmallVector<T, 16> | SmallVector vs std::vector |
| -------------------------------------------------- | ----------: | ----------: | ----------------------: | -------------------------: |
| Complex trivially relocatable type: All large      |     3.86 µs |     3.69 µs |                 2.65 µs |                1.5× faster |
| Complex trivially relocatable type: 50 % small     |     2.27 µs |     2.35 µs |                 1.64 µs |                1.4× faster |
| Complex trivially relocatable type: 80 % small     |     1.52 µs |     1.51 µs |                  989 ns |                1.5× faster |
| Complex trivially relocatable type: 90 % small     |     1.39 µs |     1.28 µs |                  710 ns |                2.0× faster |
| Complex trivially relocatable type: 95 % small     |     1.07 µs |     1.15 µs |                  593 ns |                1.8× faster |
| Complex trivially relocatable type: 99 % small     |      910 ns |     1.09 µs |                  530 ns |                1.7× faster |
| Complex trivially relocatable type: All small      |      934 ns |      966 ns |                  504 ns |                1.9× faster |
| uint32_t: All large                                |      973 ns |      752 ns |                  507 ns |                1.9× faster |
| uint32_t: 50 % small                               |      660 ns |      504 ns |                  272 ns |                2.4× faster |
| uint32_t: 80 % small                               |      455 ns |      361 ns |                  125 ns |                3.7× faster |
| uint32_t: 90 % small                               |      447 ns |      296 ns |                 79.5 ns |                5.6× faster |
| uint32_t: 95 % small                               |      406 ns |      258 ns |                 51.6 ns |                7.9× faster |
| uint32_t: 99 % small                               |      384 ns |      257 ns |                 31.5 ns |                 12× faster |
| uint32_t: All small                                |      361 ns |      261 ns |                 25.7 ns |                 14× faster |
| Complex non trivially relocatable type: All large  |     4.05 µs |     4.17 µs |                 3.47 µs |                1.2× faster |
| Complex non trivially relocatable type: 50 % small |     2.57 µs |     2.43 µs |                 1.75 µs |                1.5× faster |
| Complex non trivially relocatable type: 80 % small |     1.55 µs |     1.81 µs |                  1.2 µs |                1.3× faster |
| Complex non trivially relocatable type: 90 % small |     1.23 µs |     1.44 µs |                  784 ns |                1.6× faster |
| Complex non trivially relocatable type: 95 % small |     1.17 µs |     1.22 µs |                  691 ns |                1.7× faster |
| Complex non trivially relocatable type: 99 % small |     1.38 µs |     1.14 µs |                  567 ns |                2.4× faster |
| Complex non trivially relocatable type: All small  |     1.23 µs |     1.11 µs |                  467 ns |                2.6× faster |

</details>

<details><summary>Sets, GCC 13</summary>

| Operation                                                        | std::set | std::unordered_set | amc::FlatSet | amc vs std::set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | --------------: |
| Complex trivially relocatable type: Insert 200 random values     |  4.54 µs |                    |      3.17 µs |     1.4× faster |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   113 µs |                    |      54.9 µs |     2.1× faster |
| Complex trivially relocatable type: Lookup in 1 000 000          |  1.38 µs |                    |       206 ns |     6.7× faster |
| uint32_t: Insert 200 random values                               |  2.94 µs |            3.48 µs |      3.14 µs |     1.1× slower |
| uint32_t: Copy, erase all of 100                                 |  1.48 µs |            1.27 µs |      1.25 µs |     1.2× faster |
| uint32_t: Copy, erase all of 1 000                               |  17.7 µs |            24.9 µs |      21.2 µs |     1.2× slower |
| uint32_t: Copy, erase all of 10 000                              |   816 µs |             291 µs |       716 µs |     1.1× faster |
| uint32_t: Copy, erase all of 100 000                             |  17.6 ms |            5.49 ms |      67.2 ms |     3.8× slower |
| Complex non trivially relocatable type: Insert 200 random values |  4.63 µs |                    |        19 µs |     4.1× slower |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   117 µs |                    |       378 µs |     3.2× slower |
| Complex non trivially relocatable type: Lookup in 100 000        |   348 ns |                    |      94.8 ns |     3.7× faster |

</details>

<details><summary>Sets, Clang 23</summary>

| Operation                                                        | std::set | std::unordered_set | amc::FlatSet | amc vs std::set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | --------------: |
| Complex trivially relocatable type: Insert 200 random values     |  5.06 µs |                    |      2.96 µs |     1.7× faster |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   116 µs |                    |      54.2 µs |     2.1× faster |
| Complex trivially relocatable type: Lookup in 1 000 000          |   553 ns |                    |       137 ns |     4.0× faster |
| uint32_t: Insert 200 random values                               |  3.44 µs |             3.1 µs |      3.13 µs |     1.1× faster |
| uint32_t: Copy, erase all of 100                                 |  1.56 µs |            1.15 µs |       1.3 µs |     1.2× faster |
| uint32_t: Copy, erase all of 1 000                               |  18.7 µs |            23.4 µs |      21.9 µs |     1.2× slower |
| uint32_t: Copy, erase all of 10 000                              |   833 µs |             279 µs |       730 µs |     1.1× faster |
| uint32_t: Copy, erase all of 100 000                             |  17.9 ms |            5.49 ms |      66.8 ms |     3.7× slower |
| Complex non trivially relocatable type: Insert 200 random values |   4.9 µs |                    |      24.1 µs |     4.9× slower |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   117 µs |                    |       185 µs |     1.6× slower |
| Complex non trivially relocatable type: Lookup in 100 000        |   131 ns |                    |      76.7 ns |     1.7× faster |

</details>

<details><summary>Sets, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                        | std::set | std::unordered_set | amc::FlatSet | amc vs std::set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | --------------: |
| Complex trivially relocatable type: Insert 200 random values     |    59 µs |                    |      46.3 µs |     1.3× faster |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   341 µs |                    |       293 µs |     1.2× faster |
| Complex trivially relocatable type: Lookup in 1 000 000          |   524 ns |                    |       233 ns |     2.2× faster |
| uint32_t: Insert 200 random values                               |  20.9 µs |            15.9 µs |      5.31 µs |     3.9× faster |
| uint32_t: Copy, erase all of 100                                 |  10.8 µs |            7.38 µs |      2.28 µs |     4.7× faster |
| uint32_t: Copy, erase all of 1 000                               |   179 µs |            82.6 µs |      39.7 µs |     4.5× faster |
| uint32_t: Copy, erase all of 10 000                              |  2.64 ms |            1.16 ms |      1.35 ms |     1.9× faster |
| uint32_t: Copy, erase all of 100 000                             |  52.3 ms |            23.2 ms |       154 ms |     2.9× slower |
| Complex non trivially relocatable type: Insert 200 random values |  56.9 µs |                    |      87.7 µs |     1.5× slower |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   363 µs |                    |       941 µs |     2.6× slower |
| Complex non trivially relocatable type: Lookup in 100 000        |   203 ns |                    |       122 ns |     1.7× faster |

</details>

<details><summary>Sets, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Operation                                                        | std::set | std::unordered_set | amc::FlatSet | amc vs std::set |
| ---------------------------------------------------------------- | -------: | -----------------: | -----------: | --------------: |
| Complex trivially relocatable type: Insert 200 random values     |  58.4 µs |                    |      49.4 µs |     1.2× faster |
| Complex trivially relocatable type: Copy, erase all of 1 000     |   390 µs |                    |       217 µs |     1.8× faster |
| Complex trivially relocatable type: Lookup in 1 000 000          |   788 ns |                    |       306 ns |     2.6× faster |
| uint32_t: Insert 200 random values                               |  18.7 µs |            15.1 µs |      6.27 µs |     3.0× faster |
| uint32_t: Copy, erase all of 100                                 |  9.25 µs |            7.78 µs |      2.15 µs |     4.3× faster |
| uint32_t: Copy, erase all of 1 000                               |   165 µs |            77.8 µs |      40.7 µs |     4.1× faster |
| uint32_t: Copy, erase all of 10 000                              |  2.54 ms |            1.09 ms |      1.24 ms |     2.1× faster |
| uint32_t: Copy, erase all of 100 000                             |  36.8 ms |            14.4 ms |       146 ms |     4.0× slower |
| Complex non trivially relocatable type: Insert 200 random values |  53.2 µs |                    |       101 µs |     1.9× slower |
| Complex non trivially relocatable type: Copy, erase all of 1 000 |   328 µs |                    |      1.25 ms |     3.8× slower |
| Complex non trivially relocatable type: Lookup in 100 000        |   303 ns |                    |       194 ns |     1.6× faster |

</details>

<details><summary>uint32_t lookups (independent / chained), GCC 13</summary>

| Elements   | std::set          | std::unordered_set | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: |
| 100        | 22.9 ns / 24.1 ns |  7.17 ns / 13.9 ns | 5.33 ns / 17.2 ns |
| 1 000      | 34.4 ns / 34.6 ns |  7.91 ns / 14.3 ns | 7.33 ns / 21.9 ns |
| 10 000     | 58.9 ns / 57.7 ns |  9.36 ns / 20.4 ns | 10.9 ns / 28.5 ns |
| 100 000    |   122 ns / 125 ns |  9.83 ns / 45.7 ns | 18.7 ns / 33.3 ns |
| 1 000 000  |   636 ns / 669 ns |   60.6 ns / 362 ns | 29.2 ns / 49.2 ns |
| 10 000 000 | 1.39 µs / 1.42 µs |   79.9 ns / 484 ns |   179 ns / 209 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), Clang 23</summary>

| Elements   | std::set          | std::unordered_set | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: |
| 100        | 13.7 ns / 22.5 ns |  7.38 ns / 14.1 ns | 5.12 ns / 17.2 ns |
| 1 000      |   21.6 ns / 31 ns |  7.94 ns / 14.5 ns | 6.96 ns / 21.9 ns |
| 10 000     | 32.6 ns / 52.8 ns |  9.53 ns / 20.5 ns | 9.85 ns / 28.2 ns |
| 100 000    |  62.7 ns / 123 ns |  9.91 ns / 45.4 ns | 16.5 ns / 32.9 ns |
| 1 000 000  |   267 ns / 672 ns |   59.3 ns / 347 ns | 27.1 ns / 48.9 ns |
| 10 000 000 |  656 ns / 1.41 µs |   77.2 ns / 482 ns |   161 ns / 205 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements   | std::set          | std::unordered_set | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: |
| 100        | 24.9 ns / 36.1 ns |    5.74 ns / 18 ns | 10.6 ns / 26.4 ns |
| 1 000      | 41.1 ns / 55.6 ns |  15.4 ns / 22.2 ns | 15.2 ns / 32.3 ns |
| 10 000     |  76.3 ns / 121 ns |  15.6 ns / 33.9 ns |   20.1 ns / 42 ns |
| 100 000    |   139 ns / 221 ns |  24.6 ns / 47.6 ns | 36.1 ns / 61.2 ns |
| 1 000 000  |   394 ns / 675 ns |   64.5 ns / 203 ns |   66 ns / 97.5 ns |
| 10 000 000 |  642 ns / 1.29 µs |   76.6 ns / 251 ns |   254 ns / 291 ns |

</details>

<details><summary>uint32_t lookups (independent / chained), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements   | std::set          | std::unordered_set | amc::FlatSet      |
| ---------- | ----------------: | -----------------: | ----------------: |
| 100        | 39.3 ns / 40.3 ns |  6.64 ns / 17.5 ns | 10.8 ns / 25.3 ns |
| 1 000      | 59.5 ns / 61.2 ns |  12.9 ns / 22.3 ns | 14.7 ns / 32.2 ns |
| 10 000     |   105 ns / 107 ns |  14.2 ns / 33.3 ns | 23.1 ns / 42.4 ns |
| 100 000    |   174 ns / 176 ns |    19 ns / 43.6 ns | 35.5 ns / 56.9 ns |
| 1 000 000  |   563 ns / 568 ns |   62.2 ns / 185 ns | 53.2 ns / 82.8 ns |
| 10 000 000 |   960 ns / 974 ns |   68.9 ns / 227 ns |   204 ns / 238 ns |

</details>

<details><summary>SmallSet, GCC 13</summary>

| Sets                                     | std::set | std::unordered_set | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | --------------------------: | --------------: | -----------------------: | --------------------------------: |
| uint32_t: All large                      |  3.24 µs |            1.56 µs |       912 ns |                      889 ns |         2.99 µs |                   903 ns |                       3.6× faster |
| uint32_t: 50 % small                     |  1.87 µs |             941 ns |       549 ns |                      517 ns |         1.53 µs |                   486 ns |                       3.8× faster |
| uint32_t: 80 % small                     |  1.04 µs |             548 ns |       329 ns |                      290 ns |          645 ns |                   233 ns |                       4.5× faster |
| uint32_t: 90 % small                     |   779 ns |             429 ns |       256 ns |                      217 ns |          349 ns |                   144 ns |                       5.4× faster |
| uint32_t: 95 % small                     |   616 ns |             359 ns |       222 ns |                      184 ns |          200 ns |                   101 ns |                       6.1× faster |
| uint32_t: 99 % small                     |   492 ns |             308 ns |       194 ns |                      154 ns |         79.8 ns |                  61.9 ns |                       7.9× faster |
| uint32_t: All small                      |   448 ns |             289 ns |       182 ns |                      145 ns |         47.7 ns |                  52.9 ns |                       8.5× faster |
| std::string of 12 characters: All large  |  5.88 µs |            2.55 µs |       5.2 µs |                     5.22 µs |         5.66 µs |                  5.46 µs |                       1.1× faster |
| std::string of 12 characters: 50 % small |  3.38 µs |            1.55 µs |      2.98 µs |                        3 µs |         3.01 µs |                  2.89 µs |                       1.2× faster |
| std::string of 12 characters: 80 % small |  1.85 µs |             905 ns |      1.63 µs |                     1.63 µs |         1.39 µs |                  1.36 µs |                       1.4× faster |
| std::string of 12 characters: 90 % small |   1.3 µs |             711 ns |      1.16 µs |                     1.15 µs |          857 ns |                   843 ns |                       1.5× faster |
| std::string of 12 characters: 95 % small |  1.08 µs |             607 ns |       918 ns |                      906 ns |          598 ns |                   591 ns |                       1.8× faster |
| std::string of 12 characters: 99 % small |   852 ns |             518 ns |       711 ns |                      700 ns |          381 ns |                   381 ns |                       2.2× faster |
| std::string of 12 characters: All small  |   793 ns |             493 ns |       653 ns |                      642 ns |          325 ns |                   343 ns |                       2.3× faster |

</details>

<details><summary>SmallSet, Clang 23</summary>

| Sets                                     | std::set | std::unordered_set | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | --------------------------: | --------------: | -----------------------: | --------------------------------: |
| uint32_t: All large                      |  2.48 µs |            1.52 µs |       863 ns |                      890 ns |         2.42 µs |                   871 ns |                       2.9× faster |
| uint32_t: 50 % small                     |  1.43 µs |             919 ns |       520 ns |                      527 ns |         1.25 µs |                   475 ns |                       3.0× faster |
| uint32_t: 80 % small                     |   791 ns |             563 ns |       305 ns |                      303 ns |          536 ns |                   218 ns |                       3.6× faster |
| uint32_t: 90 % small                     |   584 ns |             428 ns |       232 ns |                      226 ns |          294 ns |                   136 ns |                       4.3× faster |
| uint32_t: 95 % small                     |   471 ns |             353 ns |       195 ns |                      189 ns |          172 ns |                  94.1 ns |                       5.0× faster |
| uint32_t: 99 % small                     |   378 ns |             298 ns |       168 ns |                      158 ns |         78.5 ns |                  62.2 ns |                       6.1× faster |
| uint32_t: All small                      |   352 ns |             286 ns |       159 ns |                      151 ns |           58 ns |                  54.5 ns |                       6.5× faster |
| std::string of 12 characters: All large  |  5.37 µs |            2.51 µs |      5.29 µs |                     5.31 µs |          5.3 µs |                  5.53 µs |                              same |
| std::string of 12 characters: 50 % small |  3.07 µs |            1.54 µs |      3.02 µs |                     3.05 µs |         2.83 µs |                  2.86 µs |                       1.1× faster |
| std::string of 12 characters: 80 % small |  1.68 µs |             930 ns |      1.63 µs |                     1.67 µs |         1.34 µs |                  1.29 µs |                       1.3× faster |
| std::string of 12 characters: 90 % small |  1.21 µs |             736 ns |      1.17 µs |                     1.16 µs |          824 ns |                   790 ns |                       1.5× faster |
| std::string of 12 characters: 95 % small |   981 ns |             639 ns |       905 ns |                      907 ns |          562 ns |                   568 ns |                       1.7× faster |
| std::string of 12 characters: 99 % small |   778 ns |             568 ns |       697 ns |                      690 ns |          364 ns |                   346 ns |                       2.3× faster |
| std::string of 12 characters: All small  |   712 ns |             515 ns |       640 ns |                      636 ns |          304 ns |                   298 ns |                       2.4× faster |

</details>

<details><summary>SmallSet, Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Sets                                     | std::set | std::unordered_set | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | --------------------------: | --------------: | -----------------------: | --------------------------------: |
| uint32_t: All large                      |  7.63 µs |            4.04 µs |      2.07 µs |                     1.58 µs |         6.48 µs |                  2.04 µs |                       3.7× faster |
| uint32_t: 50 % small                     |  4.26 µs |            2.53 µs |       1.2 µs |                     1.04 µs |         3.41 µs |                  1.08 µs |                       3.9× faster |
| uint32_t: 80 % small                     |  2.69 µs |            1.47 µs |       773 ns |                      542 ns |         1.48 µs |                   457 ns |                       5.9× faster |
| uint32_t: 90 % small                     |  1.55 µs |            1.27 µs |       821 ns |                      427 ns |          800 ns |                   293 ns |                       5.3× faster |
| uint32_t: 95 % small                     |   1.8 µs |            1.07 µs |       639 ns |                      379 ns |          497 ns |                   217 ns |                       8.3× faster |
| uint32_t: 99 % small                     |  1.16 µs |            1.08 µs |       546 ns |                      253 ns |          230 ns |                   138 ns |                       8.4× faster |
| uint32_t: All small                      |  1.43 µs |             859 ns |       453 ns |                      237 ns |          182 ns |                   134 ns |                        11× faster |
| std::string of 12 characters: All large  |    11 µs |            5.98 µs |      7.87 µs |                     7.83 µs |         10.2 µs |                  8.21 µs |                       1.3× faster |
| std::string of 12 characters: 50 % small |  6.27 µs |            3.62 µs |      4.59 µs |                     4.51 µs |         5.57 µs |                  4.64 µs |                       1.4× faster |
| std::string of 12 characters: 80 % small |  3.37 µs |            2.47 µs |       2.6 µs |                     2.44 µs |         2.81 µs |                  2.43 µs |                       1.4× faster |
| std::string of 12 characters: 90 % small |  2.36 µs |            2.06 µs |       1.9 µs |                     1.75 µs |         1.89 µs |                  1.71 µs |                       1.4× faster |
| std::string of 12 characters: 95 % small |  1.96 µs |            1.87 µs |      1.56 µs |                      1.4 µs |         1.41 µs |                  1.33 µs |                       1.5× faster |
| std::string of 12 characters: 99 % small |  1.59 µs |            1.73 µs |      1.29 µs |                     1.11 µs |         1.04 µs |                   1.1 µs |                       1.4× faster |
| std::string of 12 characters: All small  |   1.5 µs |            1.64 µs |      1.21 µs |                     1.04 µs |          947 ns |                  1.06 µs |                       1.4× faster |

</details>

<details><summary>SmallSet, MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Sets                                     | std::set | std::unordered_set | amc::FlatSet | FlatSet, SmallVector<T, 16> | SmallSet<T, 16> | SmallSet<T, 16, FlatSet> | SmallSet with FlatSet vs std::set |
| ---------------------------------------- | -------: | -----------------: | -----------: | --------------------------: | --------------: | -----------------------: | --------------------------------: |
| uint32_t: All large                      |  7.57 µs |             3.7 µs |      2.19 µs |                     2.17 µs |         7.56 µs |                  1.85 µs |                       4.1× faster |
| uint32_t: 50 % small                     |  4.75 µs |            2.26 µs |      1.33 µs |                     1.24 µs |         3.96 µs |                     1 µs |                       4.7× faster |
| uint32_t: 80 % small                     |  2.98 µs |            1.46 µs |       799 ns |                      667 ns |         1.72 µs |                   479 ns |                       6.2× faster |
| uint32_t: 90 % small                     |  2.28 µs |            1.09 µs |       634 ns |                      474 ns |          939 ns |                   301 ns |                       7.6× faster |
| uint32_t: 95 % small                     |  1.93 µs |             950 ns |       532 ns |                      380 ns |          551 ns |                   210 ns |                       9.2× faster |
| uint32_t: 99 % small                     |  1.65 µs |             855 ns |       462 ns |                      301 ns |          254 ns |                   138 ns |                        12× faster |
| uint32_t: All small                      |  1.61 µs |             814 ns |       439 ns |                      282 ns |          172 ns |                   119 ns |                        14× faster |
| std::string of 12 characters: All large  |  11.3 µs |            5.64 µs |      9.75 µs |                     9.04 µs |         12.3 µs |                  9.65 µs |                       1.2× faster |
| std::string of 12 characters: 50 % small |  6.62 µs |            3.61 µs |      5.89 µs |                     5.27 µs |          6.8 µs |                  5.56 µs |                       1.2× faster |
| std::string of 12 characters: 80 % small |  3.77 µs |             2.5 µs |      3.54 µs |                      2.9 µs |         3.54 µs |                  2.95 µs |                       1.3× faster |
| std::string of 12 characters: 90 % small |  2.78 µs |            2.08 µs |      2.68 µs |                      2.1 µs |         2.41 µs |                   2.1 µs |                       1.3× faster |
| std::string of 12 characters: 95 % small |  2.29 µs |            1.88 µs |      2.26 µs |                     1.66 µs |         1.87 µs |                  1.66 µs |                       1.4× faster |
| std::string of 12 characters: 99 % small |  1.88 µs |            1.73 µs |       1.9 µs |                     1.32 µs |         1.43 µs |                  1.32 µs |                       1.4× faster |
| std::string of 12 characters: All small  |  1.77 µs |            1.65 µs |      1.79 µs |                     1.22 µs |          1.3 µs |                  1.23 µs |                       1.4× faster |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), GCC 13</summary>

| Elements                            | std::set          | std::unordered_set | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: |
| uint32_t: 2                         | 10.4 ns / 5.34 ns |   18.8 ns / 6.7 ns | 11.4 ns / 6.37 ns |           4.22 ns / 6.46 ns | 1.65 ns / 5.75 ns |        1.64 ns / 5.05 ns |
| uint32_t: 4                         | 14.2 ns / 8.42 ns |  15.4 ns / 6.71 ns | 13.7 ns / 3.54 ns |           6.93 ns / 8.03 ns | 1.62 ns / 5.81 ns |        1.54 ns / 5.28 ns |
| uint32_t: 8                         |   18 ns / 9.16 ns |  15.1 ns / 9.18 ns | 13.8 ns / 2.73 ns |           9.24 ns / 8.64 ns | 1.79 ns / 5.96 ns |        1.77 ns / 5.61 ns |
| uint32_t: 16                        | 25.5 ns / 12.5 ns |  21.1 ns / 12.6 ns | 14.6 ns / 3.99 ns |           11.7 ns / 9.98 ns | 2.61 ns / 6.59 ns |        2.68 ns / 6.32 ns |
| uint32_t: 32                        | 31.1 ns / 14.8 ns |  25.3 ns / 11.6 ns | 15.4 ns / 3.97 ns |           14.3 ns / 10.9 ns | 29.2 ns / 14.9 ns |        14.1 ns / 3.92 ns |
| uint32_t: 64                        | 35.6 ns / 18.1 ns |  26.1 ns / 12.1 ns | 16.7 ns / 4.36 ns |           16.4 ns / 11.8 ns | 34.5 ns / 18.5 ns |          16 ns / 4.49 ns |
| uint32_t: 128                       | 37.7 ns / 21.8 ns |  26.1 ns / 11.9 ns | 18.2 ns / 5.11 ns |           18.2 ns / 12.8 ns | 38.6 ns / 21.1 ns |          18 ns / 5.17 ns |
| uint32_t: 256                       | 40.2 ns / 24.9 ns |    27.8 ns / 14 ns | 20.3 ns / 5.58 ns |           20.4 ns / 13.6 ns | 41.6 ns / 24.2 ns |        20.1 ns / 5.62 ns |
| uint32_t: 512                       | 41.3 ns / 28.2 ns |    30.9 ns / 14 ns | 22.8 ns / 6.47 ns |           23.1 ns / 14.9 ns | 43.6 ns / 27.6 ns |        22.8 ns / 6.47 ns |
| uint32_t: 1 024                     |   43.7 ns / 34 ns |  32.3 ns / 14.3 ns | 26.2 ns / 7.22 ns |           26.6 ns / 15.8 ns | 45.7 ns / 32.7 ns |        26.1 ns / 7.04 ns |
| uint32_t: 2 048                     |   47.7 ns / 42 ns |  32.8 ns / 14.9 ns | 31.8 ns / 8.02 ns |           32.2 ns / 16.8 ns | 50.3 ns / 39.1 ns |        31.6 ns / 7.73 ns |
| uint32_t: 4 096                     | 51.6 ns / 49.6 ns |  33.4 ns / 14.9 ns | 42.5 ns / 8.87 ns |               42 ns / 18 ns |   54 ns / 47.9 ns |        41.4 ns / 8.54 ns |
| std::string of 12 characters: 2     | 18.3 ns / 10.8 ns |   24.8 ns / 8.6 ns |   15 ns / 10.7 ns |             9.98 ns / 12 ns | 5.66 ns / 11.4 ns |        6.06 ns / 11.2 ns |
| std::string of 12 characters: 4     | 23.9 ns / 18.6 ns |  21.8 ns / 9.84 ns | 18.7 ns / 16.7 ns |           15.3 ns / 18.1 ns | 7.58 ns / 12.3 ns |        8.37 ns / 12.4 ns |
| std::string of 12 characters: 8     | 28.7 ns / 21.2 ns |  23.3 ns / 13.1 ns | 23.3 ns / 19.2 ns |           21.1 ns / 21.5 ns | 9.51 ns / 18.5 ns |        10.4 ns / 17.6 ns |
| std::string of 12 characters: 16    | 40.5 ns / 26.3 ns |  33.7 ns / 19.9 ns | 30.7 ns / 26.6 ns |           29.9 ns / 28.9 ns | 13.4 ns / 27.9 ns |        14.4 ns / 28.7 ns |
| std::string of 12 characters: 32    | 50.5 ns / 30.5 ns |  39.5 ns / 17.1 ns | 43.2 ns / 31.2 ns |             43 ns / 33.5 ns | 54.4 ns / 31.7 ns |          49.4 ns / 34 ns |
| std::string of 12 characters: 64    |   59.7 ns / 38 ns |  37.4 ns / 16.1 ns | 59.4 ns / 38.5 ns |           64.1 ns / 40.3 ns | 61.2 ns / 39.1 ns |          66.3 ns / 41 ns |
| std::string of 12 characters: 128   | 68.1 ns / 44.6 ns |  36.6 ns / 16.7 ns | 83.9 ns / 45.4 ns |           84.4 ns / 47.8 ns |   69.8 ns / 45 ns |          91 ns / 48.3 ns |
| std::string of 12 characters: 256   | 73.8 ns / 50.4 ns |  36.5 ns / 20.9 ns |  123 ns / 52.5 ns |            126 ns / 55.2 ns | 77.6 ns / 52.5 ns |         130 ns / 55.4 ns |
| std::string of 12 characters: 512   | 79.7 ns / 58.7 ns |  39.8 ns / 21.2 ns |  195 ns / 60.5 ns |            198 ns / 61.2 ns | 87.8 ns / 62.3 ns |         211 ns / 62.3 ns |
| std::string of 12 characters: 1 024 | 89.1 ns / 69.7 ns |  41.9 ns / 22.6 ns |  329 ns / 71.3 ns |            382 ns / 69.7 ns |   94.1 ns / 71 ns |         348 ns / 70.7 ns |
| std::string of 12 characters: 2 048 |   97.5 ns / 80 ns |    42.5 ns / 23 ns |  591 ns / 80.2 ns |            689 ns / 81.7 ns |  103 ns / 80.6 ns |           607 ns / 83 ns |
| std::string of 12 characters: 4 096 |  109 ns / 91.9 ns |    43 ns / 23.7 ns | 1.11 µs / 91.4 ns |           1.11 µs / 94.9 ns |  116 ns / 92.7 ns |        1.19 µs / 95.2 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), Clang 23</summary>

| Elements                            | std::set          | std::unordered_set | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: |
| uint32_t: 2                         | 11.2 ns / 6.65 ns |  18.1 ns / 6.72 ns | 9.48 ns / 6.54 ns |            6.7 ns / 6.56 ns | 1.68 ns / 6.42 ns |        1.73 ns / 6.25 ns |
| uint32_t: 4                         | 14.9 ns / 5.43 ns |  14.5 ns / 7.16 ns | 10.5 ns / 8.22 ns |            8.82 ns / 8.2 ns | 1.63 ns / 6.44 ns |        1.65 ns / 6.45 ns |
| uint32_t: 8                         | 18.7 ns / 6.73 ns |    14.7 ns / 10 ns |  11.4 ns / 8.7 ns |           10.5 ns / 8.89 ns | 1.88 ns / 6.79 ns |        1.99 ns / 6.81 ns |
| uint32_t: 16                        | 27.4 ns / 10.5 ns |  20.3 ns / 12.9 ns |   13.1 ns / 10 ns |             12.5 ns / 10 ns |  2.6 ns / 7.28 ns |         2.81 ns / 7.3 ns |
| uint32_t: 32                        | 33.9 ns / 12.3 ns |  24.4 ns / 11.9 ns | 14.3 ns / 10.9 ns |           14.8 ns / 10.9 ns | 30.5 ns / 10.3 ns |        14.2 ns / 11.7 ns |
| uint32_t: 64                        |   39 ns / 12.3 ns |  25.1 ns / 12.6 ns | 15.9 ns / 11.8 ns |           16.4 ns / 11.8 ns | 35.5 ns / 13.9 ns |        15.9 ns / 12.6 ns |
| uint32_t: 128                       | 42.6 ns / 13.3 ns |    26 ns / 12.2 ns | 17.6 ns / 12.9 ns |           18.1 ns / 12.8 ns | 40.3 ns / 14.7 ns |        17.7 ns / 13.7 ns |
| uint32_t: 256                       | 45.7 ns / 16.2 ns |  27.8 ns / 14.5 ns | 20.1 ns / 13.8 ns |           20.5 ns / 13.8 ns |   43.9 ns / 18 ns |        20.4 ns / 14.8 ns |
| uint32_t: 512                       | 48.7 ns / 19.9 ns |  30.7 ns / 14.5 ns |   22.5 ns / 15 ns |           23.1 ns / 14.9 ns |   48 ns / 19.8 ns |        22.7 ns / 15.7 ns |
| uint32_t: 1 024                     | 51.5 ns / 21.8 ns |  32.1 ns / 14.8 ns |   26 ns / 15.9 ns |           26.5 ns / 15.9 ns | 51.8 ns / 21.4 ns |        26.2 ns / 16.7 ns |
| uint32_t: 2 048                     | 56.4 ns / 25.4 ns |  32.7 ns / 15.6 ns |   31.7 ns / 17 ns |             32.2 ns / 17 ns | 54.7 ns / 25.7 ns |        32.4 ns / 17.8 ns |
| uint32_t: 4 096                     | 61.2 ns / 29.1 ns |    33 ns / 15.7 ns | 41.5 ns / 18.1 ns |           41.9 ns / 18.6 ns |   59.8 ns / 29 ns |        42.8 ns / 18.9 ns |
| std::string of 12 characters: 2     | 17.7 ns / 12.3 ns |  24.8 ns / 9.26 ns |   15.5 ns / 11 ns |           9.54 ns / 11.4 ns | 5.56 ns / 10.7 ns |        5.88 ns / 10.1 ns |
| std::string of 12 characters: 4     |   23 ns / 18.4 ns |  22.1 ns / 10.9 ns |   19 ns / 16.6 ns |             14.5 ns / 17 ns | 6.93 ns / 12.6 ns |        7.27 ns / 11.2 ns |
| std::string of 12 characters: 8     | 30.9 ns / 24.4 ns |  23.3 ns / 14.5 ns | 23.3 ns / 19.7 ns |           20.5 ns / 19.6 ns | 8.21 ns / 15.5 ns |        8.47 ns / 13.8 ns |
| std::string of 12 characters: 16    | 44.2 ns / 30.8 ns |  32.8 ns / 20.7 ns | 31.9 ns / 26.7 ns |             30.8 ns / 27 ns | 12.2 ns / 22.6 ns |        12.1 ns / 19.7 ns |
| std::string of 12 characters: 32    | 54.9 ns / 37.6 ns |  37.7 ns / 17.9 ns |   47 ns / 31.8 ns |           45.1 ns / 31.2 ns |   54 ns / 35.4 ns |        46.3 ns / 31.6 ns |
| std::string of 12 characters: 64    | 64.9 ns / 43.4 ns |    37.3 ns / 17 ns | 70.2 ns / 38.7 ns |           65.7 ns / 38.2 ns |   62.4 ns / 45 ns |        70.7 ns / 38.5 ns |
| std::string of 12 characters: 128   | 72.4 ns / 50.4 ns |  37.1 ns / 17.5 ns |  104 ns / 45.7 ns |            106 ns / 45.5 ns | 70.2 ns / 50.4 ns |         108 ns / 45.3 ns |
| std::string of 12 characters: 256   | 80.6 ns / 56.8 ns |  37.6 ns / 21.8 ns |    164 ns / 52 ns |            164 ns / 52.3 ns |   79 ns / 58.6 ns |         175 ns / 52.2 ns |
| std::string of 12 characters: 512   | 88.5 ns / 65.9 ns |  40.7 ns / 22.1 ns |  269 ns / 57.9 ns |            303 ns / 58.1 ns | 86.4 ns / 66.3 ns |         303 ns / 58.8 ns |
| std::string of 12 characters: 1 024 | 98.1 ns / 75.1 ns |  43.6 ns / 23.3 ns |  498 ns / 70.6 ns |            494 ns / 69.8 ns | 96.1 ns / 74.9 ns |         540 ns / 70.3 ns |
| std::string of 12 characters: 2 048 |  109 ns / 85.1 ns |  44.8 ns / 23.8 ns |  902 ns / 81.9 ns |            911 ns / 81.9 ns |  107 ns / 84.8 ns |         994 ns / 80.9 ns |
| std::string of 12 characters: 4 096 |  118 ns / 97.1 ns |  43.2 ns / 24.5 ns | 1.77 µs / 95.8 ns |           1.75 µs / 96.9 ns |  119 ns / 96.7 ns |        1.91 µs / 96.5 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), Clang 23 (Windows) on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements                            | std::set          | std::unordered_set | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: |
| uint32_t: 2                         | 86.1 ns / 11.4 ns |   116 ns / 11.4 ns | 69.9 ns / 9.35 ns |           10.9 ns / 10.4 ns | 30.9 ns / 8.17 ns |        3.07 ns / 7.97 ns |
| uint32_t: 4                         | 76.7 ns / 15.9 ns |  93.1 ns / 14.8 ns | 53.1 ns / 11.7 ns |             15.2 ns / 12 ns | 16.4 ns / 8.68 ns |        3.42 ns / 8.56 ns |
| uint32_t: 8                         | 81.1 ns / 17.3 ns |    72.8 ns / 14 ns | 46.6 ns / 12.9 ns |             17.1 ns / 13 ns | 10.2 ns / 9.53 ns |          4.16 ns / 10 ns |
| uint32_t: 16                        |  135 ns / 22.2 ns |    72 ns / 12.4 ns | 32.3 ns / 14.7 ns |           18.9 ns / 14.8 ns | 9.24 ns / 11.7 ns |        6.09 ns / 12.7 ns |
| uint32_t: 32                        |  141 ns / 24.8 ns |    87 ns / 14.4 ns | 32.3 ns / 15.7 ns |             24.2 ns / 16 ns |  127 ns / 23.3 ns |        26.7 ns / 18.6 ns |
| uint32_t: 64                        |  152 ns / 26.7 ns |  82.7 ns / 16.5 ns | 35.2 ns / 17.5 ns |           30.2 ns / 17.5 ns |  128 ns / 28.4 ns |        31.6 ns / 19.2 ns |
| uint32_t: 128                       |  133 ns / 29.8 ns |  82.5 ns / 11.9 ns | 34.8 ns / 18.6 ns |           34.1 ns / 18.8 ns |  128 ns / 30.9 ns |        34.7 ns / 21.6 ns |
| uint32_t: 256                       |  146 ns / 33.4 ns |  76.2 ns / 15.2 ns | 39.5 ns / 20.1 ns |           40.8 ns / 20.1 ns |    132 ns / 36 ns |          40 ns / 22.8 ns |
| uint32_t: 512                       |  131 ns / 38.5 ns |  84.9 ns / 17.7 ns | 41.2 ns / 21.7 ns |             46.6 ns / 22 ns |  138 ns / 38.6 ns |          47 ns / 24.3 ns |
| uint32_t: 1 024                     |  144 ns / 45.3 ns |  80.6 ns / 18.9 ns | 56.1 ns / 23.2 ns |           57.4 ns / 23.6 ns |  142 ns / 45.9 ns |        56.2 ns / 27.5 ns |
| uint32_t: 2 048                     |  179 ns / 53.6 ns |  80.8 ns / 19.6 ns | 71.4 ns / 24.9 ns |           71.5 ns / 25.5 ns |  146 ns / 54.7 ns |          78.7 ns / 28 ns |
| uint32_t: 4 096                     |  146 ns / 61.4 ns |  79.7 ns / 20.4 ns |    117 ns / 27 ns |            109 ns / 27.2 ns |  167 ns / 62.9 ns |         107 ns / 32.2 ns |
| std::string of 12 characters: 2     | 98.1 ns / 23.1 ns |   455 ns / 22.7 ns | 65.3 ns / 38.5 ns |           20.2 ns / 23.8 ns | 42.9 ns / 20.7 ns |        8.93 ns / 17.6 ns |
| std::string of 12 characters: 4     |   91 ns / 36.7 ns |   253 ns / 24.7 ns | 61.1 ns / 33.7 ns |           29.1 ns / 34.6 ns |   37 ns / 28.2 ns |        16.1 ns / 23.3 ns |
| std::string of 12 characters: 8     |   96 ns / 47.6 ns |   188 ns / 32.2 ns | 86.7 ns / 44.3 ns |           35.2 ns / 41.2 ns | 34.5 ns / 45.1 ns |        27.1 ns / 35.3 ns |
| std::string of 12 characters: 16    |  103 ns / 51.2 ns |   138 ns / 24.7 ns |   91.6 ns / 58 ns |           52.1 ns / 50.1 ns | 47.6 ns / 80.9 ns |        48.2 ns / 65.7 ns |
| std::string of 12 characters: 32    |  113 ns / 58.3 ns |   104 ns / 27.3 ns |   95 ns / 65.3 ns |             79 ns / 59.1 ns |  151 ns / 57.5 ns |        93.6 ns / 60.8 ns |
| std::string of 12 characters: 64    |  137 ns / 62.6 ns |   105 ns / 31.6 ns | 98.6 ns / 88.7 ns |            102 ns / 70.4 ns |  152 ns / 65.8 ns |         112 ns / 69.1 ns |
| std::string of 12 characters: 128   |  142 ns / 83.3 ns |  99.5 ns / 26.9 ns |    135 ns / 87 ns |            143 ns / 79.6 ns |  169 ns / 75.2 ns |         144 ns / 79.7 ns |
| std::string of 12 characters: 256   |  150 ns / 95.2 ns |  91.4 ns / 30.4 ns |  209 ns / 94.3 ns |              207 ns / 91 ns |  162 ns / 84.2 ns |          232 ns / 136 ns |
| std::string of 12 characters: 512   |   180 ns / 108 ns |  93.3 ns / 35.5 ns |   402 ns / 106 ns |              338 ns / 98 ns |  170 ns / 96.5 ns |          411 ns / 133 ns |
| std::string of 12 characters: 1 024 |   174 ns / 107 ns |   103 ns / 37.6 ns |   765 ns / 117 ns |             660 ns / 112 ns |   174 ns / 106 ns |          646 ns / 127 ns |
| std::string of 12 characters: 2 048 |   199 ns / 131 ns |   108 ns / 42.4 ns |  1.24 µs / 136 ns |            1.31 µs / 271 ns |   178 ns / 128 ns |         1.22 µs / 150 ns |
| std::string of 12 characters: 4 096 |   242 ns / 157 ns |   107 ns / 55.1 ns |  2.53 µs / 151 ns |            2.96 µs / 179 ns |   210 ns / 156 ns |         2.42 µs / 156 ns |

</details>

<details><summary>Sets by number of elements (fill per element / lookup), MSVC 19.51 on Intel Core i7-6700 (L2 256 KiB, L3 8 MiB)</summary>

| Elements                            | std::set          | std::unordered_set | amc::FlatSet      | FlatSet, SmallVector<T, 16> | SmallSet<T, 16>   | SmallSet<T, 16, FlatSet> |
| ----------------------------------- | ----------------: | -----------------: | ----------------: | --------------------------: | ----------------: | -----------------------: |
| uint32_t: 2                         | 79.7 ns / 8.63 ns |   107 ns / 12.1 ns |   56.8 ns / 10 ns |           11.4 ns / 11.2 ns | 25.9 ns / 8.27 ns |         2.9 ns / 8.89 ns |
| uint32_t: 4                         | 74.6 ns / 14.3 ns |  83.8 ns / 14.7 ns | 51.4 ns / 12.4 ns |           14.3 ns / 13.6 ns | 14.3 ns / 8.89 ns |        2.72 ns / 9.24 ns |
| uint32_t: 8                         |   78 ns / 16.1 ns |    72 ns / 14.1 ns | 39.2 ns / 13.7 ns |             17.3 ns / 15 ns |  8.7 ns / 9.89 ns |        3.63 ns / 10.4 ns |
| uint32_t: 16                        |  124 ns / 20.8 ns |  72.7 ns / 12.9 ns | 33.2 ns / 15.6 ns |           19.7 ns / 16.9 ns | 6.85 ns / 11.9 ns |         4.4 ns / 12.4 ns |
| uint32_t: 32                        |  118 ns / 24.4 ns |    84 ns / 14.3 ns | 30.8 ns / 17.2 ns |           25.3 ns / 18.3 ns |  109 ns / 25.4 ns |          26 ns / 17.7 ns |
| uint32_t: 64                        |    126 ns / 31 ns |    72.4 ns / 17 ns | 39.8 ns / 18.7 ns |           38.5 ns / 20.6 ns |  123 ns / 32.8 ns |        31.7 ns / 19.3 ns |
| uint32_t: 128                       |    122 ns / 39 ns |  76.5 ns / 12.6 ns | 37.7 ns / 20.3 ns |           38.8 ns / 21.8 ns |  116 ns / 41.4 ns |        35.4 ns / 21.1 ns |
| uint32_t: 256                       |  128 ns / 45.8 ns |  73.2 ns / 15.2 ns | 39.6 ns / 22.1 ns |           41.5 ns / 23.6 ns |  131 ns / 47.3 ns |        39.8 ns / 22.7 ns |
| uint32_t: 512                       |    131 ns / 51 ns |    73.5 ns / 18 ns | 43.6 ns / 23.9 ns |           46.1 ns / 26.5 ns |  134 ns / 52.9 ns |        45.4 ns / 24.7 ns |
| uint32_t: 1 024                     |  139 ns / 60.7 ns |  75.4 ns / 19.4 ns | 51.9 ns / 25.8 ns |             55 ns / 28.2 ns |  133 ns / 62.2 ns |        55.1 ns / 26.5 ns |
| uint32_t: 2 048                     |  143 ns / 71.2 ns |  74.1 ns / 20.6 ns | 69.1 ns / 27.5 ns |           72.8 ns / 29.2 ns |  136 ns / 71.7 ns |        72.8 ns / 28.5 ns |
| uint32_t: 4 096                     |    151 ns / 83 ns |  72.8 ns / 21.4 ns |    103 ns / 30 ns |            107 ns / 32.2 ns |  151 ns / 83.8 ns |         107 ns / 30.9 ns |
| std::string of 12 characters: 2     |   87 ns / 23.2 ns |   356 ns / 22.4 ns | 68.4 ns / 23.4 ns |           18.5 ns / 23.7 ns | 33.3 ns / 17.8 ns |        9.66 ns / 17.5 ns |
| std::string of 12 characters: 4     | 84.2 ns / 31.7 ns |   231 ns / 24.7 ns |   65.3 ns / 32 ns |           25.5 ns / 32.9 ns | 26.6 ns / 25.4 ns |        13.8 ns / 25.8 ns |
| std::string of 12 characters: 8     | 95.5 ns / 39.3 ns |   154 ns / 31.3 ns |  125 ns / 38.6 ns |             36.8 ns / 40 ns | 32.7 ns / 43.9 ns |        26.2 ns / 45.9 ns |
| std::string of 12 characters: 16    |    109 ns / 48 ns |   126 ns / 23.7 ns |  103 ns / 47.7 ns |           51.5 ns / 48.4 ns | 54.1 ns / 75.2 ns |        49.2 ns / 77.8 ns |
| std::string of 12 characters: 32    |  124 ns / 56.4 ns |  97.1 ns / 27.2 ns |  101 ns / 55.7 ns |           75.5 ns / 56.3 ns |  148 ns / 56.8 ns |        98.1 ns / 56.2 ns |
| std::string of 12 characters: 64    |  140 ns / 66.7 ns |   102 ns / 30.9 ns |  116 ns / 65.3 ns |            102 ns / 66.1 ns |  155 ns / 67.4 ns |         114 ns / 65.6 ns |
| std::string of 12 characters: 128   |    158 ns / 78 ns |  97.2 ns / 25.7 ns |  152 ns / 77.1 ns |            144 ns / 77.5 ns |  165 ns / 78.1 ns |         151 ns / 77.5 ns |
| std::string of 12 characters: 256   |  165 ns / 90.8 ns |  90.8 ns / 29.5 ns |  226 ns / 89.3 ns |            221 ns / 89.7 ns |  166 ns / 91.1 ns |         225 ns / 89.6 ns |
| std::string of 12 characters: 512   |   177 ns / 104 ns |  90.1 ns / 33.6 ns |   367 ns / 101 ns |             365 ns / 101 ns |   179 ns / 104 ns |          365 ns / 101 ns |
| std::string of 12 characters: 1 024 |   183 ns / 116 ns |  94.7 ns / 34.6 ns |   637 ns / 112 ns |             634 ns / 112 ns |   181 ns / 116 ns |          631 ns / 112 ns |
| std::string of 12 characters: 2 048 |   189 ns / 130 ns |  96.5 ns / 37.1 ns |  1.19 µs / 124 ns |            1.19 µs / 125 ns |   191 ns / 131 ns |          1.2 µs / 124 ns |
| std::string of 12 characters: 4 096 |   219 ns / 155 ns |    98 ns / 43.7 ns |  2.35 µs / 139 ns |            2.35 µs / 140 ns |   214 ns / 154 ns |         2.36 µs / 139 ns |

</details>

<!-- END benchmark tables -->
