#pragma once

#include <cstdint>
#include <functional>
#include <utility>

#include "allocator.hpp"
#include "hashtable.hpp"

namespace amc {

inline namespace AMC_HASHTABLE_ABI_NAMESPACE {

/**
 * Open addressing hash map with the interface of std::unordered_map (C++17, plus C++20/23 additions and C++26
 * heterogeneous insertions). Groups of 12 slots with 8-bit fingerprints and 4-bit overflow counters (no tombstones)
 * index elements stored in an array in allocation order (dense storage, deterministic iteration order; see
 * docs/containers.md).
 *
 * Unlike std::unordered_map, growing invalidates iterators and references, and there is no bucket interface beyond
 * bucket_count(). Erasures never move other elements. The mapped type may be incomplete at declaration.
 */
template <class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>,
          class Alloc = amc::allocator<std::pair<const Key, T>>, class SizeType = std::uint32_t>
using HashMap = HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, 0>;

/**
 * HashMap storing trivially relocatable elements directly in the index slots (flat storage). Faster lookups on large
 * tables, at the cost of slower iteration (scans all index slots in unspecified order), larger iterators invalidated by
 * any insertion, and moving elements on index rebuilds. Prefer it = erase(it), erase_if or clear() over erase(begin())
 * loops (begin() scans leading empty slots).
 */
template <class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>,
          class Alloc = amc::allocator<std::pair<const Key, T>>, class SizeType = std::uint32_t>
using FlatHashMap = HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, 0, true>;

/**
 * HashMap storing up to N elements inline (linear search, no hashing or allocation), spilling to a heap-indexed
 * HashMap beyond N (returning inline on shrink_to_fit or rehash(0) when size <= N).
 */
template <class Key, class T, std::uintmax_t N, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>,
          class Alloc = amc::allocator<std::pair<const Key, T>>, class SizeType = std::uint32_t>
using SmallHashMap = HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, N>;

}  // namespace AMC_HASHTABLE_ABI_NAMESPACE

}  // namespace amc
