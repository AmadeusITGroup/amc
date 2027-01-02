#include <amc/fixedcapacityvector.hpp>
#include <amc/flatset.hpp>
#include <amc/hashmap.hpp>
#include <amc/hashset.hpp>
#include <amc/smallset.hpp>
#include <amc/smallvector.hpp>
#include <amc/vector.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#define AMC_GDB_TEST_NOINLINE __attribute__((noinline))
#else
#define AMC_GDB_TEST_NOINLINE
#endif

extern "C" AMC_GDB_TEST_NOINLINE void amc_gdb_test_breakpoint() {
  volatile int sink = 0;
  sink = sink + 1;
}

// Not standard layout (members in a base class and in the derived one), but trivially copyable: the slots of a map of
// it have no 'val' member (std::pair<Key, T> is not layout compatible with std::pair<const Key, T>), only 'mut'.
struct NonStandardLayoutBase {
  int a = 1;
};

struct NonStandardLayout : NonStandardLayoutBase {
  int b = 2;
};

int main() {
  // Empty containers (all 6 aliases).
  amc::HashMap<int, int> emptyMap;
  amc::HashSet<int> emptySet;
  amc::FlatHashMap<int, int> emptyFlatMap;
  amc::FlatHashSet<int> emptyFlatSet;
  amc::SmallHashMap<int, int, 4> emptySmallMap;
  amc::SmallHashSet<int, 4> emptySmallSet;

  // Single-element map ("1 element").
  amc::HashMap<int, int> singleMap;
  singleMap.emplace(7, 70);

  // Cleared tables (allocated storage, size 0).
  amc::HashMap<int, int> clearedMap;
  clearedMap.emplace(1, 10);
  clearedMap.emplace(2, 20);
  clearedMap.clear();

  amc::FlatHashMap<int, int> clearedFlatMap;
  clearedFlatMap.emplace(1, 10);
  clearedFlatMap.emplace(2, 20);
  clearedFlatMap.clear();

  // Dense HashMap with holes, including erasing the first element so heap().first > 0.
  amc::HashMap<int, int> denseMapWithHoles;
  denseMapWithHoles.emplace(1, 10);
  denseMapWithHoles.emplace(2, 20);
  denseMapWithHoles.emplace(3, 30);
  denseMapWithHoles.emplace(4, 40);
  denseMapWithHoles.erase(1);
  denseMapWithHoles.erase(3);

  // Dense HashMap with cached hashes (non-trivially copyable keys).
  amc::HashMap<std::string, int> stringMap;
  stringMap.emplace("alpha", 1);
  stringMap.emplace("beta", 2);
  stringMap.emplace("gamma", 3);
  stringMap.erase("beta");

  // Dense HashSet<uint8_t> with alignof(SlotT) == 1 and non-multiple-of-8 capacity (AliveOf 8-byte alignment).
  amc::HashSet<std::uint8_t> byteSetAlignedAlive;
  byteSetAlignedAlive.reserve(5);
  byteSetAlignedAlive.insert(10);
  byteSetAlignedAlive.insert(20);
  byteSetAlignedAlive.insert(30);
  byteSetAlignedAlive.insert(40);
  byteSetAlignedAlive.erase(10);
  byteSetAlignedAlive.erase(30);

  // Dense HashSet<uint8_t> with alignof(SlotT) == 2 (SizeType = uint16_t) and cap = 5 (10 bytes padded to 16).
  amc::HashSet<std::uint8_t, std::hash<std::uint8_t>, std::equal_to<std::uint8_t>, amc::allocator<std::uint8_t>,
               std::uint16_t>
      byteSetU16AlignedAlive;
  byteSetU16AlignedAlive.reserve(5);
  byteSetU16AlignedAlive.insert(5);
  byteSetU16AlignedAlive.insert(15);
  byteSetU16AlignedAlive.insert(25);
  byteSetU16AlignedAlive.erase(15);

  // Dense HashSet with custom SizeType (uint16_t) and a hole.
  amc::HashSet<int, std::hash<int>, std::equal_to<int>, amc::allocator<int>, std::uint16_t> smallSizeTypeSet;
  smallSizeTypeSet.insert(100);
  smallSizeTypeSet.insert(200);
  smallSizeTypeSet.insert(300);
  smallSizeTypeSet.erase(200);

  // FlatHashMap and FlatHashSet with erasures.
  amc::FlatHashMap<int, int> flatMap;
  flatMap.emplace(10, 100);
  flatMap.emplace(20, 200);
  flatMap.emplace(30, 300);
  flatMap.emplace(40, 400);
  flatMap.erase(20);

  amc::FlatHashSet<int> flatSet;
  flatSet.insert(5);
  flatSet.insert(15);
  flatSet.insert(25);
  flatSet.insert(35);
  flatSet.erase(15);

  // SmallHashMap in inline state (with a hole, and full N/N), heap state (with a hole), and returned to inline.
  amc::SmallHashMap<int, int, 4> smallMapInline;
  smallMapInline.emplace(1, 11);
  smallMapInline.emplace(2, 22);
  smallMapInline.emplace(3, 33);
  smallMapInline.erase(2);

  amc::SmallHashMap<int, int, 4> smallMapInlineFull;
  smallMapInlineFull.emplace(1, 10);
  smallMapInlineFull.emplace(2, 20);
  smallMapInlineFull.emplace(3, 30);
  smallMapInlineFull.emplace(4, 40);

  amc::SmallHashMap<int, int, 4> smallMapHeap;
  for (int i = 1; i <= 6; ++i) {
    smallMapHeap.emplace(i, i * 10);
  }
  smallMapHeap.erase(1);
  smallMapHeap.erase(4);

  amc::SmallHashMap<int, int, 4> smallMapBackInline;
  for (int i = 1; i <= 6; ++i) {
    smallMapBackInline.emplace(i, i * 100);
  }
  smallMapBackInline.erase(2);
  smallMapBackInline.erase(3);
  smallMapBackInline.erase(4);
  smallMapBackInline.erase(5);
  smallMapBackInline.rehash(0);

  // SmallHashMap with cached-hash Slot inside InlineStorage.
  amc::SmallHashMap<std::string, int, 4> smallStringMapInline;
  smallStringMapInline.emplace("one", 1);
  smallStringMapInline.emplace("two", 2);
  smallStringMapInline.emplace("three", 3);
  smallStringMapInline.erase("two");

  // SmallHashSet in inline state (with a hole) and heap state.
  amc::SmallHashSet<int, 4> smallSetInline;
  smallSetInline.insert(7);
  smallSetInline.insert(8);
  smallSetInline.insert(9);
  smallSetInline.erase(8);

  amc::SmallHashSet<int, 4> smallSetHeap;
  for (int i = 1; i <= 6; ++i) {
    smallSetHeap.insert(i * 10);
  }
  smallSetHeap.erase(30);

  // Nested maps (the slots of nestedMap have no 'val' member, like the ones of flatNonStandardLayout).
  amc::HashMap<int, amc::SmallHashMap<int, int, 2>> nestedMap;
  nestedMap[1].emplace(10, 100);
  nestedMap[1].emplace(20, 200);
  nestedMap[2].emplace(30, 300);

  amc::FlatHashMap<int, NonStandardLayout> flatNonStandardLayout;
  flatNonStandardLayout.emplace(2, NonStandardLayout{});

  // Maps of std::unique_ptr, dense and inline, with a hole. Only checked by test_natvis.ps1: unlike Visual Studio, GDB
  // prints the addresses.
  amc::HashMap<int, std::unique_ptr<int>> uniquePtrMap;
  for (int i = 1; i <= 4; ++i) {
    uniquePtrMap.emplace(i, std::unique_ptr<int>(new int(i * 10)));
  }
  uniquePtrMap.erase(1);
  uniquePtrMap.erase(3);

  amc::SmallHashMap<int, std::unique_ptr<int>, 4> uniquePtrSmallMap;
  for (int i = 1; i <= 3; ++i) {
    uniquePtrSmallMap.emplace(i, std::unique_ptr<int>(new int(i * 10)));
  }
  uniquePtrSmallMap.erase(2);

  // Multi-chunk tables (> 256 flat groups, > 4096 dense alive bytes).
  amc::FlatHashMap<int, int> flatMapMultiChunk;
  flatMapMultiChunk.reserve(3500);
  for (int i = 0; i < 3500; ++i) {
    flatMapMultiChunk.emplace(i, i * 2);
  }

  amc::HashMap<int, int> denseMapMultiChunk;
  denseMapMultiChunk.reserve(4500);
  for (int i = 0; i < 4500; ++i) {
    denseMapMultiChunk.emplace(i, i + 1);
  }
  for (int i = 0; i < 4500; i += 2) {
    denseMapMultiChunk.erase(i);
  }

  // Const reference, iterators, and a nested type (must not match HashTablePrinter).
  const amc::HashMap<int, int>& constRefMap = denseMapWithHoles;
  auto itDenseMap = denseMapWithHoles.find(2);
  auto itDenseMapEnd = denseMapWithHoles.end();
  auto itDenseSet = smallSizeTypeSet.find(300);
  auto itFlatMap = flatMap.find(30);
  auto itFlatMapEnd = flatMap.end();
  auto itFlatSet = flatSet.find(25);
  auto itFlatSetEnd = flatSet.end();
  auto itSmallInline = smallMapInline.find(3);
  auto itUniquePtrMap = uniquePtrMap.find(4);
  amc::HashMap<int, int>::insert_return_type nestedInsertReturn{itDenseMap, true, {}};

  // Iterators of the flat storage incremented up to end(): their slot is null too, set by the increment which reaches
  // the sentinel group, in an index of 1 group (flatMap, flatSet) and of 512 groups (flatMapMultiChunk).
  auto itFlatMapIncEnd = flatMap.begin();
  while (itFlatMapIncEnd != flatMap.end()) {
    ++itFlatMapIncEnd;
  }
  auto itFlatSetIncEnd = flatSet.begin();
  while (itFlatSetIncEnd != flatSet.end()) {
    ++itFlatSetIncEnd;
  }
  auto itFlatMultiIncEnd = flatMapMultiChunk.begin();
  while (itFlatMultiIncEnd != flatMapMultiChunk.end()) {
    ++itFlatMultiIncEnd;
  }

  // Same for the dense storage, at its end byte (only checked by test_natvis.ps1).
  auto itDenseMapIncEnd = denseMapWithHoles.begin();
  while (itDenseMapIncEnd != denseMapWithHoles.end()) {
    ++itDenseMapIncEnd;
  }

  // A const_iterator, and iterators of maps whose slots have no 'val' member (dense and flat storage).
  auto itConstDenseMap = constRefMap.find(4);
  auto itNestedMap = nestedMap.find(1);
  auto itFlatNonStandardLayout = flatNonStandardLayout.find(2);

  // Vectors: amc::vector, SmallVector (inline, grown to a dynamic storage, back inline), FixedCapacityVector and
  // inplace_vector (64-bit capacities: SmallVector<int, 4> stores 4 elements inline, SmallVector<char, 8> 8).
  amc::vector<int> emptyVector;
  amc::vector<int> intVector{1, 2, 3};
  intVector.reserve(8);
  amc::vector<std::string> stringVector{"alpha", "beta"};
  amc::SmallVector<int, 4> emptySmallVector;
  amc::SmallVector<int, 4> smallVectorInline{1, 2, 3};
  amc::SmallVector<int, 4> smallVectorHeap{1, 2, 3, 4};
  smallVectorHeap.push_back(5);  // the capacity doubles
  smallVectorHeap.push_back(6);
  amc::SmallVector<int, 4> smallVectorBackInline{1, 2, 3, 4, 5};
  smallVectorBackInline.resize(2);
  smallVectorBackInline.shrink_to_fit();
  amc::SmallVector<char, 8> charVector;
  charVector.push_back('a');
  charVector.push_back('b');
  charVector.push_back('c');
  amc::FixedCapacityVector<int, 5> fixedVector{4, 5};
  amc::FixedCapacityVector<int, 3> emptyFixedVector;
  amc::inplace_vector<int, 4> inplaceVector{7};
  amc::vector<amc::SmallVector<int, 2>> nestedVector{{1, 2}, {3}};
  amc::vector<int> largeVector;
  for (int i = 0; i < 1000; ++i) {
    largeVector.push_back(i);
  }

  // FlatSet in amc vectors and in a std::vector.
  amc::FlatSet<int> emptySortedSet;
  amc::FlatSet<int> sortedSet{5, 1, 3};
  amc::FlatSet<std::string> sortedStringSet{"beta", "alpha"};
  amc::FlatSet<int, std::less<int>, amc::allocator<int>, amc::SmallVector<int, 4>> sortedSetInline{2, 1};
  amc::FlatSet<int, std::less<int>, std::allocator<int>, std::vector<int>> sortedSetStdVector{9, 8};

  // SmallSet inline (insertion order), in its std::set or FlatSet, and back inline once emptied.
  amc::SmallSet<int, 4> emptyInlineSet;
  amc::SmallSet<int, 4> inlineSet{3, 1, 2};
  amc::SmallSet<int, 2> largeSet{5, 4, 6};
  amc::SmallSet<int, 2, std::less<int>, amc::allocator<int>, amc::FlatSet<int>> largeFlatSet{5, 4, 6};
  amc::SmallSet<std::string, 2> inlineStringSet{"one"};
  amc::SmallSet<int, 2> backInlineSet{1, 2, 3};
  backInlineSet.erase(1);
  backInlineSet.erase(2);
  backInlineSet.erase(3);
  auto itInlineSet = inlineSet.find(1);
  auto itLargeSet = largeSet.find(5);

  // Node handles of the sets (shared with the hash sets) and of the hash maps.
  amc::FlatSet<int>::node_type emptyNode;
  amc::FlatSet<int> extractSet{10, 20};
  auto setNode = extractSet.extract(10);
  amc::SmallSet<std::string, 2> extractStringSet{"x"};
  auto stringNode = extractStringSet.extract("x");
  amc::HashSet<int> extractHashSet{4};
  auto hashSetNode = extractHashSet.extract(4);
  amc::HashMap<int, int> extractMap{{1, 100}};
  auto mapNode = extractMap.extract(1);
  amc::HashMap<int, int>::node_type emptyMapNode;

  amc_gdb_test_breakpoint();

  // Keep all variables live past the breakpoint.
  const std::size_t total =
      emptyMap.size() + emptySet.size() + emptyFlatMap.size() + emptyFlatSet.size() + emptySmallMap.size() +
      emptySmallSet.size() + singleMap.size() + clearedMap.size() + clearedFlatMap.size() + denseMapWithHoles.size() +
      stringMap.size() + byteSetAlignedAlive.size() + byteSetU16AlignedAlive.size() + smallSizeTypeSet.size() +
      flatMap.size() + flatSet.size() + smallMapInline.size() + smallMapInlineFull.size() + smallMapHeap.size() +
      smallMapBackInline.size() + smallStringMapInline.size() + smallSetInline.size() + smallSetHeap.size() +
      nestedMap.size() + flatMapMultiChunk.size() + denseMapMultiChunk.size() + constRefMap.size() +
      flatNonStandardLayout.size() + (itDenseMap != itDenseMapEnd ? 1U : 0U) +
      (itDenseSet != smallSizeTypeSet.end() ? 1U : 0U) + (itFlatMap != itFlatMapEnd ? 1U : 0U) +
      (itFlatSet != itFlatSetEnd ? 1U : 0U) + (itSmallInline != smallMapInline.end() ? 1U : 0U) +
      (nestedInsertReturn.inserted ? 1U : 0U) + (itFlatMapIncEnd == flatMap.end() ? 1U : 0U) +
      (itFlatSetIncEnd == flatSet.end() ? 1U : 0U) + (itFlatMultiIncEnd == flatMapMultiChunk.end() ? 1U : 0U) +
      (itConstDenseMap != constRefMap.end() ? 1U : 0U) + (itNestedMap != nestedMap.end() ? 1U : 0U) +
      (itFlatNonStandardLayout != flatNonStandardLayout.end() ? 1U : 0U) + emptyVector.size() + intVector.size() +
      stringVector.size() + emptySmallVector.size() + smallVectorInline.size() + smallVectorHeap.size() +
      smallVectorBackInline.size() + charVector.size() + fixedVector.size() + emptyFixedVector.size() +
      inplaceVector.size() + nestedVector.size() + largeVector.size() + emptySortedSet.size() + sortedSet.size() +
      sortedStringSet.size() + sortedSetInline.size() + sortedSetStdVector.size() + emptyInlineSet.size() +
      inlineSet.size() + largeSet.size() + largeFlatSet.size() + inlineStringSet.size() + backInlineSet.size() +
      (itInlineSet != inlineSet.end() ? 1U : 0U) + (itLargeSet != largeSet.end() ? 1U : 0U) +
      (emptyNode.empty() ? 1U : 0U) + (setNode.empty() ? 0U : 1U) + (stringNode.empty() ? 0U : 1U) +
      (hashSetNode.empty() ? 0U : 1U) + (mapNode.empty() ? 0U : 1U) + (emptyMapNode.empty() ? 1U : 0U) +
      uniquePtrMap.size() + uniquePtrSmallMap.size() + (itUniquePtrMap != uniquePtrMap.end() ? 1U : 0U) +
      (itDenseMapIncEnd == itDenseMapEnd ? 1U : 0U);
  return total > 0 ? 0 : 1;
}
