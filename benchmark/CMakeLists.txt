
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
