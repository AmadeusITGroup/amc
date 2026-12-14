#pragma once

// Hash tables made by a shared library: a Windows DLL, or a library built with hidden symbols elsewhere, which has its
// own copies of the inline variables of the amc headers (see hashtables_modules_test.cpp).

#include <amc/hashmap.hpp>
#include <string>

#if defined(_WIN32)
#ifdef AMC_TEST_LIB_BUILD
#define AMC_TEST_LIB_API __declspec(dllexport)
#else
#define AMC_TEST_LIB_API __declspec(dllimport)
#endif
#else
#define AMC_TEST_LIB_API __attribute__((visibility("default")))
#endif

namespace amc::modules_test {

using FlatMap = FlatHashMap<int, int>;
using DenseMap = HashMap<int, std::string>;
using SmallMap = SmallHashMap<int, int, 4>;

/// Empty tables, without index, made by the library.
AMC_TEST_LIB_API FlatMap* NewFlatMap();
AMC_TEST_LIB_API DenseMap* NewDenseMap();
AMC_TEST_LIB_API SmallMap* NewSmallMap();

/// Whether 'it' is the end() of 'm', as computed by the library.
AMC_TEST_LIB_API bool IsEndInLibrary(const FlatMap& m, FlatMap::const_iterator it);
AMC_TEST_LIB_API bool IsEndInLibrary(const DenseMap& m, DenseMap::const_iterator it);

}  // namespace amc::modules_test
