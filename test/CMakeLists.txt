

# From C++20, gtest-printers.h of GoogleTest 1.17 converts a char8_t to a char32_t, which Clang 22 warns about by default
# (-Wcharacter-conversion): GoogleTest compiles itself with -WX with clang-cl, and its headers may not be system headers
# of the tests with the Visual Studio generators.
set(AMC_GTEST_COMPILE_OPTIONS)
if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag(-Wcharacter-conversion AMC_HAS_WCHARACTER_CONVERSION)
  if (AMC_HAS_WCHARACTER_CONVERSION)
    set(AMC_GTEST_COMPILE_OPTIONS -Wno-character-conversion)
  endif()
endif()

find_package(GTest CONFIG)
if (NOT GTest_FOUND)

  message(STATUS "Could not find local installation of Gtest, fetching sources")

  include(FetchContent)

  FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
    URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )

  # For Windows: Prevent overriding the parent project's compiler/linker settings
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

  FetchContent_MakeAvailable(googletest)

  # Include GoogleTest headers as system headers, like those of an installed GoogleTest (imported targets): their
  # warnings are not ours (AMC_WARNINGS_AS_ERRORS)
  foreach(gtest_target gtest gmock)
    get_target_property(gtest_include_dirs ${gtest_target} INTERFACE_INCLUDE_DIRECTORIES)
    if (gtest_include_dirs)
      set_target_properties(${gtest_target} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${gtest_include_dirs}")
    endif()
  endforeach()
  foreach(gtest_target gtest gtest_main gmock gmock_main)
    target_compile_options(${gtest_target} PRIVATE ${AMC_GTEST_COMPILE_OPTIONS})
  endforeach()
endif()

enable_testing()

if (AMC_ENABLE_COVERAGE)
  if (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR MSVC)
    message(FATAL_ERROR "AMC_ENABLE_COVERAGE requires Clang (LLVM source-based code coverage)")
  endif()

  # The LLVM tools must match the compiler version: search next to the real compiler first (/usr/lib/llvm-<N>/bin,
  # Xcode toolchain), then for the versioned names of the apt.llvm.org packages (llvm-cov-<N>).
  string(REGEX MATCH "^[0-9]+" AMC_CLANG_MAJOR "${CMAKE_CXX_COMPILER_VERSION}")
  get_filename_component(AMC_LLVM_BIN_DIR "${CMAKE_CXX_COMPILER}" REALPATH)
  get_filename_component(AMC_LLVM_BIN_DIR "${AMC_LLVM_BIN_DIR}" DIRECTORY)
  find_program(AMC_LLVM_PROFDATA NAMES llvm-profdata-${AMC_CLANG_MAJOR} llvm-profdata HINTS ${AMC_LLVM_BIN_DIR})
  find_program(AMC_LLVM_COV NAMES llvm-cov-${AMC_CLANG_MAJOR} llvm-cov HINTS ${AMC_LLVM_BIN_DIR})
  find_program(AMC_LLVM_CXXFILT NAMES llvm-cxxfilt-${AMC_CLANG_MAJOR} llvm-cxxfilt c++filt HINTS ${AMC_LLVM_BIN_DIR})
  if (NOT AMC_LLVM_PROFDATA OR NOT AMC_LLVM_COV)
    message(FATAL_ERROR "AMC_ENABLE_COVERAGE requires llvm-profdata and llvm-cov (package llvm-${AMC_CLANG_MAJOR}), "
                        "set AMC_LLVM_PROFDATA and AMC_LLVM_COV to their paths if they are not found automatically")
  endif()
  # For lcov_exclude.py, which removes the lines marked LCOV_EXCL_* from the lcov export
  find_package(Python3 COMPONENTS Interpreter)
  if (NOT Python3_Interpreter_FOUND)
    message(FATAL_ERROR "AMC_ENABLE_COVERAGE requires Python 3")
  endif()

  set(AMC_COVERAGE_DIR ${PROJECT_BINARY_DIR}/coverage)
  message(STATUS "[amc] Code coverage with ${AMC_LLVM_COV}, run target 'coverage' for a report in ${AMC_COVERAGE_DIR}")
endif()

# Create a unit test with google test.
# NO_GTEST: plain executable reporting failures with its exit code, for tests compiled with a standard older than C++17
#           (that google test requires), set with CXX_STANDARD.
# MODULE: test importing the amc C++20 module, which defines AMC_NONSTD_FEATURES for it (AMC_MODULE_NONSTD_FEATURES).
function(add_unit_test name)
   set(options NO_GTEST MODULE)
   set(oneValueArgs CXX_STANDARD)
   set(multiValueArgs)
   cmake_parse_arguments(PARSE_ARGV 1 MY "${options}" "${oneValueArgs}" "${multiValueArgs}")

   add_executable(${name} ${MY_UNPARSED_ARGUMENTS})
   if (NOT MY_NO_GTEST)
     # gmock_main brings gmock and gtest after it: listing them too repeats them on the link line, which the Apple linker
     # warns about ("ignoring duplicate libraries")
     target_link_libraries(${name} PRIVATE GTest::gmock_main)
     target_compile_options(${name} PRIVATE ${AMC_GTEST_COMPILE_OPTIONS})
   endif()
   if (MY_CXX_STANDARD)
     set_target_properties(${name} PROPERTIES CXX_STANDARD ${MY_CXX_STANDARD} CXX_STANDARD_REQUIRED ON)
   endif()
   target_include_directories(${name} PRIVATE ../include)
   # the compile definitions of the options AMC_STD_TRIVIALLY_RELOCATABLE, AMC_STD_STRING_TRIVIALLY_RELOCATABLE and
   # AMC_STD_DEQUE_TRIVIALLY_RELOCATABLE
   target_link_libraries(${name} PRIVATE amc::amc)
   if (MY_MODULE)
     target_link_libraries(${name} PRIVATE amc::module)
     # Not scanned by default: the policy CMP0155 is not set, as the project supports CMake versions without modules
     set_target_properties(${name} PROPERTIES CXX_SCAN_FOR_MODULES ON)
     AmcSetProjectProperties(${name} NO_NONSTD_FEATURES MODULE)
   else()
     AmcSetProjectProperties(${name})
   endif()

   add_test(NAME ${name} COMMAND ${name})
   # Cancels tests if they last an abnormal time.
   set_tests_properties(${name} PROPERTIES TIMEOUT 600)
   if (AMC_ENABLE_ASAN AND NOT MSVC)
     set_tests_properties(${name} PROPERTIES
                          ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1 abort_on_error=1 print_stacktrace=1; LSAN_OPTIONS=detect_leaks=1 malloc_context_size=2 print_suppressions=0"
                          WORKING_DIRECTORY ${CMAKE_HOME_DIRECTORY})
   endif()
   if (AMC_ENABLE_COVERAGE)
     # Only the tests are instrumented, not GoogleTest. NDEBUG, otherwise each assert counts as a branch never taken.
     target_compile_definitions(${name} PRIVATE NDEBUG)
     target_compile_options(${name} PRIVATE -fprofile-instr-generate -fcoverage-mapping)
     target_link_options(${name} PRIVATE -fprofile-instr-generate)
     # One raw profile per process (%p), in a directory that the 'coverage' target merges as a whole
     set_property(TEST ${name} APPEND PROPERTY
                  ENVIRONMENT "LLVM_PROFILE_FILE=${AMC_COVERAGE_DIR}/profraw/${name}-%p.profraw")
   endif()
endfunction()

add_unit_test(
  amc_isdetected_test
  amc_isdetected_test.cpp
)

add_unit_test(
  vectors_test
  vectors_test.cpp
)

add_unit_test(
  sets_test
  sets_test.cpp
)

add_unit_test(
  hashtables_test
  hashtables_test.cpp
  hashtables_details_test.cpp
  hashtables_order_test.cpp
  hashtables_storage_test.cpp
  hashtables_erasure_test.cpp
  hashtables_api_test.cpp
  hashtables_ranges_test.cpp
  hashtables_asan_test.cpp
  hashtables_exceptions_test.cpp
  hashtables_aliasing_test.cpp
  hashtables_allocators_test.cpp
)

# Differential test of the hash tables against models (hashtables_fuzz.cpp): pseudo-random sequences of operations,
# with injected exceptions. The CTest test runs a few hundred inputs, then fails each operation of shorter ones at each
# of its calls in turn (AMC_FUZZ_RUNS, AMC_FUZZ_SWEEPS and AMC_FUZZ_SEED change them), the libFuzzer executable searches
# for failing ones: hashtables_fuzz -max_total_time=600 <corpus directory>. Both with the look-ahead thresholds of the
# hash tables lowered (AMC_HASHTABLE_TEST_THRESHOLDS), which their tables of a few hundred elements then cross.
add_unit_test(
  hashtables_fuzz_test
  hashtables_fuzz.cpp
  NO_GTEST
)
target_compile_features(hashtables_fuzz_test PRIVATE cxx_std_17)
target_compile_definitions(hashtables_fuzz_test PRIVATE AMC_HASHTABLE_TEST_THRESHOLDS)

if (AMC_ENABLE_FUZZING)
  if (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR MSVC)
    message(FATAL_ERROR "AMC_ENABLE_FUZZING requires Clang (libFuzzer)")
  endif()
  add_executable(hashtables_fuzz hashtables_fuzz.cpp)
  target_compile_features(hashtables_fuzz PRIVATE cxx_std_17)
  target_include_directories(hashtables_fuzz PRIVATE ../include)
  target_link_libraries(hashtables_fuzz PRIVATE amc::amc)
  AmcSetProjectProperties(hashtables_fuzz)
  target_compile_definitions(hashtables_fuzz PRIVATE AMC_FUZZ_LIBFUZZER AMC_HASHTABLE_TEST_THRESHOLDS)
  # with the sanitizers, as a failure is often a memory error rather than a difference with the model, and -O1 with the
  # assertions of the headers whatever the build type (-O0 makes fuzzing much slower)
  set(AMC_FUZZ_SANITIZERS -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)
  target_compile_options(hashtables_fuzz PRIVATE -g -O1 -UNDEBUG ${AMC_FUZZ_SANITIZERS})
  target_link_options(hashtables_fuzz PRIVATE ${AMC_FUZZ_SANITIZERS})
endif()

if (AMC_ENABLE_MODULE)
  add_unit_test(
    module_test
    module_test.cpp
    module_test_headers.cpp
    MODULE
  )
endif()

# amc emulations of standard library features, only used before C++17 (C++14 is the oldest standard of MSVC).
# Compiled in C++11, or in C++14 if it is the standard of the build: GoogleTest imposes C++17 on the other tests.
set(AMC_CXX11_TEST_STANDARD 11)
if (CMAKE_CXX_STANDARD EQUAL 14)
  set(AMC_CXX11_TEST_STANDARD 14)
endif()
add_unit_test(
  cxx11_test
  cxx11_test.cpp
  NO_GTEST
  CXX_STANDARD ${AMC_CXX11_TEST_STANDARD}
)
if (NOT MSVC)
  # A missing return statement is undefined behavior, make it a compilation error (it is an error by default for MSVC).
  # Number of inline elements of SmallVector in the size of a pointer: GCC must not warn about the division of sizes.
  target_compile_options(cxx11_test PRIVATE -Werror=return-type -Werror=sizeof-pointer-div)
endif()

# The headers compiled after the macros of the Windows headers. Without GoogleTest, so that only amc sees them.
add_unit_test(
  windows_macros_test
  windows_macros_test.cpp
  NO_GTEST
)

# Hash tables made by a shared library, used and destroyed by the program: a DLL on Windows, a library with hidden
# symbols elsewhere, which has its own copies of the inline variables of the headers like a DLL. Both use the same C
# runtime (and heap) on Windows: GoogleTest is built with the shared one too (gtest_force_shared_crt).
add_library(hashtables_modules_lib SHARED hashtables_modules_lib.cpp)
set_target_properties(hashtables_modules_lib PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_compile_definitions(hashtables_modules_lib PRIVATE AMC_TEST_LIB_BUILD)
target_link_libraries(hashtables_modules_lib PRIVATE amc::amc)
target_compile_features(hashtables_modules_lib PRIVATE cxx_std_17)
AmcSetProjectProperties(hashtables_modules_lib)
add_unit_test(
  hashtables_modules_test
  hashtables_modules_test.cpp
  NO_GTEST
)
target_compile_features(hashtables_modules_test PRIVATE cxx_std_17)
target_link_libraries(hashtables_modules_test PRIVATE hashtables_modules_lib)

# The headers compiled with exceptions disabled (GoogleTest requires them). Not with MSVC, whose standard library needs
# _HAS_EXCEPTIONS=0 too. Not for code coverage: this test ends with an abort, which skips writing its profile, and
# llvm-cov would keep its records of the header functions (compiled without exceptions, they do not match the records
# of the other tests) instead of the ones of the other tests.
if (NOT MSVC AND NOT AMC_ENABLE_COVERAGE)
  add_unit_test(
    no_exceptions_test
    no_exceptions_test.cpp
    NO_GTEST
  )
  target_compile_options(no_exceptions_test PRIVATE -fno-exceptions)
endif()

# GDB pretty-printers test (tools/gdb/amc_printers.py): runs in Linux Debug builds when gdb and Python 3 are available.
# Clang needs -fstandalone-debug so libstdc++'s std::string is complete in DWARF without libstdc++ debuginfo packages.
if (NOT MSVC AND NOT APPLE AND CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT AMC_ENABLE_COVERAGE)
  find_program(AMC_GDB gdb)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if (AMC_GDB AND Python3_Interpreter_FOUND)
    add_executable(gdb_printers_test gdb_printers_test.cpp)
    target_compile_features(gdb_printers_test PRIVATE cxx_std_17)
    target_include_directories(gdb_printers_test PRIVATE ../include)
    target_link_libraries(gdb_printers_test PRIVATE amc::amc)
    AmcSetProjectProperties(gdb_printers_test)
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      target_compile_options(gdb_printers_test PRIVATE -fstandalone-debug)
    endif()
    add_test(NAME gdb_printers_test
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_gdb_printers.py
                     ${AMC_GDB} ${PROJECT_SOURCE_DIR}/tools/gdb/amc_printers.py $<TARGET_FILE:gdb_printers_test>)
    set_tests_properties(gdb_printers_test PROPERTIES TIMEOUT 600)
  endif()
endif()

# Test of the natvis visualizers (tools/natvis/amc.natvis) in the debugger of Visual Studio, on the same program as the
# GDB one. Opt-in, as it starts Visual Studio. Only in Debug, which has the debug information.
if (AMC_ENABLE_NATVIS_TEST)
  if (NOT MSVC)
    message(FATAL_ERROR "AMC_ENABLE_NATVIS_TEST requires MSVC or clang-cl")
  endif()
  # The instance of the Visual Studio generators, or the one of the developer command prompt
  find_program(AMC_DEVENV devenv.exe HINTS "${CMAKE_GENERATOR_INSTANCE}/Common7/IDE" "$ENV{VSINSTALLDIR}/Common7/IDE")
  if (NOT AMC_DEVENV)
    message(FATAL_ERROR "AMC_ENABLE_NATVIS_TEST requires Visual Studio, set AMC_DEVENV to the path of its devenv.exe if "
                        "it is not found automatically")
  endif()
  get_property(AMC_IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if (AMC_IS_MULTI_CONFIG OR CMAKE_BUILD_TYPE STREQUAL "Debug")
    # As a source for the Visual Studio generators, which silently lose the linker option, and with the linker option for
    # the other ones, which ignore the source
    set(AMC_NATVIS ${PROJECT_SOURCE_DIR}/tools/natvis/amc.natvis)
    add_executable(natvis_test gdb_printers_test.cpp ${AMC_NATVIS})
    if (NOT CMAKE_GENERATOR MATCHES "Visual Studio")
      file(TO_NATIVE_PATH ${AMC_NATVIS} AMC_NATIVE_NATVIS)
      target_link_options(natvis_test PRIVATE "/NATVIS:${AMC_NATIVE_NATVIS}")
      set_target_properties(natvis_test PROPERTIES LINK_DEPENDS ${AMC_NATVIS})
    endif()
    target_compile_features(natvis_test PRIVATE cxx_std_17)
    target_include_directories(natvis_test PRIVATE ../include)
    target_link_libraries(natvis_test PRIVATE amc::amc)
    AmcSetProjectProperties(natvis_test)
    # CONFIGURATIONS: not run by ctest -C Release
    set(AMC_NATVIS_TEST_CONFIGURATIONS)
    if (AMC_IS_MULTI_CONFIG)
      set(AMC_NATVIS_TEST_CONFIGURATIONS CONFIGURATIONS Debug)
    endif()
    # Windows PowerShell rather than PowerShell 7, for its access to COM
    add_test(NAME natvis_test
             COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/test_natvis.ps1
                     ${AMC_DEVENV} $<TARGET_FILE:natvis_test>
             ${AMC_NATVIS_TEST_CONFIGURATIONS})
    set_tests_properties(natvis_test PROPERTIES TIMEOUT 600)
  endif()
endif()

if (AMC_ENABLE_COVERAGE)
  # 'coverage' target: run all the tests from scratch, then report the coverage of the headers of include/ only.
  # Outputs in AMC_COVERAGE_DIR: html/index.html, amc.lcov (for Codecov) and report.txt (summary per file).
  # llvm-cov has no exclusion markers: lcov_exclude.py removes from amc.lcov the lines that no test can execute, marked
  # LCOV_EXCL_LINE or between LCOV_EXCL_START and LCOV_EXCL_STOP. The HTML report and report.txt still count them.
  # llvm-cov warns that "N functions have mismatched data": header functions that a test binary does not use get a
  # placeholder record, which conflicts with the real one of another binary. Harmless, the real record is kept.
  get_directory_property(amc_tests TESTS)
  set(amc_cov_args -instr-profile=${AMC_COVERAGE_DIR}/amc.profdata)
  foreach(test ${amc_tests})
    if (TARGET ${test})
      list(APPEND amc_cov_args -object $<TARGET_FILE:${test}>)
    endif()
  endforeach()
  list(APPEND amc_cov_args -sources ${PROJECT_SOURCE_DIR}/include)

  set(amc_cov_show_args -show-branches=count -show-line-counts)
  if (AMC_LLVM_CXXFILT)
    list(APPEND amc_cov_show_args -Xdemangler=${AMC_LLVM_CXXFILT})
  endif()

  add_custom_target(coverage
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${AMC_COVERAGE_DIR}
    COMMAND ${CMAKE_CTEST_COMMAND} -C $<CONFIG> --output-on-failure
    COMMAND ${AMC_LLVM_PROFDATA} merge -sparse ${AMC_COVERAGE_DIR}/profraw -o ${AMC_COVERAGE_DIR}/amc.profdata
    COMMAND ${AMC_LLVM_COV} export ${amc_cov_args} -format=lcov > ${AMC_COVERAGE_DIR}/amc.lcov
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/lcov_exclude.py ${AMC_COVERAGE_DIR}/amc.lcov
            ${AMC_COVERAGE_DIR}/amc.lcov
    COMMAND ${AMC_LLVM_COV} show ${amc_cov_args} ${amc_cov_show_args} -format=html -output-dir=${AMC_COVERAGE_DIR}/html
    COMMAND ${AMC_LLVM_COV} report ${amc_cov_args} > ${AMC_COVERAGE_DIR}/report.txt
    COMMAND ${AMC_LLVM_COV} report ${amc_cov_args}
    COMMAND ${CMAKE_COMMAND} -E echo "HTML report: ${AMC_COVERAGE_DIR}/html/index.html"
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    COMMENT "Running the unit tests for code coverage"
    USES_TERMINAL
    VERBATIM)
  add_dependencies(coverage ${amc_tests})
endif()
