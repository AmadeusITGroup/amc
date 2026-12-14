
include(FetchContent)

find_package(benchmark 1.10.0 CONFIG)

if (NOT benchmark_FOUND)
  message(STATUS "Could not find local installation of google/benchmark, fetching sources")

  # Do not test google benchmark
  set (BENCHMARK_ENABLE_INSTALL OFF)
  set (BENCHMARK_ENABLE_TESTING OFF)

  # Old archive timestamps can leave benchmark objects built against an earlier version of the headers.
  set(googlebenchmark_options)
  if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    list(APPEND googlebenchmark_options DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
  endif()
  FetchContent_Declare(
    googlebenchmark
    URL https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz
    URL_HASH SHA256=acc5c7c0fbed855c4aaa2d7c3c36fb82b0c15c28f4e151e3f679c2fc0aa404af
    ${googlebenchmark_options}
  )

  FetchContent_MakeAvailable(googlebenchmark)
endif()

function(add_bench name)
  set(options)
  set(oneValueArgs)
  set(multiValueArgs)
  cmake_parse_arguments(PARSE_ARGV 1 MY "${options}" "${oneValueArgs}" "${multiValueArgs}")
  add_executable(${name} ${MY_UNPARSED_ARGUMENTS})

  target_include_directories(${name} PRIVATE ../include)
  target_include_directories(${name} PRIVATE ../test)
  target_link_libraries(${name} PRIVATE amc::amc benchmark::benchmark)
  AmcSetProjectProperties(${name})
endfunction()

add_bench(
  vectors_benchmark
  vectors_benchmark.cpp
)

add_bench(
  sets_benchmark
  sets_benchmark.cpp
)

add_bench(
  smallsets_benchmark
  smallsets_benchmark.cpp
)

# The hash containers need C++17. The benchmark of the hash maps is only built for 64-bit targets, the ones of the
# published results.
if ((NOT DEFINED CMAKE_CXX_STANDARD OR CMAKE_CXX_STANDARD GREATER_EQUAL 17) AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  add_bench(
    hashmaps_benchmark
    hashmaps_benchmark.cpp
  )

  # absl::flat_hash_map of Abseil (the Swiss tables of Google), compared with amc::HashMap. A library to compile (its
  # hash and its tables), which builds of the benchmarks only download and compile when asked (run_benchmarks.py
  # does): without it, the benchmark compares the amc maps with std::unordered_map only.
  if (AMC_BENCHMARK_ABSEIL)
    set(ABSL_PROPAGATE_CXX_STD ON)
    set(ABSL_BUILD_TESTING OFF)
    set(ABSL_ENABLE_INSTALL OFF)
    # EXCLUDE_FROM_ALL (CMake 3.28): only the libraries the benchmark links are built. SYSTEM (CMake 3.25): the
    # warnings of its headers are not ours
    set(abseil_options)
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
      set(abseil_options EXCLUDE_FROM_ALL SYSTEM)
    endif()
    FetchContent_Declare(
      abseil
      URL https://github.com/abseil/abseil-cpp/archive/refs/tags/20260817.0.tar.gz
      URL_HASH SHA256=f7e05179df39c45434cad433f5783840bb3788ef322976f9138bc6b72b3a107d
      ${abseil_options}
    )

    FetchContent_MakeAvailable(abseil)

    target_link_libraries(hashmaps_benchmark PRIVATE absl::flat_hash_map absl::hash)
    target_compile_definitions(hashmaps_benchmark PRIVATE AMC_BENCHMARK_ABSEIL)
  endif()
endif()
