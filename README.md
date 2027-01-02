[![Ubuntu](https://github.com/AmadeusITGroup/amc/actions/workflows/ubuntu.yml/badge.svg)](https://github.com/AmadeusITGroup/amc/actions/workflows/ubuntu.yml)
[![Windows](https://github.com/AmadeusITGroup/amc/actions/workflows/windows.yml/badge.svg)](https://github.com/AmadeusITGroup/amc/actions/workflows/windows.yml)
[![MacOS](https://github.com/AmadeusITGroup/amc/actions/workflows/macos.yml/badge.svg)](https://github.com/AmadeusITGroup/amc/actions/workflows/macos.yml)
[![formatted](https://github.com/AmadeusITGroup/amc/actions/workflows/clang-format-check.yml/badge.svg)](https://github.com/AmadeusITGroup/amc/actions/workflows/clang-format-check.yml)
[![codecov](https://codecov.io/gh/AmadeusITGroup/amc/branch/main/graph/badge.svg)](https://codecov.io/gh/AmadeusITGroup/amc)
[![GitHub license](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![GitHub Releases](https://img.shields.io/github/release/AmadeusITGroup/amc.svg)](https://github.com/AmadeusITGroup/amc/releases)

# amc - AMadeus (C++) Containers

Header-only C++ library of containers with the interface of `std::vector`, `std::set`, `std::unordered_map` and `std::unordered_set`, used instead of the standard ones in the Amadeus pricing and shopping engines. They are faster in two common cases:

- **Trivially relocatable elements**, which are most types (integers, pointers, structures of them, standard library types such as `std::unique_ptr` and `std::vector`, and the types which [declare it](docs/containers.md#trivially-relocatable-types), such as a structure holding a `std::unique_ptr`): the containers move them in bulk with `memcpy`, `memmove` or `realloc` when they grow, insert or erase, instead of calling a move constructor and a destructor per element.
- **Small sizes**: up to a compile-time capacity `N`, the elements are stored in the container object itself, without any allocation.

The library needs C++11 (C++17 for `SmallSet` and the hash containers), and is tested up to C++23 with GCC, Clang, MSVC, clang-cl and Apple Clang. From C++20, it is also a [module](#c20-module): `import amc;`.

## Containers

| Container                            | Header                        | Instead of                  | Storage                                                                           |
| ------------------------------------ | ----------------------------- | --------------------------- | --------------------------------------------------------------------------------- |
| `amc::vector<T>`                     | `amc/vector.hpp`              | `std::vector`               | heap, grown with `realloc` for trivially relocatable types                        |
| `amc::SmallVector<T, N>`             | `amc/smallvector.hpp`         | `std::vector`               | inline up to at least `N` elements (all that fit in its size), then heap          |
| `amc::FixedCapacityVector<T, N>`     | `amc/fixedcapacityvector.hpp` | `std::vector`               | inline, at most `N` elements: never allocates                                     |
| `amc::inplace_vector<T, N>`          | `amc/fixedcapacityvector.hpp` | C++26 `std::inplace_vector` | a `FixedCapacityVector` with the interface of `std::inplace_vector`               |
| `amc::FlatSet<T>`                    | `amc/flatset.hpp`             | `std::set`                  | sorted vector                                                                     |
| `amc::SmallSet<T, N>` (C++17)        | `amc/smallset.hpp`            | `std::set`                  | unsorted inline vector up to `N` elements, then a `std::set` or an `amc::FlatSet` |
| `amc::HashMap<K, T>` (C++17)         | `amc/hashmap.hpp`             | `std::unordered_map`        | open addressing: an index of 64 bytes buckets, the elements in an array           |
| `amc::HashSet<K>` (C++17)            | `amc/hashset.hpp`             | `std::unordered_set`        | same as `HashMap`                                                                 |
| `amc::FlatHashMap<K, T>` (C++17)     | `amc/hashmap.hpp`             | `std::unordered_map`        | open addressing: trivially relocatable elements in the slots of the index         |
| `amc::FlatHashSet<K>` (C++17)        | `amc/hashset.hpp`             | `std::unordered_set`        | same as `FlatHashMap`                                                             |
| `amc::SmallHashMap<K, T, N>` (C++17) | `amc/hashmap.hpp`             | `std::unordered_map`        | inline up to `N` elements, found by a linear search, then a `HashMap`             |
| `amc::SmallHashSet<K, N>` (C++17)    | `amc/hashset.hpp`             | `std::unordered_set`        | same as `SmallHashMap`                                                            |

```cpp
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>

#include <amc/fixedcapacityvector.hpp>
#include <amc/flatset.hpp>
#include <amc/hashmap.hpp>
#include <amc/smallset.hpp>
#include <amc/smallvector.hpp>
#include <amc/vector.hpp>

struct Message {
  std::unique_ptr<char[]> payload;  // not trivially copyable...
  std::size_t size = 0;

  using trivially_relocatable = std::true_type;  // ...but movable with memcpy: declare it
};

amc::vector<Message> messages;                  // grows with realloc, shifts elements with memmove
amc::SmallVector<int, 8> path;                  // no allocation up to 8 elements
amc::FixedCapacityVector<int, 31> salesPerDay;  // never allocates, throws std::out_of_range beyond 31 elements
amc::FlatSet<std::uint32_t> ids;                // sorted vector: compact, fast lookups, linear insertions
amc::SmallSet<std::uint32_t, 16, std::less<std::uint32_t>, amc::allocator<std::uint32_t>,
              amc::FlatSet<std::uint32_t>>
    tags;  // unsorted inline up to 16 elements, then a FlatSet
amc::HashMap<std::string, Message> messagesByName;        // elements in an array: iterated as fast as it
amc::FlatHashMap<std::uint64_t, std::uint32_t> counters;  // elements in the index: faster lookups in large tables
amc::SmallHashMap<std::uint32_t, double, 8> weights;      // linear search without allocation up to 8 elements
```

Trivially copyable types are trivially relocatable without any declaration. See the [containers guide](docs/containers.md) for each container, and for [trivially relocatable types](docs/containers.md#trivially-relocatable-types).

## Performance

Some results of the [benchmarks](docs/benchmarks.md), with GCC 13 and Clang 23 (libstdc++ 13), trade-offs included:

| Benchmark                                                                                           | Compared to                                                                   | amc                                        |
| --------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------- | ------------------------------------------ |
| Grow an `amc::vector<uint32_t>` to 1 million elements with `emplace_back`                           | `std::vector`                                                                 | 2.5× faster                                |
| Insert copies at random positions of an `amc::vector` of a trivially relocatable type owning memory | `std::vector`                                                                 | 10.5 to 14× faster                         |
| Fill and read `SmallVector<uint32_t, 16>`, 90 % of them with at most 16 elements                    | `std::vector`                                                                 | 3.0 to 3.6× faster                         |
| Chained lookups in an `amc::FlatSet<uint32_t>` of 1 million elements                                | `std::set`, `std::unordered_set`                                              | 10.2 to 10.5× and 6× faster                |
| Fill `SmallSet<uint32_t, 16>` with a `FlatSet` as set type, all of them small                       | `std::set`                                                                    | 6.6 to 8.4× faster                         |
| Insert at the end and erase at the front of an `amc::vector` of a type owning memory                | `std::vector`                                                                 | 1.3 to 1.5× slower                         |
| Insert 200 random values in a `FlatSet` of a non trivially relocatable type                         | `std::set`                                                                    | 4.1 to 4.5× slower                         |
| Erase all the elements of a `FlatSet<uint32_t>` of 100 000 elements                                 | `std::set`                                                                    | 4.4× slower                                |
| Build an `amc::HashMap<uint32_t, uint32_t>` of 1 million elements                                   | `std::unordered_map`, `absl::flat_hash_map`                                   | 13.5 to 14.5× and 1.3× faster              |
| Erase and insert at constant size in an `amc::HashMap<uint32_t, uint32_t>` of 1 million elements    | `std::unordered_map`, `absl::flat_hash_map`                                   | 15 to 16.5× and 2.9 to 3.3× faster         |
| Unsuccessful lookups in a churned `amc::HashMap<uint32_t, uint32_t>`, 36 400 or 1 165 000 elements  | `absl::flat_hash_map`                                                         | 2.1 to 2.3× and 1.15 to 1.4× faster        |
| Fill, look up and iterate `SmallHashMap<uint32_t, uint32_t, 8>`, 90 % of them small                 | `std::unordered_map`                                                          | 4.8 to 4.85× faster                        |
| Successful lookups in an `amc::FlatHashMap<uint32_t, uint32_t>` of 1 million elements               | `amc::HashMap`, `absl::flat_hash_map`                                         | 1.35 to 1.55× and 1.05 to 1.4× faster      |
| Lookups then computation in an `amc::FlatHashMap<uint32_t, uint32_t>` of 1 million elements         | `amc::HashMap`, `absl::flat_hash_map`                                         | 1.6× and 1.35× faster                      |
| Mean of 7 workloads (build, lookups, churn, iteration) on `amc::HashMap`s of integers or strings    | `ankerl::unordered_dense`, `boost::unordered_flat_map`, `absl::flat_hash_map` | 1.15×, 1.55× and 1.65× faster              |
| Successful lookups in an `amc::HashMap<uint32_t, uint32_t>` of 1 million elements                   | `absl::flat_hash_map`                                                         | 1.1 to 1.3× slower                         |
| Mean of the successful lookups in `amc::HashMap`s of integers or strings                            | `boost::unordered_flat_map`, `absl::flat_hash_map`                            | 1.01 to 1.19× slower                       |

## Drop-in compatibility

The containers have the interface of C++17 `std::vector`, `std::set`, `std::unordered_map` and `std::unordered_set`, with the C++20 and C++23 additions (`<=>`, `erase_if`, `contains`, `insert_range`...) and the heterogeneous insertions of C++26 for the hash containers: in most code, switching from `std::vector` to `amc::vector`, from `std::set` to `amc::FlatSet`, or from `std::unordered_map` to `amc::HashMap`, is a change of type. They handle the corner cases of the standard (arguments aliasing the container, single pass input iterators, allocator propagation...). Their differences are mostly the price of their optimizations:

| Area                 | Difference from the standard containers                                                                                                                                                                                                                                        | Containers                                                     |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------- |
| `size_type`          | `std::uint32_t` by default (the smallest type holding `N` for `FixedCapacityVector`): `max_size()` is 2^32 - 1 (about 1.2 billion elements for the hash containers, which throw `std::overflow_error` beyond), and larger counts wrap around when converted at the call. It is a template parameter. | vectors, `FlatSet`, hash containers                            |
| Allocator            | `amc::allocator` (`malloc`, `realloc`, `free`) by default. The `construct` and `destroy` members of allocators are not called: `std::pmr` and scoped allocators do not propagate to the elements.                                                                              | `amc::vector`, `SmallVector`, `FlatSet`, `SmallSet`            |
| Iterators            | raw pointers                                                                                                                                                                                                                                                                   | vectors, `FlatSet`                                             |
| Relocation           | trivially relocatable elements are moved with `memcpy`: their move constructors and destructors are not called                                                                                                                                                                 | vectors, `FlatSet`, `SmallSet`, hash containers                |
| Inline storage       | move and `swap` move the inline elements: O(N), iterators do not follow them, `noexcept` only if moving `T` is                                                                                                                                                                 | `SmallVector`, `FixedCapacityVector`, `SmallSet`, `SmallHashMap`, `SmallHashSet` (while small) |
| Sorted vector        | insertions and erasures are O(n) and invalidate iterators, the elements must be movable                                                                                                                                                                                        | `FlatSet`                                                      |
| Unsorted small state | iteration in insertion order, no `lower_bound`, `upper_bound` nor `equal_range`, `end()` invalidated by insertions and erasures                                                                                                                                                | `SmallSet`                                                     |
| Hash tables          | open addressing: an insertion which grows the table (or rebuilds the index of a `FlatHashMap` or `FlatHashSet`) invalidates all the iterators and references, any insertion the iterators of a `FlatHashMap` or `FlatHashSet`, an erasure only the ones of the erased element. Forward iterators, in a deterministic order (the order of insertion until an erasure) except for `FlatHashMap` and `FlatHashSet`, no bucket interface beyond `bucket_count()` (no `bucket(k)`, `bucket_size(n)` nor local iterators), a maximum load factor of 0.75 by default. The elements must be movable | `HashMap`, `HashSet`, `FlatHashMap`, `FlatHashSet`, `SmallHashMap`, `SmallHashSet` |
| Exceptions           | growth moves the elements even if their move constructor may throw (`std::vector` copies them if it can): basic guarantee only. Exceeding `max_size()` throws `std::overflow_error` (`std::out_of_range` by default for `FixedCapacityVector`) instead of `std::length_error`. | vectors                                                        |
| AddressSanitizer     | the slots without element are poisoned, so that their use is reported (use-after-poison), like a freed node of the standard containers: a copy of the bytes of a container by the program (`memcpy`, `memcmp`) is reported too, and a `FixedCapacityVector` is not trivially destructible. The hash tables may also move their storage at each insertion beyond the size given to `reserve`, so that the references kept across them are reported, and are 8 bytes larger on 64-bit platforms, in another inline namespace, `amc::hv2_checked` instead of `amc::hv2`, so that a table passed to code built without the sanitizer fails to link ([details](docs/containers.md#addresssanitizer-annotations)) | all |
| Inheritance          | deriving from the containers is undefined behavior                                                                                                                                                                                                                                                                                              |
| Not provided         | `constexpr`, class template argument deduction for the vectors and the hash containers, the packed `vector<bool>`, `std::from_range` constructors and heterogeneous `erase` and `extract` (C++23) for the vectors and the sorted sets, multimaps and multisets. Call `erase(c, x)` and `erase_if(c, pred)` unqualified, not `std::erase`. | all                                                            |

The [compatibility page](docs/compatibility.md) lists, container by container, what behaves like the standard and every known difference.

## Integration

amc is a CMake interface library: link the `amc::amc` target, or add its `include` directory to the include path of any build system.

With [FetchContent](https://cmake.org/cmake/help/latest/module/FetchContent.html) or `add_subdirectory` (CMake 3.21 or later):

```cmake
include(FetchContent)
FetchContent_Declare(
  amc
  GIT_REPOSITORY https://github.com/AmadeusITGroup/amc.git
  GIT_TAG        main  # or a release tag, for reproducible builds
)
FetchContent_MakeAvailable(amc)

target_link_libraries(my_target PRIVATE amc::amc)
```

Or once installed (`cmake --install <build directory>`, which installs the headers and a CMake package):

```cmake
find_package(amc CONFIG REQUIRED)
target_link_libraries(my_target PRIVATE amc::amc)
```

A few non-standard members (`append`, `pop_back_val`, `swap2`, the vector stealing of `FlatSet`...) are only declared if `AMC_NONSTD_FEATURES` is defined. Define it in all the translation units of the program, as it changes the class definitions: `target_compile_definitions(my_target PUBLIC AMC_NONSTD_FEATURES)`. See the [list of extensions](docs/containers.md#non-standard-extensions).

### C++20 module

`import amc;` provides all the containers without parsing their headers. On a translation unit using 6 vector types, it compiles 19 to 25 % faster than with `#include <amc/vector.hpp>` at `-O0`, and 5 to 17 % at `-O2` (Clang 23 and libstdc++ 13, in C++20 and C++23).

With CMake 3.28 or later, the `AMC_ENABLE_MODULE` option adds the `amc::module` target, which builds the module interface unit `include/amc/amc.cppm` in the build of its consumers:

```cmake
cmake_minimum_required(VERSION 3.28)  # scans the C++20 sources for imports

set(AMC_ENABLE_MODULE ON)  # before FetchContent_MakeAvailable(amc), or -DAMC_ENABLE_MODULE=ON when installing amc
# ...
target_link_libraries(my_target PRIVATE amc::module)
```

```cpp
#include <cstdint>  // the module does not export the standard names it uses

import amc;

amc::SmallVector<std::uint32_t, 8> path;
```

It needs a generator and a compiler supporting C++20 modules in CMake: Ninja or Visual Studio, and Clang with `clang-scan-deps`, GCC 15 or later (not with `-fsanitize=undefined`, which makes GCC crash building any module), or MSVC 2022 or later. The module exports the public names of the headers, which declare the same entities: a program can import it in some translation units and include the headers in others, or do both in the same one (headers first). Like with the headers, `AMC_NONSTD_FEATURES` must be defined in the whole program or nowhere, and compilers do not diagnose a mismatch: `-DAMC_MODULE_NONSTD_FEATURES=ON` builds the module with the extensions, and defines `AMC_NONSTD_FEATURES` for the targets linking `amc::module`. The same goes for the macros of the [trivially relocatable standard types](docs/containers.md#trivially-relocatable-types), which their CMake options define for the targets linking `amc::amc`, `amc::module` included. The module and its importers must also be built with exceptions enabled or disabled alike, and with or without AddressSanitizer alike (the module has the [AddressSanitizer annotations](docs/containers.md#addresssanitizer-annotations) of the containers if it is built with it, and its hash tables are then larger). Modules do not export macros: include `<amc/config.hpp>` for the `AMC_*` ones.

## Building the tests and benchmarks

The unit tests ([GoogleTest](https://github.com/google/googletest)) and the benchmarks ([Google Benchmark](https://github.com/google/benchmark)) are built when amc is the main project (CMake 3.21 or later), in C++20 unless `CMAKE_CXX_STANDARD` says otherwise. CMake fetches them if they are not installed (Google Benchmark 1.10.0 or newer is required). After upgrading Google Benchmark in an existing build, clean and rebuild the benchmark targets to avoid linking objects compiled against older headers. With `AMC_BENCHMARK_ABSEIL`, which `benchmark/run_benchmarks.py` sets, it also fetches and compiles [Abseil](https://github.com/abseil/abseil-cpp), whose `absl::flat_hash_map` the hash map benchmarks compare with `amc::HashMap`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

| CMake option                           | Description                                                                                                                                                                                      | Default                              |
| -------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------ |
| `AMC_ENABLE_TESTS`                     | Build the unit tests                                                                                                                                                                             | `ON` for the main project            |
| `AMC_ENABLE_BENCHMARKS`                | Build the benchmarks                                                                                                                                                                             | `ON` for the main project, not Debug |
| `AMC_BENCHMARK_ABSEIL`                 | Download and compile [Abseil](https://github.com/abseil/abseil-cpp), to compare the hash maps with `absl::flat_hash_map` in the benchmarks (64-bit targets)                                      | `OFF`                                |
| `AMC_ENABLE_ASAN`                      | Build with the address and undefined behavior sanitizers (GCC and Clang)                                                                                                                         | `OFF`                                |
| `AMC_ENABLE_COVERAGE`                  | Instrument the unit tests for code coverage, and add a `coverage` target (Clang)                                                                                                                 | `OFF`                                |
| `AMC_ENABLE_FUZZING`                   | Build `hashtables_fuzz`, the libFuzzer executable of the differential test of the hash tables (Clang)                                                                                            | `OFF`                                |
| `AMC_ENABLE_NATVIS_TEST`               | Add `natvis_test`, the test of the natvis visualizers in the debugger of Visual Studio, which it starts (MSVC and clang-cl, Debug)                                                               | `OFF`                                |
| `AMC_WARNINGS_AS_ERRORS`               | Treat warnings as errors in Debug builds of the unit tests and benchmarks                                                                                                                        | `OFF`                                |
| `AMC_PEDANTIC`                         | Build the unit tests and benchmarks without the [non-standard extensions](docs/containers.md#non-standard-extensions)                                                                            | `OFF`                                |
| `AMC_ENABLE_MODULE`                    | Add the `amc::module` target, providing the [C++20 module](#c20-module) `amc` (CMake 3.28 or later)                                                                                              | `OFF`                                |
| `AMC_MODULE_NONSTD_FEATURES`           | Build the module with the non-standard extensions, and define `AMC_NONSTD_FEATURES` for the targets linking `amc::module`                                                                        | `OFF`                                |
| `AMC_STD_TRIVIALLY_RELOCATABLE`        | Declare the [standard library types](docs/containers.md#trivially-relocatable-types) trivially relocatable (`OFF` defines `AMC_NO_STD_TRIVIALLY_RELOCATABLE` for the targets linking `amc::amc`) | `ON`                                 |
| `AMC_STD_STRING_TRIVIALLY_RELOCATABLE` | Declare [`std::string`](docs/containers.md#trivially-relocatable-types) trivially relocatable where it is: libc++, MSVC STL in Release (defines the macro for the targets linking `amc::amc`)    | `OFF`                                |
| `AMC_STD_DEQUE_TRIVIALLY_RELOCATABLE`  | Declare [`std::deque`](docs/containers.md#trivially-relocatable-types) trivially relocatable where it is: libstdc++, libc++ (defines the macro for the targets linking `amc::amc`)               | `OFF`                                |

Code coverage uses [LLVM source-based code coverage](https://clang.llvm.org/docs/SourceBasedCodeCoverage.html), so it needs Clang, `llvm-profdata` and `llvm-cov` of the same version (package `llvm-<version>` on Debian and Ubuntu), and Python 3:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++ -DAMC_ENABLE_COVERAGE=ON
cmake --build build --target coverage
```

It runs the unit tests and prints the coverage of each header. The report, with line and branch counts, is written to `build/coverage/html/index.html`, and an lcov export to `build/coverage/amc.lcov`. The lcov export leaves out the lines that no test can execute, marked in the sources with the lcov markers `LCOV_EXCL_LINE` (one line) or `LCOV_EXCL_START` and `LCOV_EXCL_STOP` (the lines between them), which `llvm-cov` does not know (the HTML report still counts them).

The CI measures the coverage twice, without and with `AMC_ENABLE_ASAN`: the AddressSanitizer annotations of the containers only exist with the sanitizer, and the tests of allocation failures only run without it. Codecov merges the two reports.

The hash tables also have a differential test, `test/hashtables_fuzz.cpp`: sequences of operations decoded from an input are applied to the tables and to models of them, with exceptions thrown by the allocations, the elements, the hash functions or the key equality predicates, and the tables must match the models and keep their exception guarantees. The test `hashtables_fuzz_test` runs pseudo-random inputs, then shorter ones whose operations fail at each of their calls in turn (`AMC_FUZZ_RUNS`, `AMC_FUZZ_SWEEPS` and `AMC_FUZZ_SEED` set their numbers and seed), or replays the input files given as arguments. With `AMC_ENABLE_FUZZING`, `hashtables_fuzz` searches for failing inputs with [libFuzzer](https://llvm.org/docs/LibFuzzer.html), the sanitizers enabled:

```bash
cmake -S . -B build-fuzz -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++ -DAMC_ENABLE_FUZZING=ON
cmake --build build-fuzz --target hashtables_fuzz
mkdir -p corpus && build-fuzz/test/hashtables_fuzz -workers=8 -jobs=8 -max_total_time=600 -max_len=4096 -len_control=0 corpus
```

It is compiled with `-O1` and the assertions of the headers, whatever the build type. Both executables lower the thresholds from which the hash tables hash keys ahead of their accesses (`AMC_HASHTABLE_TEST_THRESHOLDS`, for tests only), so that their tables of a few hundred elements take these paths too. A failing input is written to a `crash-*` file: `hashtables_fuzz crash-*` replays it, with `AMC_FUZZ_TRACE=1` to print the operations. With `AMC_FUZZ_SWEEP=1`, each operation of each input fails at each of its calls in turn: `AMC_FUZZ_SWEEP=1 hashtables_fuzz -runs=0 corpus` replays a corpus this way.

The workflow `fuzz.yml` fuzzes the hash tables twice a week, and for 10 minutes on the pull requests changing them: libFuzzer on corpora kept in the Actions cache, and `hashtables_fuzz_test` with new seeds with GCC, in 32 bits with and without SSE2 and on aarch64. A failing run keeps the failing inputs as artifacts.

The CI builds and tests amc with GCC 8 to 13, Clang 17, 19, 20, 21 and 23 (Linux), MSVC 2022 and clang-cl (Windows, 32 and 64-bit) and Apple Clang (macOS), in C++17, C++20 and C++23, with and without the sanitizers (address and undefined behavior, thread, memory) and the non-standard extensions. It tests the C++20 module with Clang 19 and 21, GCC 15 and MSVC 2022.

## Documentation

- [Containers guide](docs/containers.md): choosing a container, trivially relocatable types, details of each container, [debugger visualizers](docs/containers.md#debugger-visualizers) (GDB, Visual Studio), non-standard extensions.
- [Design of the hash tables](docs/hashtables.md): index, overflow counters, hash function and salt, dense and flat storages, with the measurements behind them.
- [Compatibility](docs/compatibility.md): similarities and differences with `std::vector`, `std::inplace_vector`, `std::set`, `std::unordered_map` and `std::unordered_set`.
- [Benchmarks](docs/benchmarks.md): charts, analysis and numbers.

## License

[MIT](LICENSE)
