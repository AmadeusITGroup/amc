// Tests of the AddressSanitizer annotations of the hash tables.

#include <new>
#if __has_include(<memory_resource>)
#include <memory_resource>
#endif

#include "hashtablestestcommon.hpp"

namespace amc {

/// With the AddressSanitizer annotations, after the insertion of 'nbElements' elements into a table of type C: the
/// accesses to an erased element, through a pointer or an iterator kept, and to an element after clear(), are
/// reported.
template <class C>
void CheckStaleAccessesReported(int nbElements) {
  using K = typename C::key_type;
  C t;
  for (int i = 0; i < nbElements; ++i) {
    if constexpr (IsHashMap<C>::value) {
      t.emplace(Make<K>(i), Make<typename C::mapped_type>(i));
    } else {
      t.emplace(Make<K>(i));
    }
  }
  const auto* erased = std::addressof(*t.find(Make<K>(1)));
  const auto kept = t.find(Make<K>(2));
  t.erase(Make<K>(1));
  t.erase(Make<K>(2));
  EXPECT_DEATH(ReadBytes(*erased), "use-after-poison");
  EXPECT_DEATH(ReadBytes(*kept), "use-after-poison");
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(t));

  const auto* last = std::addressof(*t.begin());
  t.clear();
  EXPECT_DEATH(ReadBytes(*last), "use-after-poison");
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(t));
}

TEST(HashTableTest, AsanAnnotations) {
  if (!hash_details::kAsanAnnotations) {
    GTEST_SKIP() << "without the AddressSanitizer annotations";
  }
  CheckStaleAccessesReported<HashMap<int, int>>(10);
  CheckStaleAccessesReported<FlatHashMap<int, int>>(10);
  CheckStaleAccessesReported<HashMap<std::string, std::string>>(10);  // the cached hashes before the elements
  CheckStaleAccessesReported<HashSet<std::uint64_t>>(10);  // AddressSanitizer poisons granules of 8 bytes (see below)
  CheckStaleAccessesReported<FlatHashSet<std::uint64_t>>(10);
  CheckStaleAccessesReported<SmallHashMap<int, int, 4>>(10);          // heap storage
  CheckStaleAccessesReported<SmallHashMap<std::string, int, 4>>(3);   // inline, not trivially relocatable
  CheckStaleAccessesReported<SmallHashMap<std::string, int, 4>>(10);  // heap storage

  // AddressSanitizer poisons granules of 8 bytes from their end: a hole of 4 bytes followed by an element in its
  // granule is not poisoned
  HashSet<std::uint32_t> narrow{0, 1, 2, 3};
  const std::uint32_t* const hole = std::addressof(*narrow.find(2));
  narrow.erase(2);
  EXPECT_EQ(hash_details::TestAccess::Poisoned(hole), reinterpret_cast<std::uintptr_t>(hole) % 8U != 0U);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(narrow));

  // the unused capacity of the dense storage, after its last element
  HashMap<int, int> reserved;
  reserved.reserve(16);
  reserved.emplace(1, 1);
  const std::pair<const int, int>* only = std::addressof(*reserved.begin());
  EXPECT_DEATH(ReadBytes(only[1]), "use-after-poison");

  // a SmallHashMap of trivially relocatable elements: the amc vectors relocate the tables with their poisoned bytes,
  // and then re-establish their annotations (see memory_details::AsanReannotate)
  amc::vector<SmallHashMap<int, int, 4>> smallMaps(1);
  smallMaps[0].emplace(1, 1);
  smallMaps[0].emplace(2, 2);
  const std::pair<const int, int>* erased = std::addressof(*smallMaps[0].find(1));
  smallMaps[0].erase(1);
  EXPECT_DEATH(ReadBytes(*erased), "use-after-poison");
  for (int i = 0; i < 100; ++i) {
    smallMaps.emplace_back().emplace(i, i);
  }
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(smallMaps[0]));
  // the hole left by the erasure, before the remaining element
  EXPECT_DEATH(ReadBytes(*(std::addressof(*smallMaps[0].begin()) - 1)), "use-after-poison");

  // annotated inline storage: the vector moves the tables one by one
  amc::vector<SmallHashMap<std::string, int, 4>> annotated(1);
  annotated[0].emplace("one", 1);
  annotated[0].emplace("two", 2);
  annotated[0].erase("one");
  for (int i = 0; i < 100; ++i) {
    annotated.emplace_back().emplace(Make<std::string>(i), i);
  }
  EXPECT_EQ(annotated[0].at("two"), 2);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(annotated[0]));
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(annotated[100]));

  // the destruction unpoisons the inline storage, as the memory of the table may then hold other objects
  using Annotated = SmallHashMap<std::string, int, 4>;
  alignas(Annotated) unsigned char buffer[sizeof(Annotated)];
  Annotated* const table = ::new (static_cast<void*>(buffer)) Annotated();
  table->emplace("one", 1);
  table->~Annotated();
  std::fill(std::begin(buffer), std::end(buffer), static_cast<unsigned char>(0));
}

/// Hash function which is not trivially relocatable (copy constructor provided): a SmallHashMap of trivially
/// relocatable elements with it is not trivially relocatable either, so its inline storage is annotated, and it moves
/// and swaps its inline elements with memcpy.
struct NotRelocatableHash {
  NotRelocatableHash() noexcept = default;
  NotRelocatableHash(const NotRelocatableHash&) noexcept {}
  NotRelocatableHash& operator=(const NotRelocatableHash&) noexcept = default;

  std::size_t operator()(int i) const noexcept { return std::hash<int>()(i); }
};

TEST(HashTableTest, AsanAnnotationsOfInlineRelocatableElements) {
  using MapType = SmallHashMap<int, int, 4, NotRelocatableHash>;
  static_assert(!is_trivially_relocatable<MapType>::value, "");
  if (!hash_details::kAsanAnnotations) {
    GTEST_SKIP() << "without the AddressSanitizer annotations";
  }
  MapType m{{1, 1}, {2, 2}, {3, 3}};
  const std::pair<const int, int>* erased = std::addressof(*m.find(2));
  m.erase(2);
  EXPECT_TRUE(hash_details::TestAccess::Poisoned(erased));
  // moves and swaps, inline and not, checked after each operation
  CheckDenseIterationOrder<MapType>(3);
}

/// Basic allocator (see amc::BasicAllocatorWrapper) whose 'reallocate' throws std::bad_alloc while 'Fails()'.
struct FailingReallocator : SimpleAllocator {
  static bool& Fails() noexcept {
    static bool fails = false;
    return fails;
  }

  void* reallocate(void* p, std::size_t oldSz, std::size_t newSz) {
    if (Fails()) {
      throw std::bad_alloc();
    }
    return SimpleAllocator::reallocate(p, oldSz, newSz);
  }
};

// The operations which fail after they unpoisoned the slots without element poison them again.
TEST(HashTableTest, AsanAnnotationsOfFailures) {
  if (!hash_details::kAsanAnnotations) {
    GTEST_SKIP() << "without the AddressSanitizer annotations";
  }
  // the reallocation of the dense storage of trivially relocatable elements (the allocator copies its whole block),
  // by reserve: an insertion only reallocates a full storage, without slot to poison
  HashMap<int, int, std::hash<int>, std::equal_to<int>,
          BasicAllocatorWrapper<std::pair<const int, int>, FailingReallocator>>
      reallocated;
  for (int i = 0; i < 4; ++i) {
    reallocated.emplace(i, i);
  }
  reallocated.erase(1);  // a hole
  FailingReallocator::Fails() = true;
  EXPECT_THROW(reallocated.reserve(100), std::bad_alloc);
  FailingReallocator::Fails() = false;
  EXPECT_EQ(reallocated.size(), 3U);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(reallocated));
  reallocated.reserve(100);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(reallocated));

  // a move assignment into an empty table whose copies of the inline elements throw: the table stays empty. The tables
  // are on the heap: at each throw, AddressSanitizer unpoisons the stack unless frames live on its fake stack
  // (detect_stack_use_after_return)
  using MapType = SmallHashMap<uint32_t, ThrowingMoveType, 4>;
  const std::unique_ptr<MapType> src = std::make_unique<MapType>();
  for (uint32_t i = 0; i < 3; ++i) {
    src->emplace(i, static_cast<int32_t>(i));
  }
  src->erase(1U);
  const std::unique_ptr<MapType> dst = std::make_unique<MapType>();
  ThrowingMoveType::NbCopiesBeforeThrow() = 1;
  EXPECT_THROW(*dst = std::move(*src), CopyException);
  ThrowingMoveType::NbCopiesBeforeThrow() = -1;
  EXPECT_TRUE(dst->empty());
  EXPECT_EQ(src->size(), 2U);
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*dst));
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*src));
}

#if defined(AMC_TEST_ASAN) && (defined(__GNUC__) || defined(__clang__))
/// Whether 'local', a local variable of the calling function, is on the fake stack of AddressSanitizer.
bool OnFakeStack(const void* local) {
  return __asan_addr_is_in_fake_stack(__asan_get_current_fake_stack(), const_cast<void*>(local), nullptr, nullptr) !=
         nullptr;
}

/// Whether the local table of a function into which its lookups are inlined is on the fake stack of AddressSanitizer.
__attribute__((noinline)) bool LookupFunctionOnFakeStack(int key) {
  HashMap<int, int> m;
  for (int i = 0; i < 10; ++i) {
    m.emplace(i, i);
  }
  return m.find(key) != m.end() && OnFakeStack(std::addressof(m));
}
#endif

// With AddressSanitizer, the lookups hold no inline assembly, which keeps the local variables of a function off the
// fake stack of the sanitizer (Clang, see FirstLane): in the functions into which lookups are inlined, the uses of the
// local variables after the return are reported, and the local tables keep their annotations across exceptions.
TEST(HashTableTest, AsanFakeStackOfLookups) {
#if defined(AMC_TEST_ASAN) && (defined(__GNUC__) || defined(__clang__))
  if (__asan_get_current_fake_stack() == nullptr) {
    GTEST_SKIP() << "without the fake stack of AddressSanitizer (detect_stack_use_after_return)";
  }
  EXPECT_TRUE(LookupFunctionOnFakeStack(5));
#else
  GTEST_SKIP() << "without AddressSanitizer";
#endif
}

#ifdef __cpp_lib_memory_resource
/// The storage of a table of type C is unpoisoned when it is deallocated: the memory of the next tables of the same
/// sizes, given back by the resource, is written without AddressSanitizer report.
template <class C>
void CheckDeallocatedStorageUnpoisoned() {
  annotations_test::RecyclingResource resource;
  for (int round = 0; round < 3; ++round) {
    const typename C::allocator_type alloc(&resource);
    C t(alloc);
    for (int i = 0; i < 20; ++i) {
      t.emplace(i, i);
    }
    t.erase(3);
    t.erase(10);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(t));
  }
  EXPECT_GE(resource.nbReused(), 2);
}

TEST(HashTableTest, AsanAnnotationsOfDeallocatedStorage) {
  using Alloc = std::pmr::polymorphic_allocator<std::pair<const int, int>>;
  CheckDeallocatedStorageUnpoisoned<HashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc>>();
  CheckDeallocatedStorageUnpoisoned<FlatHashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc>>();
  CheckDeallocatedStorageUnpoisoned<SmallHashMap<int, int, 4, std::hash<int>, std::equal_to<int>, Alloc>>();
}
#endif

/// Whether the table 't' of vectors holds the values of 'model', with the annotations of its state and of its elements.
template <class Table>
bool VectorElementsMatch(const Table& t, const std::map<int, std::vector<int>>& model) {
  if (!hash_details::TestAccess::AnnotationsMatch(t) || t.size() != model.size()) {
    return false;
  }
  for (const auto& [key, values] : model) {
    const auto it = t.find(key);
    const bool equal = it != t.end() && it->second.size() == values.size() &&
                       std::equal(values.begin(), values.end(), it->second.begin(),
                                  [](int x, const auto& elem) { return static_cast<long long>(elem) == x; });
    if (!equal || !annotations_test::VectorAnnotationsMatch(it->second)) {
      std::fprintf(stderr, "element of key %d differs\n", key);
      return false;
    }
  }
  return true;
}

/// Random operations on a table of vectors, of keys up to 'maxKey': its elements move with the poisoned bytes of their
/// inline storage, whose annotations are re-established (see memory_details::AsanReannotate), the annotations of the
/// table and of its elements are checked after each of them, and the values against a model.
template <class Table>
void CheckAnnotationsOfVectorElements(int maxKey) {
  using V = typename Table::mapped_type;
  const std::size_t maxValues = std::is_same<typename V::allocator_type, vec::EmptyAlloc>::value
                                    ? static_cast<std::size_t>(V().capacity())
                                    : std::size_t{6};
  std::mt19937 rng(5);
  const auto rnd = [&rng](int n) { return std::uniform_int_distribution<int>(0, n)(rng); };
  const auto fill = [&](Table& t, std::map<int, std::vector<int>>& model, int key) {
    if (model.count(key) != 0) {
      return;
    }
    auto& values = model[key];
    auto& vec = t.try_emplace(key).first->second;
    for (int i = rnd(static_cast<int>(maxValues)); i > 0; --i) {
      const int x = rnd(99);
      vec.emplace_back(x);
      values.push_back(x);
    }
  };

  Table t;
  std::map<int, std::vector<int>> model;
  for (int op = 0; op < 3000; ++op) {
    const int key = rnd(maxKey);
    switch (rnd(7)) {
      case 0:
      case 1:
        if (model.count(key) == 0) {
          fill(t, model, key);
        }
        break;
      case 2:
        t.erase(key);
        model.erase(key);
        break;
      case 3:
        if (const auto it = t.find(key); it != t.end()) {
          auto& values = model[key];
          if (values.size() < maxValues && rnd(1) == 0) {
            it->second.emplace_back(key);
            values.push_back(key);
          } else if (!values.empty()) {
            it->second.pop_back();
            values.pop_back();
          }
        }
        break;
      case 4: {
        Table copy(t);
        Table moved(std::move(copy));
        ASSERT_TRUE(VectorElementsMatch(moved, model));
        // with a table of another size: inline or not
        Table other;
        std::map<int, std::vector<int>> otherModel;
        for (int i = rnd(6); i > 0; --i) {
          fill(other, otherModel, rnd(maxKey));
        }
        t.swap(other);
        ASSERT_TRUE(VectorElementsMatch(t, otherModel));
        ASSERT_TRUE(VectorElementsMatch(other, model));
        t.swap(other);
        break;
      }
      case 5:
        t.rehash(static_cast<std::size_t>(rnd(3 * maxKey)));
        break;
      default:
        if (rnd(9) == 0) {
          t.clear();
          model.clear();
        }
        break;
    }
    ASSERT_TRUE(VectorElementsMatch(t, model)) << "after operation " << op;
  }
}

TEST(HashTableTest, AsanAnnotationsOfVectorElements) {
  CheckAnnotationsOfVectorElements<HashMap<int, SmallVector<int, 2>>>(60);
  CheckAnnotationsOfVectorElements<HashMap<int, FixedCapacityVector<int, 4>, std::hash<int>, std::equal_to<int>,
                                           std::allocator<std::pair<const int, FixedCapacityVector<int, 4>>>>>(60);
  CheckAnnotationsOfVectorElements<FlatHashMap<int, FixedCapacityVector<int, 3>>>(60);
  CheckAnnotationsOfVectorElements<FlatHashMap<int, SmallVector<int, 2>>>(60);
  CheckAnnotationsOfVectorElements<SmallHashMap<int, SmallVector<int, 2>, 4>>(6);
  CheckAnnotationsOfVectorElements<SmallHashMap<int, FixedCapacityVector<char, 5>, 8>>(12);
  // not trivially relocatable: moved one by one
  CheckAnnotationsOfVectorElements<SmallHashMap<int, FixedCapacityVector<ComplexNonTriviallyRelocatableType, 2>, 4>>(6);
}

TEST(HashTableTest, AsanAnnotationsOfVectorElementsReported) {
  if (!hash_details::kAsanAnnotations) {
    GTEST_SKIP() << "without the AddressSanitizer annotations";
  }
  // the slots without element of the inline storage of a vector, after the table moved it
  FlatHashMap<int, SmallVector<int, 4>> flat;
  flat[0].push_back(1);
  for (int i = 1; i < 100; ++i) {
    flat[i].push_back(i);
  }
  EXPECT_DEATH(ReadBytes(flat[0].data()[1]), "use-after-poison");
  SmallHashMap<int, FixedCapacityVector<int, 4>, 4> small;
  small[0].push_back(1);
  SmallHashMap<int, FixedCapacityVector<int, 4>, 4> other;
  other.swap(small);
  EXPECT_DEATH(ReadBytes(other[0].data()[2]), "use-after-poison");
}

struct alignas(8) FlatWrappedVector {
  using trivially_relocatable = std::true_type;
  FixedCapacityVector<std::uint64_t, 3> values;
  std::uint64_t tag = 0;
};

namespace annotations_test {
template <>
struct HoldsAnnotations<FlatWrappedVector> : std::true_type {};
}  // namespace annotations_test

// When Hash throws mid-way through a flat rehash, the old table keeps all its ASan annotations intact: elements already
// copied (including user-wrapped containers without an AsanReannotate overload), unaligned slots sharing 8-byte
// granules with adjacent free slots, and nested SmallHashMaps with poisoned hole links. Tables live on the heap so
// throwing does not unpoison stack frames when detect_stack_use_after_return=0.
TEST(HashTableTest, AsanAnnotationsOfFlatRehashFailure) {
  struct ResetThrowingKey {
    ResetThrowingKey() { ThrowingHash::ThrowingKey() = -1; }
    ~ResetThrowingKey() { ThrowingHash::ThrowingKey() = -1; }
  } reset;

  // 1. FlatHashMap of SmallVector: the rehash paths of the doubling (2x), the quadrupling (4x) and the others (8x).
  {
    using MapType = FlatHashMap<int, SmallVector<int, 4>, ThrowingHash>;
    const auto m = std::make_unique<MapType>();
    std::map<int, std::vector<int>> model;
    for (int i = 0; i < 20; ++i) {
      (*m)[i].push_back(i);
      model[i] = {i};
    }
    int firstKey = m->begin()->first;
    int lastKey = firstKey;
    for (const auto& [k, v] : *m) {
      lastKey = k;
    }
    const auto nbBuckets = m->bucket_count();
    for (const auto nbRehashBuckets : {nbBuckets + 1U, 4U * nbBuckets, 8U * nbBuckets}) {
      ThrowingHash::ThrowingKey() = lastKey;
      EXPECT_THROW(m->rehash(SizeOf<MapType>(nbRehashBuckets)), HashException);
      ThrowingHash::ThrowingKey() = -1;
      EXPECT_EQ(m->bucket_count(), nbBuckets);
      EXPECT_TRUE(VectorElementsMatch(*m, model));
    }
    if (hash_details::kAsanAnnotations) {
      EXPECT_DEATH(ReadBytes(m->at(firstKey).data()[1]), "use-after-poison");
    }
    m->rehash(SizeOf<MapType>(4U * nbBuckets));
    EXPECT_TRUE(VectorElementsMatch(*m, model));
  }

  // 2. User-defined wrapper holding a FixedCapacityVector (no AsanReannotate overload).
  {
    using MapType = FlatHashMap<int, FlatWrappedVector, ThrowingHash>;
    const auto wrapped = std::make_unique<MapType>();
    for (int i = 0; i < 20; ++i) {
      auto& entry = (*wrapped)[i];
      entry.values.push_back(static_cast<std::uint64_t>(i));
      entry.tag = static_cast<std::uint64_t>(i * 3);
    }
    const int firstKey = wrapped->begin()->first;
    int lastKey = firstKey;
    for (const auto& [k, v] : *wrapped) {
      lastKey = k;
    }
    const auto nbBuckets = wrapped->bucket_count();
    ThrowingHash::ThrowingKey() = lastKey;
    EXPECT_THROW(wrapped->rehash(SizeOf<MapType>(nbBuckets + 1U)), HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(wrapped->bucket_count(), nbBuckets);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*wrapped));
    for (const auto& [k, v] : *wrapped) {
      EXPECT_TRUE(annotations_test::VectorAnnotationsMatch(v.values)) << "key " << k;
    }
    if (hash_details::kAsanAnnotations) {
      EXPECT_DEATH(ReadBytes(wrapped->at(firstKey).values.data()[1]), "use-after-poison");
    }
  }

  // 3. Slot size not a multiple of 8 (20 bytes): occupied slots share 8-byte granules with adjacent free slots.
  {
    using MapType = FlatHashMap<int, FixedCapacityVector<char, 13>, ThrowingHash>;
    const auto unaligned = std::make_unique<MapType>();
    std::map<int, std::vector<int>> model;
    for (int i = 0; i < 10; ++i) {
      (*unaligned)[i].push_back(static_cast<char>(i + 1));
      model[i] = {i + 1};
    }
    int lastKey = unaligned->begin()->first;
    for (const auto& [k, v] : *unaligned) {
      lastKey = k;
    }
    const auto nbBuckets = unaligned->bucket_count();
    ThrowingHash::ThrowingKey() = lastKey;
    EXPECT_THROW(unaligned->rehash(SizeOf<MapType>(nbBuckets + 1U)), HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(unaligned->bucket_count(), nbBuckets);
    EXPECT_TRUE(VectorElementsMatch(*unaligned, model));
    unaligned->rehash(SizeOf<MapType>(4U * nbBuckets));
    EXPECT_TRUE(VectorElementsMatch(*unaligned, model));
  }

  // 4. Nested SmallHashMap with poisoned hole links: preserved on failure and faithfully copied on success.
  {
    using InnerMap = SmallHashMap<int, int, 4>;
    using MapType = FlatHashMap<int, InnerMap, ThrowingHash>;
    const auto nested = std::make_unique<MapType>();
    for (int i = 0; i < 20; ++i) {
      auto& inner = (*nested)[i];
      inner.emplace(0, i);
      inner.emplace(1, i + 1);
      inner.emplace(2, i + 2);
      inner.erase(1);  // leaves a poisoned hole whose nextFree link must survive rehash
    }
    const int firstKey = nested->begin()->first;
    int lastKey = firstKey;
    for (const auto& [k, v] : *nested) {
      lastKey = k;
    }
    const auto nbBuckets = nested->bucket_count();
    ThrowingHash::ThrowingKey() = lastKey;
    EXPECT_THROW(nested->rehash(SizeOf<MapType>(nbBuckets + 1U)), HashException);
    ThrowingHash::ThrowingKey() = -1;
    EXPECT_EQ(nested->bucket_count(), nbBuckets);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*nested));
    for (const auto& [k, inner] : *nested) {
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(inner)) << "key " << k;
    }
    nested->rehash(SizeOf<MapType>(4U * nbBuckets));
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*nested));
    for (const auto& [k, inner] : *nested) {
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(inner)) << "key " << k;
    }
    auto& firstInner = nested->at(firstKey);
    firstInner.emplace(3, 30);
    EXPECT_EQ(firstInner.size(), 3U);
    EXPECT_EQ(firstInner.at(0), firstKey);
    EXPECT_EQ(firstInner.at(2), firstKey + 2);
    EXPECT_EQ(firstInner.at(3), 30);
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(firstInner));
  }
}

// Tables with an inline storage of vectors, of 108 bytes aligned on 4 bytes on 32-bit targets (112 bytes aligned on 8
// on 64-bit ones): moved to an address of another position modulo 8, their inline slots and the vectors they hold
// change of position in the granules of AddressSanitizer, losing a part of their poisoning, which they re-establish
// (see memory_details::AsanReannotate).
using ShiftedTable = SmallHashMap<int, FixedCapacityVector<int, 3>, 4>;

/// Inserts into 't' and its model the element of key 'key', of 'key % 4' values, if absent.
inline void InsertShifted(ShiftedTable& t, std::map<int, std::vector<int>>& model, int key) {
  if (model.count(key) != 0) {
    return;
  }
  auto& values = model[key];
  auto& vec = t.try_emplace(key).first->second;
  for (int i = 0; i < key % 4; ++i) {
    vec.push_back(key + i);
    values.push_back(key + i);
  }
}

TEST(HashTableTest, AsanAnnotationsOfRelocatedTables) {
  // an amc::vector relocates its tables by bytes, by 108 bytes when it shifts them on 32-bit targets
  std::mt19937 rng(9);
  const auto rnd = [&rng](int n) { return std::uniform_int_distribution<int>(0, n)(rng); };
  vector<ShiftedTable> tables;
  std::vector<std::map<int, std::vector<int>>> models;
  for (int op = 0; op < 400; ++op) {
    const int size = static_cast<int>(tables.size());
    if (rnd(2) != 0) {
      if (size < 12) {
        const int pos = rnd(size);
        ShiftedTable t;
        std::map<int, std::vector<int>> model;
        for (int key = rnd(6); key > 0; --key) {  // inline up to 4 elements, then on the heap
          InsertShifted(t, model, rnd(20));
        }
        if (!model.empty() && rnd(1) == 0) {
          // a hole
          t.erase(model.begin()->first);
          model.erase(model.begin());
        }
        tables.insert(tables.begin() + pos, std::move(t));
        models.insert(models.begin() + pos, std::move(model));
      }
    } else if (size != 0) {
      const int pos = rnd(size - 1);
      tables.erase(tables.begin() + pos);
      models.erase(models.begin() + pos);
    }
    for (std::size_t i = 0; i < models.size(); ++i) {
      ASSERT_TRUE(VectorElementsMatch(tables[static_cast<vector<ShiftedTable>::size_type>(i)], models[i]))
          << "table " << i << " after operation " << op;
    }
  }
}

TEST(HashTableTest, AsanAnnotationsOfShiftedTable) {
  // a table at an address of 4 modulo 8 on 32-bit targets: its inline storage moves to another position in the
  // granules when it moves to another table or to the heap
  constexpr std::size_t kOffset = alignof(ShiftedTable) < 8U ? alignof(ShiftedTable) : 0U;
  alignas(8) unsigned char buffer[sizeof(ShiftedTable) + kOffset];
  ShiftedTable* const shifted = ::new (static_cast<void*>(buffer + kOffset)) ShiftedTable();
  std::map<int, std::vector<int>> model;
  for (int key = 0; key < 4; ++key) {
    InsertShifted(*shifted, model, key + 1);
  }
  shifted->erase(2);
  model.erase(2);
  EXPECT_TRUE(VectorElementsMatch(*shifted, model));
  ShiftedTable moved(std::move(*shifted));
  EXPECT_TRUE(VectorElementsMatch(moved, model));
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*shifted));  // NOLINT(bugprone-use-after-move)
  *shifted = std::move(moved);
  EXPECT_TRUE(VectorElementsMatch(*shifted, model));
  for (int key = 5; key < 12; ++key) {
    // from the inline storage to the heap
    InsertShifted(*shifted, model, key);
    EXPECT_TRUE(VectorElementsMatch(*shifted, model)) << "after the insertion of " << key;
  }
  shifted->~ShiftedTable();
}

}  // namespace amc
