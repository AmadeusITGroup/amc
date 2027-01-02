# Containers guide

- [Choosing a container](#choosing-a-container)
- [Trivially relocatable types](#trivially-relocatable-types)
- [amc::vector](#amcvector)
- [SmallVector](#smallvector)
- [FixedCapacityVector and inplace_vector](#fixedcapacityvector-and-inplace_vector)
- [Size type of the vectors](#size-type-of-the-vectors)
- [FlatSet](#flatset)
- [SmallSet](#smallset)
- [HashMap and HashSet](#hashmap-and-hashset) (and `FlatHashMap`, `FlatHashSet`)
- [SmallHashMap and SmallHashSet](#smallhashmap-and-smallhashset)
- [Node handles](#node-handles)
- [AddressSanitizer annotations](#addresssanitizer-annotations)
- [Debugger visualizers](#debugger-visualizers)
- [Non-standard extensions](#non-standard-extensions)

Each container has its own header in `include/amc/`, and from C++20 the module `amc` provides all of them (`import amc;`, see the [README](../README.md#c20-module)). All the vectors share a single implementation, most of which does not depend on `N`, which limits the code generated for each inline capacity. The containers are not designed to be base classes: deriving from them is undefined behavior. They also compile with exceptions disabled (`-fno-exceptions`): the errors which would throw then abort the program, like with libstdc++ and libc++. See [compatibility.md](compatibility.md) for their differences with the standard containers, and [benchmarks.md](benchmarks.md) for their performance.

## Choosing a container

| Need                                                                                   | Container                                                                                       |
| -------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| A `std::vector`, faster for trivially relocatable elements                             | `amc::vector<T>`                                                                                |
| Many vectors, most of them with at most `N` elements                                   | `amc::SmallVector<T, N>`, with `N` covering most of them (90 % for instance)                    |
| A bound known at compile time, never any allocation                                    | `amc::FixedCapacityVector<T, N>`, or `amc::inplace_vector<T, N>` for the C++26 interface        |
| A set mostly read (lookups, iteration), of elements cheap to move                      | `amc::FlatSet<T>`                                                                               |
| Many sets, nearly all of them with at most `N` elements cheap to compare               | `amc::SmallSet<T, N>`, with an `amc::FlatSet<T>` as set type for trivially relocatable elements |
| A `std::unordered_map` or `std::unordered_set`, without reference stability            | `amc::HashMap<K, T>`, `amc::HashSet<K>`                                                         |
| Large hash maps or sets of small elements, mostly looked up (integers, pointers)       | `amc::FlatHashMap<K, T>`, `amc::FlatHashSet<K>`                                                 |
| Many hash maps or sets, most of them with at most `N` elements                         | `amc::SmallHashMap<K, T, N>`, `amc::SmallHashSet<K, N>`                                         |
| Large sets of strings, many insertions and erasures of non trivially relocatable types | `std::set`, or `amc::HashSet` if the order does not matter                                      |
| References or iterators which stay valid when elements are inserted                    | `std::unordered_map`, `std::map`                                                                |

## Trivially relocatable types

A type is trivially relocatable if moving an object to another address and destroying the source is equivalent to copying its bytes with `memcpy` (and forgetting the source). The amc containers then move their elements in bulk, with `memcpy`, `memmove` or `realloc`, instead of calling a move constructor and a destructor per element: when they grow, insert, erase, swap or merge. The trait is not (yet) in the standard (see [P1144](https://quuxplusone.github.io/blog/2018/07/18/announcing-trivially-relocatable/)), but no special compiler is needed.

Most types are trivially relocatable, including types owning memory through a pointer, such as `std::unique_ptr` or `std::vector` in the major implementations, although amc only knows it for the trivially copyable ones and a few standard types (see below). Types holding pointers to parts of themselves are not, as moving them must update these pointers: `std::list`, `std::set` and `std::map` in some implementations, `std::string` in libstdc++ (which points to its inline buffer). More information [here](https://quuxplusone.github.io/blog/2019/02/20/p1144-what-types-are-relocatable/), whose MSVC STL column, written before that library was open sourced, is partly wrong: `std::deque` is not trivially relocatable there (see below).

`amc::is_trivially_relocatable<T>` (`<amc/type_traits.hpp>`) conservatively defaults to `std::is_trivially_copyable<T>`: trivially copyable types need nothing. Other types opt in, either by declaring a public member type:

```cpp
#include <cstddef>
#include <memory>
#include <type_traits>

#include <amc/vector.hpp>

struct Message {
  std::unique_ptr<char[]> payload;  // not trivially copyable...
  std::size_t size = 0;

  using trivially_relocatable = std::true_type;  // ...but movable with memcpy
};

static_assert(amc::is_trivially_relocatable<Message>::value, "");
```

or, for a type which cannot be modified, by specializing the trait next to its definition:

```cpp
namespace amc {
template <>
struct is_trivially_relocatable<thirdparty::Buffer> : std::true_type {};
}  // namespace amc
```

Declaring a type trivially relocatable when it is not is undefined behavior.

The trait is also defined for the standard library types which hold no pointer to themselves in libstdc++, libc++ and the MSVC STL, although they are not trivially copyable:

| Type                                                                                      | Trivially relocatable if                                                                                                                                                                                                                           |
| ----------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `std::pair`, `std::tuple`, `std::array`, `std::optional`, `std::variant`, `std::expected` | their elements are                                                                                                                                                                                                                                 |
| `std::unique_ptr`                                                                         | its deleter is (`std::default_delete` is), and its pointer                                                                                                                                                                                         |
| `std::shared_ptr`, `std::weak_ptr`, `std::exception_ptr`, `std::allocator`                | always                                                                                                                                                                                                                                             |
| `std::vector`, `std::forward_list`                                                        | its allocator is and propagates on move assignment or is always equal (see below), whatever its elements, except in the debug modes checking iterators: libstdc++ with `_GLIBCXX_DEBUG`, MSVC STL in Debug builds (`_ITERATOR_DEBUG_LEVEL` 1 or 2) |
| `std::basic_string`                                                                       | only on request, see below                                                                                                                                                                                                                         |
| `std::deque`                                                                              | only on request, see below                                                                                                                                                                                                                         |

A vector of `std::unique_ptr` or of `std::vector` thus grows with `realloc`. A cv-qualified type is trivially relocatable if its unqualified type is, through a specialization too: the `std::pair<const K, V>` values of a map-like vector are if `K` and `V` are. The allocator of a standard container must also propagate on move assignment or be always equal (`std::allocator` and `amc::allocator` are): when inserting or erasing, the amc vectors relocate the elements that `std::vector` move assigns, and the move assignment of a container whose allocator does not propagate and may differ keeps its allocator. `std::pmr::vector` (`std::pmr::polymorphic_allocator`) is thus not trivially relocatable: as in a `std::vector`, each element of an amc vector keeps its memory resource when the elements are shifted. The other standard containers are not trivially relocatable in some implementations (`std::list`, `std::map`, `std::set` and the unordered containers in libstdc++ and libc++), and neither are `std::function`, `std::any` and `std::packaged_task`, which may store an object inside them. `std::optional` is not declared with AddressSanitizer in the MSVC STL, which poisons its storage when it is empty.

`std::string` is not trivially relocatable in the default ABI of libstdc++, in which a short string points to its inline buffer. Defining `AMC_STD_STRING_TRIVIALLY_RELOCATABLE` (CMake option of the same name) declares `std::basic_string` trivially relocatable (if its allocator is, as for `std::vector`) with the implementations in which it is: libc++ (not in the debug mode of LLVM 16 and older), the MSVC STL without iterator debugging (Release builds), and the copy-on-write strings of the old ABI of libstdc++ (`_GLIBCXX_USE_CXX11_ABI=0`), but not with AddressSanitizer. It has no effect with the default ABI of libstdc++.

`std::deque` is trivially relocatable in libstdc++ and libc++, but not in the MSVC STL, which allocates in all modes a proxy pointing back to the deque, through which its iterators reach it. As `<deque>` makes every file including amc compile 2 to 5 % slower (front end time of a file including `<amc/vector.hpp>`, GCC 13 and Clang 23 with libstdc++ 13, C++17 to C++23), for vectors which rarely hold deques, it is only declared on request: defining `AMC_STD_DEQUE_TRIVIALLY_RELOCATABLE` (CMake option of the same name) declares `std::deque` trivially relocatable like `std::vector` (if its allocator is, not in the debug modes checking iterators) with libstdc++ and libc++. It has no effect with the MSVC STL.

The types of the thread support library (`std::thread`, `std::unique_lock`, `std::future`...) are trivially relocatable too, but not declared: their headers would make every file including amc compile 27 to 40 % slower (front end time of a file including `<amc/vector.hpp>`, GCC 13 and Clang 23 with libstdc++ 13), for vectors which rarely hold many of them. A program can declare the ones it needs with a specialization (see below).

Defining `AMC_NO_STD_TRIVIALLY_RELOCATABLE` (CMake option `AMC_STD_TRIVIALLY_RELOCATABLE=OFF`) removes the standard library types declared by default, except `std::pair` and `std::allocator`, for an implementation in which one of them would not be trivially relocatable. It also removes the headers they need (`<array>`, `<vector>`, `<optional>`...), which take 6 to 16 % of the front end time of a file including `<amc/vector.hpp>` (same measure). `std::basic_string` and `std::deque` only depend on their own macros. Like `AMC_NONSTD_FEATURES`, these macros must be defined in the whole program or nowhere: the CMake options define them for all the targets linking `amc::amc`. A program can also specialize `amc::is_trivially_relocatable` for one of these types, as amc does not specialize it for them: its specialization takes precedence (to opt out of a type, for instance).

The trait is defined for the amc containers too, so that containers of containers are relocated with `memcpy` too: `amc::vector` is trivially relocatable if its allocator is (`amc::allocator` and `std::allocator` are), `SmallVector` if `T` and its allocator are, `FixedCapacityVector` if `T` is, `FlatSet` if its comparator and vector are, `SmallSet` if its inline vector and set type are, the hash tables if their hash function, key equality predicate and allocator are, and their elements for `SmallHashMap` and `SmallHashSet` (a `HashMap` of any element type with the default allocator, hash function and predicate). A custom allocator which is not trivially copyable (with a user-provided copy constructor, for instance) has to be marked like any other type. `amc::BasicAllocatorWrapper` is trivially relocatable if its basic allocator is.

## amc::vector

`amc::vector<T, Alloc = amc::allocator<T>, SizeType = std::uint32_t>` (`<amc/vector.hpp>`) is a `std::vector` optimized for trivially relocatable types, and 16 bytes instead of 24 on 64-bit platforms (its size and capacity are of type `SizeType`, see [Size type of the vectors](#size-type-of-the-vectors)). For other types, it uses the same algorithms as `std::vector`.

Growth: the capacity doubles while the storage takes less than 4 KiB, then grows by a factor of 1.5. For trivially relocatable types, the storage grows with the `reallocate` method of the allocator if it has one, which `amc::allocator` implements with `realloc`: large blocks are often extended in place, without copying the elements. `reserve` allocates exactly the requested capacity.

Allocators:

- `amc::allocator<T>` is `amc::BasicAllocatorWrapper<T, amc::SimpleAllocator>`, which allocates with `malloc`, `realloc` and `free`. It supports over-aligned types (without `realloc`).
- `amc::BasicAllocatorWrapper<T, B>` turns a basic allocator `B`, providing `void* allocate(std::size_t)`, `void* reallocate(void* p, std::size_t oldSz, std::size_t newSz)` and `void deallocate(void* p, std::size_t)`, into a standard allocator. A basic allocator with a state must provide an `operator==` telling whether the memory allocated by one can be deallocated by the other.
- Any standard allocator can be used, `std::allocator<T>` included. To grow trivially relocatable vectors in place, an allocator provides `T* reallocate(T* p, size_type oldCapacity, size_type newCapacity, size_type nConstructedElems)`.

## SmallVector

`amc::SmallVector<T, N, Alloc = amc::allocator<T>, SizeType = std::uint32_t>` (`<amc/smallvector.hpp>`) stores at least `N` elements in the object itself, without allocating memory: its inline capacity `kInlineCapacity`, the capacity of an empty `SmallVector`. Beyond it, it moves them to the heap and behaves like an `amc::vector`. Once on the heap, it stays there with its capacity, even when its size goes back under the inline capacity, until `shrink_to_fit` is called.

Choose `N` so that most of the vectors (90 % of them, for instance) never exceed it. The pointer to the heap storage shares its bytes with the first inline elements: a `SmallVector<char, 8>` takes 16 bytes, like an `amc::vector`. The inline capacity is larger than `N` when the inline storage has room for more elements anyway, without making the vector larger: in the bytes of this pointer (`SmallVector<char, 3>` and `SmallVector<int, 1>` store 8 chars and 2 ints on a 64-bit platform), and in the padding after the last inline elements, up to the alignment of this pointer (`SmallVector<int, 3>` stores 4 ints on a 64-bit platform, 3 on a 32-bit one).

```cpp
#include <amc/smallvector.hpp>

using Path = amc::SmallVector<int, 8>;  // no allocation up to 8 elements
```

A `SmallVector` can be constructed from an rvalue `amc::vector` of the same allocator and size type: it takes its storage if its capacity is larger than the inline capacity, otherwise it moves its elements inline.

Unlike for `std::vector`, moving or swapping a `SmallVector` in its small state moves its elements, so iterators do not follow them (see [compatibility.md](compatibility.md#differences-with-stdvector)).

## FixedCapacityVector and inplace_vector

`amc::FixedCapacityVector<T, N, GrowingPolicy = amc::vec::ExceptionGrowingPolicy, SizeType>` (`<amc/fixedcapacityvector.hpp>`) stores its elements in the object itself and never allocates: its capacity is `N`. Use it when the application has a compile-time bound on the size.

```cpp
#include <amc/fixedcapacityvector.hpp>

using SoldUnitsPerDayInMonth = amc::FixedCapacityVector<int, 31>;
```

`GrowingPolicy` tells what happens when the vector would exceed `N` elements:

| Growing policy                     | Behavior                                                                    |
| ---------------------------------- | --------------------------------------------------------------------------- |
| `amc::vec::ExceptionGrowingPolicy` | throws `std::out_of_range` (default)                                        |
| `amc::vec::BadAllocGrowingPolicy`  | throws `std::bad_alloc`, like `std::inplace_vector`                         |
| `amc::vec::UncheckedGrowingPolicy` | `assert` only: aborts in debug builds, undefined behavior in release builds |

Compared to a `SmallVector` which would never grow, a `FixedCapacityVector` makes fewer checks and states the intent. Without reallocation, `begin()` is never invalidated, and neither are the iterators before an insertion or erasure. Its `size_type` is the smallest unsigned type holding `N` (`std::uint8_t` up to 255), which keeps it small, and it is trivially destructible if `T` is. With a larger `size_type`, it still stores its size and capacity in the smallest type holding `N`, but at least a `std::uint16_t`: a `std::uint8_t` is a character type, which may alias the elements, and the compiler would reload the size after each store to an element (GCC does not vectorize the loops over the elements any more). The counts are checked against `N` before.

`amc::inplace_vector<T, N>` is a `FixedCapacityVector<T, N, amc::vec::BadAllocGrowingPolicy, std::size_t>`, with the interface of C++26 `std::inplace_vector`, and as small as a `FixedCapacityVector<T, N>` if `N` exceeds 255 or `T` is aligned on 4 bytes or more (20 bytes for `inplace_vector<int, 4>`). Its `try_push_back`, `try_emplace_back` (which return `nullptr` when the vector is full), `unchecked_push_back`, `unchecked_emplace_back` and `try_append_range` (C++23) are available on any `FixedCapacityVector`.

## Size type of the vectors

The vectors take their `size_type` as a template parameter: `std::uint32_t` by default for `amc::vector` and `SmallVector`, and the smallest unsigned type able to hold `N` for `FixedCapacityVector`. A smaller `size_type` makes a smaller `amc::vector` or `SmallVector`, but bounds its `max_size()` (a `FixedCapacityVector` stores its size in the smallest type holding `N` anyway, at least a `std::uint16_t` if its `size_type` is larger).

Like with `std::vector`, the counts given to the member functions (constructors, `assign`, `insert`, `resize`, `reserve`...) are of type `size_type`: a larger count is converted by the call, before the vector can check it. For instance, `amc::SmallVector<int, 4, amc::allocator<int>, std::uint8_t>(300)` has 44 elements, and `amc::FixedCapacityVector<int, 10>::reserve(260)` reserves 4 elements without throwing. GCC and Clang warn about these conversions by default for constant counts, and with `-Wconversion` for the other ones. With a signed `size_type`, a negative count is checked like a count exceeding `max_size()`: the vector throws (according to its `GrowingPolicy` for `FixedCapacityVector`), like `std::vector` does with the huge `size_t` a negative count converts to. Use `std::size_t` as `size_type` to remove the limit of the size type: `max_size()` is then the one of the allocator (`SIZE_MAX / sizeof(T)` for `amc::allocator`, while `std::vector` also caps it at `PTRDIFF_MAX / sizeof(T)`).

## FlatSet

`amc::FlatSet<T, Compare = std::less<T>, Alloc = amc::allocator<T>, VecType = amc::vector<T, Alloc>>` (`<amc/flatset.hpp>`), also called a sorted vector, keeps its elements sorted in a vector. It is cache friendly and compact (4 bytes per `uint32_t` element, against 40 to 50 for `std::set`), with fast lookups and iteration. Insertions and erasures shift the next elements, which is cheap for trivially relocatable types (a single `memmove`), but linear in the size of the set. Use it for sets which are mostly read.

- Lookups (`find`, `lower_bound`, `insert`...) of scalar types (arithmetic, enumerations, pointers) ordered by `std::less` or `std::greater` use a branchless binary search, which prefetches its next steps in large sets.
- The construction from a range, the construction from and the assignment of a vector (see [Non-standard extensions](#non-standard-extensions)), and the insertion of a range only sort the new elements if they are not already sorted: the check is linear, and stops at the first pair out of order. Constructing a `FlatSet<uint32_t>` from 1 000 000 sorted values is about 10 times faster than sorting them. If the new elements (at least 32) start with a sorted prefix of at least two thirds of them, only the other ones are sorted, then merged with the prefix: from 1 000 to 1 000 000 `uint32_t` values whose first 90 % are sorted, the construction is 4 to 7 times faster.
- The insertion of a range merges the new elements only with the present elements which are not less than the smallest new one: inserting `k` elements greater than all the `n` present ones (like increasing keys) costs `O(log(n) + k log(k))`, and `O(log(n) + k)` if they are sorted, independently of the size of the set.
- `merge` of trivially relocatable types stored in amc vectors is linear: the elements are relocated from the ends of both sets to the storage of the destination set, instead of being inserted one by one.

The vector type can be any amc vector, or `std::vector`. `Alloc` must be its allocator type, which is an empty tag for a `FixedCapacityVector`:

```cpp
#include <functional>

#include <amc/fixedcapacityvector.hpp>
#include <amc/flatset.hpp>

using CapitalLetters = amc::FixedCapacityVector<char, 26>;
using CapitalLettersSet = amc::FlatSet<char, std::less<char>, CapitalLetters::allocator_type, CapitalLetters>;
```

Like with `std::set`, the comparator may be a function pointer or a `final` class. Empty comparators which are not `final` take no space.

## SmallSet

`amc::SmallSet<T, N, Compare = std::less<T>, Alloc = amc::allocator<T>, SetType = std::set<T, Compare, Alloc>>` (`<amc/smallset.hpp>`, C++17) has two states:

- **Small**: up to `N` elements (`N <= 64`), stored unsorted in an inline vector, without allocation. Lookups and insertions are linear searches, followed by a `push_back` for an insertion.
- **Large**: beyond `N` elements, they are moved to a `SetType`, until the set is emptied. `SetType` is `std::set` by default, and may be any set with the same value, comparator and allocator types, such as an `amc::FlatSet`. With a `FlatSet` over an amc vector, the iterators of the `SmallSet` are pointers.

```cpp
#include <cstdint>
#include <functional>
#include <string>

#include <amc/flatset.hpp>
#include <amc/smallset.hpp>

using VisitedCountries = amc::SmallSet<std::string, 8>;
using SeenIds = amc::SmallSet<std::uint32_t, 16, std::less<std::uint32_t>, amc::allocator<std::uint32_t>,
                              amc::FlatSet<std::uint32_t>>;
```

From C++20, when the comparator calls `operator<` or `operator>` (`std::less`, `std::greater`, transparent or not, or their `std::ranges` versions) and the looked up key is three-way comparable with the elements without declaring its own `operator<` or `operator>` (which `operator<=>` might not agree with), the linear search of the small state compares it once with each element, with `operator<=>`, instead of twice with the comparator: lookups among strings are about twice as fast.

A `SmallSet` with an `amc::FlatSet` is the fastest set for integers, enumerations, pointers or small trivially relocatable types when nearly all the sets (99 to 100 % in the benchmark) have at most `N` elements; with more large sets, `amc::SmallHashSet` is faster, for sets which need no ordered iteration. For strings, `amc::HashSet` is faster than `SmallSet` and `SmallHashSet` whatever the share of small sets, and the default `SmallSet` (with a `std::set`) pays off against `std::set` when most sets are small (see [benchmarks.md](benchmarks.md#smallset)).

The small state is not sorted: iteration follows the insertion order, `lower_bound`, `upper_bound` and `equal_range` are not provided, and iterators are invalidated like the ones of a vector (see [compatibility.md](compatibility.md#smallset-iterator-invalidation)).

## HashMap and HashSet

`amc::HashMap<Key, T, Hash = std::hash<Key>, KeyEqual = std::equal_to<Key>, Alloc = amc::allocator<std::pair<const Key, T>>, SizeType = std::uint32_t>` (`<amc/hashmap.hpp>`) and `amc::HashSet<Key, Hash = std::hash<Key>, KeyEqual = std::equal_to<Key>, Alloc = amc::allocator<Key>, SizeType = std::uint32_t>` (`<amc/hashset.hpp>`) are open addressing hash tables with the interface of `std::unordered_map` and `std::unordered_set`, from C++17. `amc::FlatHashMap` and `amc::FlatHashSet`, with the same template parameters and in the same headers, store their elements in their index. The storage is chosen by the name of the type, never from the element type, so that changing the elements does not change the performance profile of a table. [hashtables.md](hashtables.md) describes their design, with the measurements behind it.

![A HashMap holds an index of 64-byte buckets, each a group header and the positions of its 12 elements, over an array of elements in allocation order. A FlatHashMap holds one allocation: its group headers, then rows of 12 element slots, lane i of header g being slot i of row g](hashmap_storages.svg)

- **Index**: groups of 12 slots, each holding one byte of the hash of its key, compared 16 bytes at once (SSE2, NEON, or 64 bits integers). Overflow counters, instead of tombstones, stop a lookup at the first group which no key of its class probed past: a miss usually reads only one group, and the erasures need no periodic rehash. The index doubles when 75 % full (`max_load_factor()`, from 1/16 to 7/8: higher loads take less memory and probe longer, see [Maximum load](hashtables.md#maximum-load)). See [Index](hashtables.md#index).
- **Dense storage** (`HashMap`, `HashSet`, and the `SmallHashMap` and `SmallHashSet` once indexed): the index points into an array of the elements in allocation order, iterated at the speed of an array, in a deterministic order (see below), and growing the index never moves them. The hashes of the keys which are not trivially copyable, or of more than 16 bytes, are stored next to them, never computed again. The mapped type of a `HashMap` may be incomplete where the map is declared (`struct Node { amc::HashMap<int, Node> children; };`).
- **Flat storage** (`FlatHashMap`, `FlatHashSet`), for trivially relocatable elements, aligned on at most 64 bytes and complete where the table is declared: the elements are in the slots of the index. In a large table, a hit waits for one memory access instead of two, but the iteration visits all the slots of the index, and the elements move when it grows.
- **Hash function**: its results are salted with a salt of the table and mixed, so that `std::hash` of integers (the identity in libstdc++ and libc++) works, and any hash function too, even a constant one, just more slowly. The dense storage uses as they are the results of a hash function declaring an `is_avalanching` member type. The salt only prevents accidental clustering across tables, not adversarial collisions (HashDoS): for untrusted keys, pass a keyed hash function (such as SipHash-1-3, or a keyed wyhash or rapidhash). See [Hash function and salt](hashtables.md#hash-function-and-salt).
- **Range insertions and `merge`** reserve room for the distinct keys of a range whose length is known in constant time, and for the elements of the source of a merge into an empty table (see [Range insertions](hashtables.md#range-insertions) and [Merge](hashtables.md#merge)).
- **Code generation**: in optimized builds without AddressSanitizer, the lookups, insertions and erasures of a single element are always inlined into their caller, up to the search of the home group (300 to 1 330 bytes per operation); defining `AMC_NO_FORCE_INLINE` leaves the decision to the compiler. This speed costs code: `HashMap` has more code than most of the maps compared, while `<amc/hashmap.hpp>` compiles faster than the headers of Boost and Abseil (see [Code size and compilation time](hashtables.md#code-size-and-compilation-time)).
- `sizeof(amc::HashMap<K, T>)` is 48 bytes on 64-bit platforms, 32 for a `FlatHashMap` (`std::unordered_map`: 56 with libstdc++). The tables are declared in an inline namespace, `amc::hv2`, which changes with any version of amc whose code could not use the tables of the previous one: parts of a program built with different versions then fail to link where a table crosses between them, instead of exchanging tables they do not read alike (see [Versioned namespace](hashtables.md#versioned-namespace)).

```cpp
#include <cstdint>
#include <string>

#include <amc/hashmap.hpp>
#include <amc/hashset.hpp>

amc::HashMap<std::string, std::uint32_t> wordCounts;      // dense storage
amc::HashSet<std::uint64_t> seenIds;                      // dense storage
amc::FlatHashMap<std::uint64_t, std::uint32_t> counters;  // flat storage
```

Both storages have the same guarantees, except for the iteration order (see below) and the invalidation by insertions:

- forward iterators, insertions which invalidate all the iterators and references unless the size stays within the room requested with `reserve(n)` (without AddressSanitizer, only when the table grows; see [invalidation checks](#invalidation-checks-of-the-hash-tables)), and erasures which never move the other elements (`erase(it)` returns the iterator to the next element);
- the strong exception guarantee for the single element insertions and the assignments, also when the table grows (the elements whose move may throw are copied, like by `std::vector`, or only their key when their mapped value moves without exception), except for an assignment whose assignment of the hash function or of the key equality predicate throws, and for the inline elements of a `SmallHashMap` or `SmallHashSet` whose move may throw, which an assignment copies twice (if the second copy throws, the destination is left empty, and so is the source of a move assignment).

Any insertion into a `FlatHashMap` or `FlatHashSet` also invalidates its iterators, which remember the occupied slots of their group (see [compatibility.md](compatibility.md#deviations-from-the-standard-requirements)), and an insertion which rebuilds the index at the same size, after saturated counters lost decrements (see [Index](hashtables.md#index)), moves its elements, even within the size given to `reserve`. There is no bucket interface: see [compatibility.md](compatibility.md#hash-maps-and-sets), and [benchmarks.md](benchmarks.md#hash-maps) for the performance.

Heterogeneous lookups, `erase` and `extract`, and the heterogeneous insertions of C++26 (`try_emplace`, `insert_or_assign`, `operator[]` and `at` of the maps, `insert` of the sets) are enabled when both the hash function and the key equality predicate declare an `is_transparent` member type, in all the standards from C++17. The insertions build the key only if it is absent: `m["literal"]` or `m[view]` builds no `std::string` when the key is present. The key they build must have the hash of their argument (undefined behavior otherwise): debug builds assert it when the hash function is `noexcept`.

```cpp
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

#include <amc/hashmap.hpp>

struct StringHash {
  using is_transparent = void;  // with std::equal_to<>: heterogeneous lookups and insertions
  std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>()(s); }
};

void CountWord(amc::HashMap<std::string, int, StringHash, std::equal_to<>>& counts, std::string_view word) {
  ++counts[word];  // builds a std::string only for a new word
}
```

`begin()` of a `HashMap` or `HashSet` is constant time, so a loop of `erase(begin())` (a work queue) is linear; the one of a `FlatHashMap` scans the empty slots before the first element, and such a loop is quadratic. `erase(it)` hashes the key again (unless the dense storage stores its hash), so prefer `erase(k)` over `erase(find(k))` when the iterator is not already at hand. `clear()` keeps the memory. A table which kept a few elements out of many still iterates over all the positions (or slots) it used: a copy of a `HashMap` or `HashSet` whose holes are more than half of its positions leaves them out, with the smallest index (`m = MapType(m)`, or `shrink_to_fit()`, an extension), while the copy of a `FlatHashMap` keeps its index (`rehash(0)` shrinks it). See [Erasures, clear and copies](hashtables.md#erasures-clear-and-copies).

The iteration order of the dense storage is the order of the positions of its elements. It is deterministic: it only depends on the sequence of the operations on the table (a copy, a move or a swap continuing the sequence of its source), never on the hash function, the platform or the standard library. Two rules are guaranteed: until an element is erased, it is the order of insertion since the table was last empty (of the first occurrence of each key, for a range; `merge` inserts in the order of its source), and no operation changes the order of the elements which stay in the table.

Where an insertion goes once elements were erased is not specified, and may change. Currently, erasing the last used position moves the end back, and any other erasure leaves a hole; the next insertions fill the holes, the last one left first, before going after the last position. The copies which leave out the holes, `shrink_to_fit()`, and `rehash(0)` of a small table whose elements go back inline leave out the holes, and a table which becomes empty forgets them. The order of the flat storage depends on the hashes, and changes when the table grows. [hashtables.md](hashtables.md#dense-storage) shows the holes in the index and in the array of the elements.

```cpp
#include <string>

#include <amc/hashmap.hpp>

void IterationOrder() {
  amc::HashMap<std::string, int> m;
  m["one"] = 1;
  m["two"] = 2;
  m["three"] = 3;  // iterated as one, two, three: the order of insertion
  m.erase("two");  // one, three: the order of the other elements is kept
  m["four"] = 4;   // one before three, and four at an unspecified place (currently the hole of "two")
  m.clear();
  m["five"] = 5;
  m["six"] = 6;  // five, six: the order of insertion since the table was empty
}
```

With AddressSanitizer, the slots which hold no element are poisoned: using an erased element through a pointer, a reference or an iterator kept, or an element after `clear()`, is then reported, as using a node freed by `std::unordered_map` is (see [AddressSanitizer annotations](#addresssanitizer-annotations)). The insertions also move the storage (with a probability, always for small tables) beyond the size given to `reserve`, so that the references, pointers and iterators kept across them are reported, even when the table does not grow (see [invalidation checks](#invalidation-checks-of-the-hash-tables)).

For `uint64_t` keys and values (GCC 13 and Clang 23, 1 000 to 10 million elements), a `FlatHashMap` finds the present keys 1.2 to 1.45 times faster than a `HashMap` in tables larger than the L3 cache. A `HashMap` iterates 3.9 to 6.3 times faster, builds tables of up to 100 000 elements 1.2 to 1.55 times faster, and finds the absent keys 1.1 to 1.25 times faster. Prefer `FlatHashMap` for large tables of small elements mostly looked up, `HashMap` otherwise. A `FlatHashSet<std::uint64_t>` takes 21 % less memory than a `HashSet` on average.

On Linux with glibc, `GLIBC_TUNABLES=glibc.malloc.hugetlb=1` (with transparent huge pages in `madvise` or `always` mode) backs large allocations with 2 MiB pages: for `uint64_t` pairs (GCC 13 `-O3`, glibc 2.39, medians of 9 runs), building a table of 1 or 10 million elements takes 12 to 14 % less time for a `HashMap` and 25 to 28 % for a `FlatHashMap` (fewer page faults), and at 10 million elements lookups and churn take 4 to 6 % less time (lookups are within the noise at 1 million).

## SmallHashMap and SmallHashSet

`amc::SmallHashMap<Key, T, N, Hash, KeyEqual, Alloc, SizeType>` (`<amc/hashmap.hpp>`) and `amc::SmallHashSet<Key, N, Hash, KeyEqual, Alloc, SizeType>` (`<amc/hashset.hpp>`) store up to `N` elements inline (`kInlineCapacity`), without index: their lookups are linear searches, without hashing the keys nor allocating. Beyond, the elements move to an array of `2 N` elements (at least 4) on the heap, indexed like the ones of a `HashMap`. Like a `SmallVector`, a map which grew stays on the heap until `rehash(0)` or `shrink_to_fit()` (extension), once its elements fit inline again. The inline elements take the place of the members of the heap storage: `sizeof(amc::SmallHashMap<std::uint32_t, std::uint32_t, 4>)` is 64 bytes on 64-bit platforms, 16 more than a `HashMap` for 32 bytes of elements. They are iterated like the elements of a `HashMap`, and moving to the heap and back keeps their order. With AddressSanitizer, the free inline slots are poisoned like the ones of the heap storage.

Choose `N` so that most of the maps never exceed it, and small enough for a linear search: a few dozens of elements at most, fewer for keys which are long to compare.

```cpp
#include <cstdint>

#include <amc/hashmap.hpp>

using Attributes = amc::SmallHashMap<std::uint32_t, double, 8>;  // no allocation up to 8 elements
```

## Node handles

Like the node handles of `std::set`, the `node_type` of `FlatSet` and `SmallSet` only depends on the value and allocator types: `extract` and `insert` move elements between sets of different comparators and underlying containers, from a `FlatSet` to a `SmallSet` and back. `HashSet` and `SmallHashSet` share this node type, so elements also move between the hash sets and the sorted ones. A node holds its element by value, and is not compatible with the nodes of the standard sets. Like a node of `std::set`, it holds an allocator only while it holds an element, and builds and destroys its element with it: the `std::pmr` allocators work, although they cannot be assigned. A `FlatSet` over a `FixedCapacityVector` has another allocator type (an empty tag), so its nodes are of another type.

The `node_type` of `HashMap` and `SmallHashMap` only depends on the key, mapped and allocator types: nodes move between hash maps of different hash functions, key equality predicates, size types and inline capacities. Like the node of a `std::unordered_map`, its key can be modified before it is inserted again.

## AddressSanitizer annotations

With AddressSanitizer, the containers poison the bytes of their storages which hold no element, so that the sanitizer reports their use (use-after-poison), like the use of a node freed by a standard node-based container (heap-use-after-free):

- the vectors: the slots from `size()` to `capacity()`, of the dynamic storage as well as of the inline one (`SmallVector`, `FixedCapacityVector`), and the bytes of the inline storage of a `SmallVector` grown into a dynamic storage, after the pointer to it. Using an element after `pop_back`, `erase` or `clear`, the capacity after the last element, or a reference to an inline element kept while a `SmallVector` grows, is reported. `FlatSet` and `SmallSet` keep their elements in such vectors;
- the hash tables: the holes and the capacity after the last element of the dense storage, the empty slots of the flat storage, and the free inline slots of `SmallHashMap` and `SmallHashSet`.

AddressSanitizer tracks the memory in granules of 8 bytes, which can only be poisoned from their end: the bytes of a free slot followed by accessible bytes in the same granule (an element, a member of the container) stay accessible, which only matters for elements whose size is not a multiple of 8. The first bytes of the inline storage of a large `SmallVector` hold the pointer to its dynamic storage: a reference kept to its first inline element is not reported.

The amc containers move their trivially relocatable elements with `memcpy` and `memmove`, which AddressSanitizer checks: they move the poisoned bytes of an element with it (those of the amc containers it holds, like the inline storage of the `SmallVector` of a `std::pair<const int, amc::SmallVector<int, 4>>`), and an amc container moved this way, as an element or in a `std::pair`, then poisons its free slots again from its state, as the granules at its new address may allow more of them. An amc container member of another type is not re-annotated: moved to another position in the granules (an element whose size is not a multiple of 8), it may lose a part of its poisoning, which only misses reports. A vector whose elements hold poisoned bytes grows by moving them to a new storage, rather than with the `reallocate` method of its allocator, which would lose them. A program copying the bytes of an amc container itself (`memcpy`, `memcmp`, its own relocation of the types declared trivially relocatable) has these copies reported.

The inline storages are poisoned from their construction and unpoisoned at their destruction, as their memory may then hold other objects: with the annotations, a `FixedCapacityVector` with inline elements, `amc::inplace_vector` included, is never trivially destructible. The memory of a container which is reused without its destructor being called (an arena released without destroying its objects) keeps its poisoned bytes.

Some uses of the inline storage of a container on the stack are not reported:

- with optimizations, Clang does not check the accesses that its stack safety analysis proves within the bounds of a local variable, whether their bytes are poisoned or not: once the code is inlined, reading a slot without element of a local `FixedCapacityVector` through a pointer to its storage is such an access;
- at each throw, AddressSanitizer unpoisons the whole stack of the thread, except the frames on its fake stack: the containers on the stack may then lose a part of the poisoning of their inline storage. The local variables of a function are on the fake stack with `ASAN_OPTIONS=detect_stack_use_after_return=1`, the default on Linux from the runtimes of LLVM 15 and GCC 13, except, with Clang, in a function holding inline assembly or a call to `setjmp`. With AddressSanitizer, the hash tables have no inline assembly: the functions into which their lookups are inlined keep the fake stack, and the detection of the uses of their local variables after their return (stack-use-after-return).

### Invalidation checks of the hash tables

An insertion into a `std::unordered_map` keeps the references to its elements, an insertion into an amc hash table only invalidates them when the table grows, which the tests of a program may never reach. With AddressSanitizer, the hash tables also move their storage when they insert an element without growing (the invalidation checks, like the rehashes for bug detection of Abseil), so that the references, pointers and iterators kept across an insertion are reported (heap-use-after-free):

- an insertion of an element, not of a key already present, moves the heap storage to a new allocation of the same size, with a probability of 16 divided by its number of slots: always for a table of at most 16 slots, about 16 elements relocated per insertion on average. The elements keep their places (the iteration order of the dense storage does not change), and the keys are not hashed again. The decision only depends on the hash of the key and on the size of the table: with a deterministic hash function, a program moves the same storages at each run;
- nothing moves while the size stays within the largest size given to `reserve(n)`. The reservation is kept by `clear()`, the moves, the swaps and the copies which keep the index, and reduced to what the table still holds without growing by `rehash`, `shrink_to_fit`, `max_load_factor` and a copy which leaves out the holes. The room that the tables reserve themselves (range insertions and constructors, the constructors with a bucket count, `rehash`) is not a reservation;
- the inline elements of a `SmallHashMap` or `SmallHashSet` never move;
- `merge` moves the storage at most once, before its first element moves, and not if an element of the table holds the source (`m.merge(m.at(k).children)`) or if its elements are copied when they move (an element may own the source through a pointer).

The contract is then stricter than the one of the tables without the checks: code relying on `bucket_count()`, `capacity()` or the reuse of the holes to keep references across insertions gets reports, and any insertion may throw `std::bad_alloc`, or the exception of the copy of an element whose move may throw, with the strong guarantee. The allocator must give the memory back to `malloc` for its use to be reported (a `std::pmr::monotonic_buffer_resource` keeps it, unpoisoned), and the quarantine of AddressSanitizer bounds how long a freed storage stays detectable. The checks add a member to the tables: 8 bytes on 64-bit platforms (`sizeof(amc::HashMap<int, int>)` is 56).

The annotations and the invalidation checks are enabled in the translation units compiled with AddressSanitizer, like the annotations of the libc++ containers, and the code compiled without it is unchanged (the same instructions, function by function, with GCC 13 and Clang 23, from C++11). As the checks change the size of the hash tables, a program mixing translation units compiled with and without AddressSanitizer must define `AMC_NO_ASAN_ANNOTATIONS` in the whole program, which turns off the annotations and the checks (it also keeps `FixedCapacityVector` trivially destructible): otherwise, its containers differ from one unit to another (undefined behavior). The hash tables with the checks are declared in another inline namespace (`amc::hv2_checked` instead of `amc::hv2`, see the [versioned namespace](#hashmap-and-hashset)): a function taking or returning a table, called from a unit of the other kind, fails to link instead, but not one taking a class which holds a table. `AMC_NO_HASHTABLE_INVALIDATION_CHECKS`, in the whole program too, turns off the checks only. At run time, `ASAN_OPTIONS=allow_user_poisoning=0` turns off the annotations, not the checks.

## Debugger visualizers

Visualizers for all the containers are provided in `tools/`: the vectors (`vector`, `SmallVector`, `FixedCapacityVector`, `inplace_vector`), the sets (`FlatSet`, `SmallSet`, the iterator of a `SmallSet` whose set iterator is not a pointer, and the node handles of the sets and hash tables), and the hash tables (`HashMap`, `HashSet`, `FlatHashMap`, `FlatHashSet`, `SmallHashMap`, `SmallHashSet`) and their iterators. The iterators of the vectors and of `FlatSet` are pointers, which the debuggers already show.

- **GDB**: [`tools/gdb/amc_printers.py`](../tools/gdb/amc_printers.py). GDB does not load it by itself: amc is header-only, so there is no amc library for GDB to load a script with automatically, as it does for the printers of libstdc++. Load it at any point of a session with `source /path/to/amc/tools/gdb/amc_printers.py`, from the command line with `gdb -x /path/to/amc/tools/gdb/amc_printers.py <program>`, or in all sessions from `~/.gdbinit`:

  ```gdb
  python
  import sys
  sys.path.insert(0, "/path/to/amc/tools/gdb")
  import amc_printers
  amc_printers.register_amc_printers(None)
  end
  ```

  With VS Code (the C/C++ extension, a `cppdbg` configuration with GDB), `~/.gdbinit` applies too, or load it from the `setupCommands` of the configuration in `launch.json`:

  ```json
  "setupCommands": [
    { "text": "-enable-pretty-printing", "ignoreFailures": true },
    { "text": "source /path/to/amc/tools/gdb/amc_printers.py" }
  ]
  ```

  `info pretty-printer` lists the loaded printers (`amc`, with `FlatSet`, `HashIterator`, `HashTable`, `MapNodeHandle`, `NodeHandle`, `SmallSet`, `SmallSetIterator` and `Vector`), and `print/r` prints a variable without them. The printers show the container alias, element count and elements: across the dense, flat and inline storages of the hash tables (with or without AddressSanitizer), with the capacity of the vectors, and whether a `SmallVector` or a `SmallSet` holds its elements inline (in insertion order for a `SmallSet`), for instance `amc::SmallVector with 3 elements, capacity 4, inline = {1, 2, 3}`. The `SmallSet` whose set is not an amc container (a `std::set`) and the `FlatSet` whose vector is not an amc vector nor a `std::vector` use the printers of these containers, like those of libstdc++, for their elements. Note that with Clang and libstdc++, printing `std::string` elements, keys or values in GDB may require `-fstandalone-debug` (or libstdc++ debug symbols). The unit test `gdb_printers_test` checks the printers in the Debug builds on Linux, when CMake finds GDB and Python 3.
- **Visual Studio**: [`tools/natvis/amc.natvis`](../tools/natvis/amc.natvis). Add it to a Visual Studio project, pass `/NATVIS:path\to\amc.natvis` to the linker, or copy it into `%USERPROFILE%\Documents\Visual Studio 18\Visualizers\` (Visual Studio 2026) or `%USERPROFILE%\Documents\Visual Studio 2022\Visualizers\`. With CMake, add it to the sources of the executable for the Visual Studio generators, which silently ignore `/NATVIS` in `target_link_options`, and use this option for Ninja, which ignores the source. The test `natvis_test` checks the visualizers in the debugger of Visual Studio, in the Debug builds with MSVC or clang-cl. It is only built with `-DAMC_ENABLE_NATVIS_TEST=ON`, as it starts Visual Studio (without showing its window).

## Non-standard extensions

These members are only declared if `AMC_NONSTD_FEATURES` is defined before including the amc headers. As it changes the definition of the classes, define it in all the translation units of a program, for instance with `target_compile_definitions(my_target PUBLIC AMC_NONSTD_FEATURES)`. The `AMC_PEDANTIC` CMake option only applies to the unit tests and benchmarks of amc: they are built with the extensions, unless it is `ON`. The C++20 module is built with the extensions if the CMake option `AMC_MODULE_NONSTD_FEATURES` is `ON`, which also defines `AMC_NONSTD_FEATURES` for the targets linking `amc::module`.

All vectors:

| Member                                                                   | Description                                                                                                           |
| ------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------------------------------- |
| `T pop_back_val()`                                                       | `pop_back`, returning the popped element                                                                              |
| `append(first, last)`, `append(count)`, `append(count, v)`, `append(il)` | same as `insert(end(), ...)`                                                                                          |
| `swap2(other)`                                                           | swaps with any amc vector of the same `T` (other flavor, `N`, allocator or size type). May throw, as it may grow them |

`FlatSet`:

| Member                                                                 | Description                                                                          |
| ---------------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| `vector_type`                                                          | `VecType`                                                                            |
| `explicit FlatSet(vector_type&& v, comp = Compare(), alloc = Alloc())` | takes the storage of `v`, sorts it (unless it already is) and removes the duplicates |
| `operator=(vector_type&& v)`                                           | same, for an assignment                                                              |
| `vector_type steal_vector()`                                           | moves the sorted vector out, leaving the set empty                                   |
| `data()`, `operator[](i)`, `at(i)`                                     | `const` access by position (`at` throws `std::out_of_range`)                         |
| `capacity()`, `reserve(n)`, `shrink_to_fit()`                          | the ones of the vector                                                               |

`HashMap`, `HashSet`, `FlatHashMap`, `FlatHashSet`, `SmallHashMap`, `SmallHashSet`:

| Member                                 | Description                                                                                                                                                                       |
| -------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `capacity()`                           | number of elements held without allocating, at least `size()` (growth threshold of the index, and capacity of the array of the elements for the dense storage)                   |
| `shrink_to_fit()`                      | shrinks the index to the smallest one holding the elements, and the array of the dense storage to them (filling its holes): the elements of a small map which fit go back inline. The dense storage hashes the keys (unless their hashes are stored) before moving any element: if the hash function throws, nothing changed |
| `try_emplace_hashed(hash, k, args...)` | maps: `try_emplace(k, args...)` with `hash`, the result of `hash_function()(k)` computed by the caller: the hash function is not called for `k`, but by an assertion (unless `NDEBUG` is defined). A wrong `hash` corrupts the map |
| `find_hashed(hash, k)`, `contains_hashed(hash, k)`, `erase_hashed(hash, k)` | `find(k)`, `contains(k)` and `erase(k)` with `hash`, the result of `hash_function()(k)` computed by the caller, like `try_emplace_hashed`. With a wrong `hash`, the lookups may miss `k`, and `erase_hashed` may corrupt the table |
| `prefetch(k)`, `prefetch_hashed(hash)` | asks for the memory which a lookup of `k` reads first: the bucket of its home group (`HashMap`, `HashSet`, an indexed `SmallHashMap`), or its group and the slots where its element preferably is (`FlatHashMap`, `FlatHashSet`). Nothing without index (`k` is then not hashed). For a loop of lookups whose keys are known in advance, in a table beyond the caches: with `m.prefetch(keys[i + 32])` before `m.find(keys[i])`, the hits of a `FlatHashMap<std::uint64_t, std::uint64_t>` take 56 to 69 % less time at 1 and 10 million elements (but 2 to 16 % more at 100 000), those of a `HashMap` 8 to 33 % less from 100 000 to 10 million (its element is still a second memory access), with GCC 13 and Clang 23. `prefetch(k)` hashes `k`, which the lookup hashes again: with `std::string` keys, `prefetch_hashed` and `find_hashed` with hashes computed beforehand take 53 % less time than `find` alone for a million strings, `prefetch` and `find` 11 to 16 % more |
| `prefetch_slot(k)`, `prefetch_slot_hashed(hash)` | second stage of a two-stage batched lookup on the dense storage: reads the home bucket of `k` (expected to be in cache after `prefetch`) and asks for the element slot of its first matching fingerprint, if any. Does nothing without index or on `FlatHashMap` and `FlatHashSet` (`k` is then not hashed). With `m.prefetch(keys[i + 32])` and `m.prefetch_slot(keys[i + 16])` before `m.find(keys[i])`, hits of a `HashMap<std::uint64_t, std::uint64_t>` take 56 to 62 % less time than `find` alone at 1 and 4 million elements (54 to 58 % less than `prefetch` alone, 10.7 to 14.2 ns instead of 26 to 36); with `prefetch_hashed`, `prefetch_slot_hashed` and `find_hashed` on a million `std::string` keys, 69 % less than `find` alone and 23 % less than `prefetch_hashed` alone (63 ns instead of 82 and 203, GCC 13 and Clang 23) |

Always available, as they do not conflict with the standard interface: the construction of a `SmallVector` from an `amc::vector` (see [SmallVector](#smallvector)), `front()` and `back()` of `FlatSet`, the `std::inplace_vector` members of `FixedCapacityVector`, the `kInlineCapacity` constant of the vectors and of the hash tables (see [SmallVector](#smallvector) and [SmallHashMap](#smallhashmap-and-smallhashset)), and the `trivially_relocatable` member type of all containers.
