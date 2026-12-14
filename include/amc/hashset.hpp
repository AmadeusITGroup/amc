#pragma once

#include <cstdint>
#include <functional>

#include "allocator.hpp"
#include "hashtable.hpp"

namespace amc {

inline namespace AMC_HASHTABLE_ABI_NAMESPACE {

/// Open addressing hash set with the interface of std::unordered_set (dense storage; see hashmap.hpp).
template <class Key, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>,
          class Alloc = amc::allocator<Key>, class SizeType = std::uint32_t>
using HashSet = HashTable<Key, void, Hash, KeyEqual, Alloc, SizeType, 0>;

/// HashSet storing trivially relocatable keys directly in the index slots (flat storage; see FlatHashMap).
template <class Key, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>,
          class Alloc = amc::allocator<Key>, class SizeType = std::uint32_t>
using FlatHashSet = HashTable<Key, void, Hash, KeyEqual, Alloc, SizeType, 0, true>;

/// HashSet storing up to N keys inline before spilling to a heap-indexed HashSet (see SmallHashMap).
template <class Key, std::uintmax_t N, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>,
          class Alloc = amc::allocator<Key>, class SizeType = std::uint32_t>
using SmallHashSet = HashTable<Key, void, Hash, KeyEqual, Alloc, SizeType, N>;

}  // namespace AMC_HASHTABLE_ABI_NAMESPACE

}  // namespace amc
