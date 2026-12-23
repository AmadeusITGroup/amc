// Tests of the allocators of the hash tables, and of their invalidation checks.

#include <limits>
#include <new>
#include <stdexcept>
#if __has_include(<memory_resource>)
#include <memory_resource>
#endif

#include "hashtablestestcommon.hpp"

namespace amc {

TEST(HashTableTest, Allocators) {
  using Arena = ArenaAllocatorOf<std::pair<const int, int>>;
  using PropagatingArena = PropagatingArenaAllocator<std::pair<const int, int>>;
  const int64_t nbLive = ArenaAllocator::NbLiveAllocations();
  {
    HashMap<int, int, std::hash<int>, std::equal_to<int>, Arena> a(Arena(ArenaAllocator(1)));
    HashMap<int, int, std::hash<int>, std::equal_to<int>, Arena> b(Arena(ArenaAllocator(2)));
    for (int i = 0; i < 50; ++i) {
      a[i] = i;
      b[i + 100] = i;
    }
    auto c = a;  // select_on_container_copy_construction: same arena
    EXPECT_TRUE(c == a);
    b = a;  // not propagated: b keeps its arena
    EXPECT_TRUE(b == a);
    EXPECT_TRUE(b.get_allocator() == Arena(ArenaAllocator(2)));
    b = std::move(c);  // unequal allocators: moved one by one
    EXPECT_TRUE(b == a);
    EXPECT_TRUE(c.empty());  // NOLINT(bugprone-use-after-move)
    decltype(a) d(std::move(b), Arena(ArenaAllocator(3)));
    EXPECT_TRUE(d == a);
    EXPECT_TRUE(b.empty());  // NOLINT(bugprone-use-after-move)
    CheckLookups(d);

    // LWG 2713 constructors taking an allocator without a bucket count
    const std::vector<std::pair<const int, int>> range{{1, 10}, {2, 20}, {3, 30}};
    const Arena arena7(ArenaAllocator(7));
    const HashMap<int, int, std::hash<int>, std::equal_to<int>, Arena> fromRange(range.begin(), range.end(), arena7);
    EXPECT_EQ(fromRange.size(), 3U);
    EXPECT_EQ(fromRange.at(2), 20);
    EXPECT_TRUE(fromRange.get_allocator() == arena7);
    const FlatHashMap<int, int, std::hash<int>, std::equal_to<int>, Arena> fromList({{1, 10}, {2, 20}, {3, 30}},
                                                                                    arena7);
    EXPECT_EQ(fromList.size(), 3U);
    EXPECT_EQ(fromList.at(3), 30);
    EXPECT_TRUE(fromList.get_allocator() == arena7);
    const SmallHashSet<int, 4, std::hash<int>, std::equal_to<int>, ArenaAllocatorOf<int>> setFromList(
        {4, 5, 6}, ArenaAllocatorOf<int>(ArenaAllocator(8)));
    EXPECT_EQ(setFromList.size(), 3U);
    EXPECT_TRUE(setFromList.contains(5));
    EXPECT_TRUE(setFromList.get_allocator() == ArenaAllocatorOf<int>(ArenaAllocator(8)));

    HashMap<int, int, std::hash<int>, std::equal_to<int>, PropagatingArena> p1(PropagatingArena(ArenaAllocator(4)));
    HashMap<int, int, std::hash<int>, std::equal_to<int>, PropagatingArena> p2(PropagatingArena(ArenaAllocator(5)));
    for (int i = 0; i < 50; ++i) {
      p1[i] = i;
      p2[-i] = i;
    }
    p2 = p1;  // propagated
    EXPECT_TRUE(p2.get_allocator() == PropagatingArena(ArenaAllocator(4)));
    EXPECT_TRUE(p2 == p1);
    CheckLookups(p2);
    p2 = std::move(p1);
    EXPECT_EQ(p2.size(), 50U);
    p1.swap(p2);
    EXPECT_EQ(p1.size(), 50U);
    CheckLookups(p1);

    // the allocators of the nodes propagate on move assignment like the ones of their tables
    auto pn1 = p1.extract(1);
    auto pn2 = p1.extract(2);
    pn1 = std::move(pn2);
    EXPECT_EQ(pn1.key(), 2);
    EXPECT_TRUE(pn1.get_allocator() == p1.get_allocator());
    HashSet<int, std::hash<int>, std::equal_to<int>, PropagatingArenaAllocator<int>> ps(
        PropagatingArenaAllocator<int>(ArenaAllocator(6)));
    ps.insert({1, 2, 3});
    auto sn1 = ps.extract(1);
    auto sn2 = ps.extract(2);
    sn1 = std::move(sn2);
    EXPECT_EQ(sn1.value(), 2);
    EXPECT_TRUE(ps.insert(std::move(sn1)).inserted);

    // and they are swapped with their elements, as they propagate on swap too
    HashMap<int, int, std::hash<int>, std::equal_to<int>, PropagatingArena> p3(PropagatingArena(ArenaAllocator(9)));
    p3[100] = 100;
    ASSERT_FALSE(p3.get_allocator() == p1.get_allocator());
    auto pn3 = p1.extract(3);
    auto pn4 = p3.extract(100);
    swap(pn3, pn4);
    EXPECT_EQ(pn3.key(), 100);
    EXPECT_TRUE(pn3.get_allocator() == p3.get_allocator());
    EXPECT_EQ(pn4.key(), 3);
    EXPECT_TRUE(pn4.get_allocator() == p1.get_allocator());
    EXPECT_TRUE(p3.insert(std::move(pn3)).inserted);
    EXPECT_TRUE(p1.insert(std::move(pn4)).inserted);
    EXPECT_EQ(p1.at(3), 3);
    EXPECT_EQ(p3.at(100), 100);
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), 0);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLive);
}

#ifdef __cpp_lib_memory_resource
// The elements are built with the allocator of the table (uses-allocator construction of std::pmr), also when they
// move; the node handles keep the allocator, which is neither default constructed nor assigned.
TEST(HashTableTest, PolymorphicAllocator) {
  using Alloc = std::pmr::polymorphic_allocator<std::pair<const std::pmr::string, std::pmr::string>>;
  using MapType =
      HashMap<std::pmr::string, std::pmr::string, std::hash<std::pmr::string>, std::equal_to<std::pmr::string>, Alloc>;
  std::pmr::monotonic_buffer_resource resource;
  MapType m{Alloc(&resource)};
  for (int i = 0; i < 100; ++i) {
    m.try_emplace(std::pmr::string(Make<std::string>(i)), Make<std::string>(i));
  }
  for (const auto& kv : m) {
    ASSERT_EQ(kv.first.get_allocator().resource(), &resource);
    ASSERT_EQ(kv.second.get_allocator().resource(), &resource);
  }
  typename MapType::node_type node = m.extract(std::pmr::string(Make<std::string>(5)));
  ASSERT_FALSE(node.empty());
  EXPECT_EQ(node.get_allocator().resource(), &resource);
  EXPECT_EQ(node.key().get_allocator().resource(), &resource);
  typename MapType::node_type empty;
  empty = std::move(node);
  EXPECT_TRUE(node.empty());  // NOLINT(bugprone-use-after-move)
  node = m.extract(std::pmr::string(Make<std::string>(6)));
  empty = std::move(node);  // the allocator of a non empty node is kept (not propagated)
  EXPECT_EQ(empty.get_allocator().resource(), &resource);
  EXPECT_TRUE(m.insert(std::move(empty)).inserted);
  EXPECT_EQ(m.size(), 99U);

  MapType other{Alloc(&resource)};
  other.merge(m);
  EXPECT_EQ(other.size(), 99U);
  for (const auto& kv : other) {
    ASSERT_EQ(kv.first.get_allocator().resource(), &resource);
  }

  HashSet<std::pmr::string, std::hash<std::pmr::string>, std::equal_to<std::pmr::string>,
          std::pmr::polymorphic_allocator<std::pmr::string>>
      s{std::pmr::polymorphic_allocator<std::pmr::string>(&resource)};
  s.emplace(Make<std::string>(1));
  auto setNode = s.extract(s.begin());
  EXPECT_EQ(setNode.value().get_allocator().resource(), &resource);
  EXPECT_TRUE(s.insert(std::move(setNode)).inserted);
}

// With another allocator, moving a mapped value may throw: a failed merge loses no element.
TEST(HashTableTest, FailedMergeOfUnequalAllocators) {
  using Mapped = std::pmr::vector<int>;
  using Alloc = std::pmr::polymorphic_allocator<std::pair<const int, Mapped>>;
  using MapType = HashMap<int, Mapped, std::hash<int>, std::equal_to<int>, Alloc>;
  MapType src;
  for (int i = 0; i < 8; ++i) {
    src.try_emplace(i, 100U, i);
  }
  std::byte buffer[3000];
  std::pmr::monotonic_buffer_resource resource(buffer, sizeof(buffer), std::pmr::null_memory_resource());
  MapType dst{Alloc(&resource)};
  EXPECT_THROW(dst.merge(src), std::bad_alloc);
  EXPECT_EQ(src.size() + dst.size(), 8U);
  for (const MapType* pMap : {&src, &dst}) {
    for (const auto& kv : *pMap) {
      EXPECT_EQ(kv.second, Mapped(100U, kv.first));
    }
  }
}

namespace {
struct FirstPmrVector {
  std::pmr::vector<int> first;
};

/// Mapped value which moves in two steps with another allocator. Not a standard layout type: its key is const.
struct PmrVectors : FirstPmrVector {
  using allocator_type = std::pmr::polymorphic_allocator<int>;

  explicit PmrVectors(const allocator_type& a) : FirstPmrVector{{20U, 1, a}}, second(20U, 2, a) {}
  PmrVectors(const PmrVectors&) = default;
  PmrVectors(PmrVectors&&) noexcept = default;
  PmrVectors(const PmrVectors& o, const allocator_type& a) : FirstPmrVector{{o.first, a}}, second(o.second, a) {}
  PmrVectors(PmrVectors&& o, const allocator_type& a)
      : FirstPmrVector{{std::move(o.first), a}}, second(std::move(o.second), a) {}
  PmrVectors& operator=(const PmrVectors&) = delete;
  PmrVectors& operator=(PmrVectors&&) = delete;
  ~PmrVectors() = default;

  std::pmr::vector<int> second;
};
}  // namespace

// The element whose merge failed is unchanged in the source.
TEST(HashTableTest, FailedMergeOfUnequalAllocatorsKeepsTheElement) {
  using Alloc = std::pmr::polymorphic_allocator<std::pair<const std::string, PmrVectors>>;
  using MapType = HashMap<std::string, PmrVectors, std::hash<std::string>, std::equal_to<std::string>, Alloc>;
  static_assert(hash_details::MovesWithKeyCopy<std::string, PmrVectors>::value, "");
  std::byte buffer[8192];
  int nbFailures = 0;
  for (std::size_t room = 64;; room += 64) {
    ASSERT_LE(room, sizeof(buffer));
    std::pmr::monotonic_buffer_resource resource(buffer, room, std::pmr::null_memory_resource());
    MapType src;
    src.try_emplace("a");
    MapType dst{Alloc(&resource)};
    bool merged = true;
    try {
      dst.merge(src);
    } catch (const std::bad_alloc&) {
      merged = false;
      ++nbFailures;
    }
    ASSERT_EQ(dst.size(), merged ? 1U : 0U);
    ASSERT_EQ(src.size(), merged ? 0U : 1U);
    const PmrVectors& vectors = (merged ? dst : src).at("a");
    ASSERT_EQ(vectors.first, std::pmr::vector<int>(20U, 1));
    ASSERT_EQ(vectors.second, std::pmr::vector<int>(20U, 2));
    if (merged) {
      break;
    }
  }
  EXPECT_GT(nbFailures, 2);
}
#endif

#ifdef __cpp_lib_memory_resource
// A string moved from another resource is allocated: if this throws, the hole which the element was built in stays in
// the list of the holes, although the move constructor of the element is noexcept.
TEST(HashTableTest, FailingPolymorphicAllocationInAHole) {
  struct FailingResource : std::pmr::memory_resource {
    void* do_allocate(std::size_t n, std::size_t align) override {
      if (fails) {
        throw std::bad_alloc();
      }
      return std::pmr::new_delete_resource()->allocate(n, align);
    }
    void do_deallocate(void* p, std::size_t n, std::size_t align) override {
      std::pmr::new_delete_resource()->deallocate(p, n, align);
    }
    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& o) const noexcept override { return this == &o; }

    bool fails = false;
  };
  using Value = std::pair<const int, std::pmr::string>;
  using MapType =
      HashMap<int, std::pmr::string, std::hash<int>, std::equal_to<int>, std::pmr::polymorphic_allocator<Value>>;
  const char* const text = "a string which is long enough to be allocated";
  FailingResource resource;
  MapType m(&resource);
  m.reserve(20);  // the invalidation checks do not move the elements then
  for (int i = 0; i < 6; ++i) {
    m.emplace(i, text);
  }
  m.erase(1);
  m.erase(3);
  Value value(5000000, std::pmr::string(text));  // of the default resource
  resource.fails = true;
  EXPECT_THROW(m.insert(std::move(value)), std::bad_alloc);
  resource.fails = false;
  EXPECT_EQ(m.size(), 4U);
  for (int i = 10; i < 20; ++i) {
    EXPECT_TRUE(m.emplace(i, text).second);
  }
  EXPECT_EQ(m.size(), 14U);
  for (const auto& [key, mapped] : m) {
    EXPECT_EQ(mapped, text) << key;
  }
  CheckLookups(m);
}
#endif

namespace {
/// Allocator whose 'construct' throws once after NbBeforeThrow() calls, whatever the constructor of the element does.
template <class T>
struct ThrowingConstructAllocator {
  using value_type = T;

  static int& NbBeforeThrow() {
    static int nbBeforeThrow = -1;
    return nbBeforeThrow;
  }

  ThrowingConstructAllocator() noexcept = default;
  template <class U>
  ThrowingConstructAllocator(const ThrowingConstructAllocator<U>&) noexcept {}  // NOLINT(google-explicit-constructor)

  T* allocate(std::size_t n) { return std::allocator<T>().allocate(n); }
  void deallocate(T* p, std::size_t n) noexcept { std::allocator<T>().deallocate(p, n); }

  template <class U, class... Args>
  void construct(U* p, Args&&... args) {
    if (NbBeforeThrow() >= 0 && NbBeforeThrow()-- == 0) {
      throw std::runtime_error("construct");
    }
    ::new (static_cast<void*>(p)) U(std::forward<Args>(args)...);
  }

  template <class U>
  bool operator==(const ThrowingConstructAllocator<U>&) const noexcept {
    return true;
  }
  template <class U>
  bool operator!=(const ThrowingConstructAllocator<U>&) const noexcept {
    return false;
  }
};

/// Counts its live objects. Its move cannot throw, but its bytes are not relocated.
struct CountedNothrowMove {
  static int& NbLive() {
    static int nbLive = 0;
    return nbLive;
  }

  CountedNothrowMove() noexcept { ++NbLive(); }
  CountedNothrowMove(CountedNothrowMove&&) noexcept { ++NbLive(); }
  CountedNothrowMove& operator=(CountedNothrowMove&&) noexcept = default;
  ~CountedNothrowMove() { --NbLive(); }
};
}  // namespace

// An allocator whose 'construct' throws while the elements move, to a larger or to a smaller storage, or to the inline
// one, leaves a valid table whose elements are destroyed once, although their move constructor is noexcept.
TEST(HashTableTest, AllocatorThrowingWhileTheElementsMove) {
  using Alloc = ThrowingConstructAllocator<std::pair<const int, CountedNothrowMove>>;
  const auto check = [](const auto* type) {
    static_cast<void>(type);  // MSVC refuses [[maybe_unused]] there in C++17
    using MapType = std::remove_cv_t<std::remove_pointer_t<decltype(type)>>;
    int nbFailures = 0;
    for (const int nbErased : {0, 6}) {
      for (int nbBefore = 0; nbBefore < 20; ++nbBefore) {
        const auto pMap = std::make_unique<MapType>();  // not on the stack, whose annotations each throw removes
        MapType& m = *pMap;
        for (int i = 0; i < 8; ++i) {
          m.try_emplace(i);
        }
        for (int i = 0; i < nbErased; ++i) {
          m.erase(i);
        }
        const auto size = m.size();
        Alloc::NbBeforeThrow() = nbBefore;
        try {
#ifdef AMC_NONSTD_FEATURES
          m.shrink_to_fit();
#endif
          for (int i = 100; i < 110; ++i) {
            m.try_emplace(i);
          }
        } catch (const std::runtime_error&) {
          ++nbFailures;
        }
        Alloc::NbBeforeThrow() = -1;
        ASSERT_GE(m.size(), size);
        ASSERT_EQ(CountedNothrowMove::NbLive(), static_cast<int>(m.size())) << nbErased << ' ' << nbBefore;
        for (int i = nbErased; i < 8; ++i) {
          ASSERT_TRUE(m.contains(i));
        }
        CheckLookups(m);
      }
      EXPECT_EQ(CountedNothrowMove::NbLive(), 0);
    }
    EXPECT_GT(nbFailures, 30);
  };
  check(static_cast<const HashMap<int, CountedNothrowMove, std::hash<int>, std::equal_to<int>, Alloc>*>(nullptr));
  check(
      static_cast<const SmallHashMap<int, CountedNothrowMove, 3, std::hash<int>, std::equal_to<int>, Alloc>*>(nullptr));
}

// The same allocator, while the node of an element is built: the element stays in its table.
TEST(HashTableTest, AllocatorThrowingInExtract) {
  const auto check = [](auto c) {
    using Container = decltype(c);
    const std::vector<typename Container::value_type> elems(c.begin(), c.end());
    Container::allocator_type::NbBeforeThrow() = 0;
    EXPECT_THROW(static_cast<void>(c.extract(c.begin())), std::runtime_error);
    Container::allocator_type::NbBeforeThrow() = -1;
    EXPECT_TRUE(std::equal(c.begin(), c.end(), elems.begin(), elems.end()));
    const typename Container::node_type node = c.extract(c.begin());
    EXPECT_FALSE(node.empty());
    EXPECT_EQ(c.size() + 1U, elems.size());
  };
  using Element = std::pair<const int, std::string>;
  using Alloc = ThrowingConstructAllocator<Element>;
  const std::initializer_list<Element> elems{{1, "one"}, {2, "two"}, {3, "three"}};
  check(HashMap<int, std::string, std::hash<int>, std::equal_to<int>, Alloc>(elems));
  check(SmallHashMap<int, std::string, 4, std::hash<int>, std::equal_to<int>, Alloc>(elems));
  check(SmallHashMap<int, std::string, 2, std::hash<int>, std::equal_to<int>, Alloc>(elems));
  check(HashSet<std::string, std::hash<std::string>, std::equal_to<>, ThrowingConstructAllocator<std::string>>(
      {"one", "two", "three"}));
}

// The same allocator, while merge moves all the elements at once into a table without storage, which stays usable.
TEST(HashTableTest, AllocatorThrowingInMerge) {
  const auto check = [](auto source, auto value) {
    using MapType = decltype(source);
    for (int i = 0; i < 100; ++i) {
      source.try_emplace(i, value());
    }
    const auto pMap = std::make_unique<MapType>();  // as above
    MapType::allocator_type::NbBeforeThrow() = 50;
    EXPECT_THROW(pMap->merge(source), std::runtime_error);
    MapType::allocator_type::NbBeforeThrow() = -1;
    EXPECT_TRUE(pMap->empty());
    EXPECT_EQ(pMap->bucket_count(), 0U);
    for (int i = 0; i < 100; ++i) {
      ASSERT_TRUE(pMap->try_emplace(i, value()).second);
    }
    CheckLookups(*pMap);
    EXPECT_TRUE(hash_details::TestAccess::CountersMatch(*pMap));
  };
  using Counted = std::pair<const int, CountedNothrowMove>;
  check(HashMap<int, CountedNothrowMove, std::hash<int>, std::equal_to<int>, ThrowingConstructAllocator<Counted>>(),
        [] { return CountedNothrowMove(); });
  EXPECT_EQ(CountedNothrowMove::NbLive(), 0);
  using Relocatable = ComplexTriviallyRelocatableType;
  using RelocatableAlloc = ThrowingConstructAllocator<std::pair<const int, Relocatable>>;
  check(FlatHashMap<int, Relocatable, std::hash<int>, std::equal_to<int>, RelocatableAlloc>(),
        [] { return Relocatable(1U); });
}

namespace {
/// Arena of the allocator which built each live element of the tables of BuilderArenaAllocator, and the number of
/// elements destroyed by an allocator of another arena.
struct ElementArenas {
  static std::map<const void*, int>& Builders() {
    static std::map<const void*, int> builders;
    return builders;
  }
  static int& NbMismatches() {
    static int nbMismatches = 0;
    return nbMismatches;
  }
};

/// Allocator of an arena, propagated by swaps, whose construct and destroy record the arena building each element (see
/// ElementArenas): allocators of different arenas are unequal.
template <class T>
struct BuilderArenaAllocator {
  using value_type = T;
  using propagate_on_container_swap = std::true_type;

  explicit BuilderArenaAllocator(int a = 0) noexcept : arena(a) {}
  template <class U>
  BuilderArenaAllocator(const BuilderArenaAllocator<U>& o) noexcept  // NOLINT(google-explicit-constructor)
      : arena(o.arena) {}

  T* allocate(std::size_t n) { return std::allocator<T>().allocate(n); }
  void deallocate(T* p, std::size_t n) noexcept { std::allocator<T>().deallocate(p, n); }

  template <class U, class... Args>
  void construct(U* p, Args&&... args) {
    ::new (static_cast<void*>(p)) U(std::forward<Args>(args)...);
    ElementArenas::Builders()[p] = arena;
  }

  template <class U>
  void destroy(U* p) noexcept {
    std::map<const void*, int>& builders = ElementArenas::Builders();
    const auto it = builders.find(p);
    if (it == builders.end() || it->second != arena) {
      ++ElementArenas::NbMismatches();
    }
    if (it != builders.end()) {
      builders.erase(it);
    }
    p->~U();
  }

  template <class U>
  bool operator==(const BuilderArenaAllocator<U>& o) const noexcept {
    return arena == o.arena;
  }
  template <class U>
  bool operator!=(const BuilderArenaAllocator<U>& o) const noexcept {
    return arena != o.arena;
  }

  int arena;
};
}  // namespace

// A swap of SmallHashMaps whose allocators propagate on swap, and whose elements move one by one (they are not
// trivially relocatable), destroys each element with the allocator which built it, also when copying an element throws
// (their moves may throw): both tables are then emptied.
TEST(HashTableTest, SwapDestroysWithTheBuildingAllocators) {
  using Alloc = BuilderArenaAllocator<std::pair<const int, ThrowingMoveType>>;
  using MapType = SmallHashMap<int, ThrowingMoveType, 4, std::hash<int>, std::equal_to<int>, Alloc>;
  const auto fill = [](MapType& m, int first, int nb) {
    for (int i = 0; i < nb; ++i) {
      m.try_emplace(first + i, first + i);
    }
  };
  // sizes of the two tables: 3 and 2 elements are inline, 20 and 30 are not
  const std::pair<int, int> sizes[] = {{3, 2}, {3, 20}, {20, 2}, {20, 30}};
  for (const auto& [nbA, nbB] : sizes) {
    for (int nbCopies = 0;; ++nbCopies) {
      SCOPED_TRACE(::testing::Message() << nbA << " and " << nbB << " elements, " << nbCopies << " copies");
      ASSERT_LT(nbCopies, 20);
      // on the heap, for the annotations of their inline storages (see AsanAnnotationsOfFailures)
      const auto pA = std::make_unique<MapType>(0, std::hash<int>(), std::equal_to<int>(), Alloc(1));
      const auto pB = std::make_unique<MapType>(0, std::hash<int>(), std::equal_to<int>(), Alloc(2));
      MapType& a = *pA;
      MapType& b = *pB;
      fill(a, 0, nbA);
      fill(b, 100, nbB);
      ThrowingMoveType::NbCopiesBeforeThrow() = nbCopies;
      bool failed = false;
      try {
        a.swap(b);
      } catch (const CopyException&) {
        failed = true;
      }
      ThrowingMoveType::NbCopiesBeforeThrow() = -1;
      EXPECT_EQ(ElementArenas::NbMismatches(), 0);
      if (failed) {
        EXPECT_TRUE(a.empty());
        EXPECT_TRUE(b.empty());
        continue;
      }
      EXPECT_EQ(a.get_allocator().arena, 2);
      EXPECT_EQ(b.get_allocator().arena, 1);
      ASSERT_EQ(a.size(), static_cast<std::size_t>(nbB));
      ASSERT_EQ(b.size(), static_cast<std::size_t>(nbA));
      for (int i = 0; i < nbB; ++i) {
        EXPECT_EQ(static_cast<int32_t>(a.at(100 + i)), 100 + i);
      }
      for (int i = 0; i < nbA; ++i) {
        EXPECT_EQ(static_cast<int32_t>(b.at(i)), i);
      }
      CheckLookups(a);
      CheckLookups(b);
      break;
    }
  }
  EXPECT_EQ(ElementArenas::NbMismatches(), 0);
  EXPECT_TRUE(ElementArenas::Builders().empty());
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

// Invalidation checks: with AddressSanitizer, the insertions move the storage, so that the references, pointers and
// iterators kept across them are reported (see HashTable::movesForChecks)

namespace {
/// Basic allocator counting its allocations, which throw std::bad_alloc while 'Fails()'.
struct ChecksAllocator : SimpleAllocator {
  static int& NbAllocations() {
    static int nbAllocations = 0;
    return nbAllocations;
  }
  static bool& Fails() {
    static bool fails = false;
    return fails;
  }

  void* allocate(std::size_t n) {
    if (Fails()) {
      throw std::bad_alloc();
    }
    ++NbAllocations();
    return SimpleAllocator::allocate(n);
  }

  void* reallocate(void* p, std::size_t oldSz, std::size_t newSz) {
    if (Fails()) {
      throw std::bad_alloc();
    }
    if (oldSz == newSz) {
      return p;  // in place, like 'realloc' may do: a storage moved for the invalidation checks must not be reallocated
    }
    ++NbAllocations();
    return SimpleAllocator::reallocate(p, oldSz, newSz);
  }
};

template <class Key, class T>
using ChecksMap = HashMap<Key, T, std::hash<Key>, std::equal_to<Key>,
                          BasicAllocatorWrapper<std::pair<const Key, T>, ChecksAllocator>>;
template <class Key, class T>
using ChecksFlatMap = FlatHashMap<Key, T, std::hash<Key>, std::equal_to<Key>,
                                  BasicAllocatorWrapper<std::pair<const Key, T>, ChecksAllocator>>;
template <class Key, class T, std::uintmax_t N>
using ChecksSmallMap = SmallHashMap<Key, T, N, std::hash<Key>, std::equal_to<Key>,
                                    BasicAllocatorWrapper<std::pair<const Key, T>, ChecksAllocator>>;

/// Address of the element of key 'k' of 't', as an integer (it is compared after the element moved).
template <class C>
std::uintptr_t AddressOf(const C& t, int k) {
  return reinterpret_cast<std::uintptr_t>(std::addressof(*t.find(Make<typename C::key_type>(k))));
}

template <class C>
void CheckTableLookups(const C& t) {
  if constexpr (IsHashMap<C>::value) {
    CheckLookups(t);
  } else {
    CheckSetLookups(t);
  }
}

/// The storage moving at each insertion, into a table of type C of 'nbElements' elements, beyond its inline storage:
/// each insertion function moves the elements when it inserts one, never for a present key, and the table stays
/// consistent.
template <class C>
void CheckMovesOfInsertions(int nbElements) {
  C t;
  {
    const ChecksMoves sometimes(Moves::kSometimes);  // faster for the large tables
    for (int k = 0; k < nbElements; ++k) {
      ASSERT_TRUE(InsertWith(t, k, static_cast<unsigned>(k)));
    }
  }
  const ChecksMoves always(Moves::kAlways);
  const unsigned nbVariants = IsHashMap<C>::value ? 9U : 4U;
  for (unsigned variant = 0; variant < nbVariants; ++variant) {
    SCOPED_TRACE(variant);
    const std::uintptr_t first = AddressOf(t, 0);
    ASSERT_FALSE(InsertWith(t, 0, variant));
    EXPECT_EQ(AddressOf(t, 0), first);
#ifdef AMC_NONSTD_FEATURES
    const auto capacity = t.capacity();
#endif
    ASSERT_TRUE(InsertWith(t, nbElements + static_cast<int>(variant), variant));
    EXPECT_NE(AddressOf(t, 0), first);
#ifdef AMC_NONSTD_FEATURES
    if (t.size() <= capacity) {
      EXPECT_EQ(t.capacity(), capacity);  // moved, not grown
    }
#endif
    EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(t));
  }
  // a node handle
  C other;
  InsertWith(other, 2 * nbElements, 0);
  typename C::node_type node = other.extract(Make<typename C::key_type>(2 * nbElements));
  const std::uintptr_t first = AddressOf(t, 0);
  EXPECT_TRUE(t.insert(std::move(node)).inserted);
  EXPECT_NE(AddressOf(t, 0), first);
  CheckTableLookups(t);
}

/// The storage moving at each insertion: a reference and an iterator kept across the insertion of an element into a
/// table of type C of 'nbElements' elements (beyond its inline storage) are reported.
template <class C>
void CheckKeptAcrossInsertionReported(int nbElements) {
  using K = typename C::key_type;
  const ChecksMoves always(Moves::kAlways);
  C t;
  for (int k = 0; k < nbElements; ++k) {
    InsertWith(t, k, 0);
  }
  const auto* kept = std::addressof(*t.find(Make<K>(1)));
  const auto it = t.find(Make<K>(2));
  InsertWith(t, nbElements, 1);
  EXPECT_DEATH(ReadBytes(*kept), "heap-use-after-free");
  EXPECT_DEATH(ReadBytes(*it), "heap-use-after-free");
}
}  // namespace

TEST(HashTableTest, InvalidationChecksMoveTheStorage) {
  if (!hash_details::kInvalidationChecks) {
    GTEST_SKIP() << "without the invalidation checks";
  }
  CheckMovesOfInsertions<HashMap<int, int>>(10);
  CheckMovesOfInsertions<FlatHashMap<int, int>>(10);
  CheckMovesOfInsertions<HashMap<std::string, std::string>>(10);  // moved one by one
  CheckMovesOfInsertions<HashMap<int, ThrowingMoveType>>(10);     // copied, the new element built in the new storage
  CheckMovesOfInsertions<SmallHashMap<int, int, 4>>(10);
  CheckMovesOfInsertions<SmallHashMap<std::string, int, 4>>(10);
  CheckMovesOfInsertions<HashSet<std::string>>(10);
  CheckMovesOfInsertions<FlatHashSet<std::uint64_t>>(10);
  CheckMovesOfInsertions<SmallHashSet<std::uint32_t, 2>>(10);
  CheckMovesOfInsertions<ChecksMap<int, int>>(10);  // its allocator reallocates in place
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);

  // a large table too
  CheckMovesOfInsertions<HashMap<int, int>>(10000);
  CheckMovesOfInsertions<FlatHashMap<int, int>>(10000);
  CheckMovesOfInsertions<ChecksMap<int, int>>(10000);

  // the inline elements never move
  const ChecksMoves always(Moves::kAlways);
  SmallHashMap<int, int, 4> small{{0, 0}, {1, 1}};
  const std::uintptr_t first = AddressOf(small, 0);
  small.emplace(2, 2);
  small.erase(1);
  small.emplace(3, 3);
  EXPECT_EQ(AddressOf(small, 0), first);
  EXPECT_EQ(small.bucket_count(), 0U);

  // the keys are not hashed again: the slots of the flat storage are relocated, the index of the dense storage kept
  FlatHashMap<std::uint64_t, int, CountingHash<std::uint64_t>> flat;
  HashMap<std::uint64_t, int, CountingHash<std::uint64_t>> dense;
  for (std::uint64_t k = 0; k < 10; ++k) {
    flat.emplace(k, 0);
    dense.emplace(k, 0);
  }
  const std::uintptr_t flatFirst = AddressOf(flat, 0);
  const std::uintptr_t denseFirst = AddressOf(dense, 0);
  CountingHash<std::uint64_t>::NbCalls() = 0;
  flat.emplace(100, 0);
  dense.emplace(100, 0);
  EXPECT_EQ(CountingHash<std::uint64_t>::NbCalls(), 2);
  EXPECT_NE(AddressOf(flat, 0), flatFirst);
  EXPECT_NE(AddressOf(dense, 0), denseFirst);
}

TEST(HashTableTest, InvalidationChecksReported) {
  if (!hash_details::kInvalidationChecks) {
    GTEST_SKIP() << "without the invalidation checks";
  }
  CheckKeptAcrossInsertionReported<HashMap<int, int>>(10);
  CheckKeptAcrossInsertionReported<FlatHashMap<int, int>>(10);
  CheckKeptAcrossInsertionReported<HashMap<std::string, std::string>>(10);
  CheckKeptAcrossInsertionReported<HashMap<int, ThrowingMoveType>>(10);
  CheckKeptAcrossInsertionReported<SmallHashMap<int, int, 4>>(10);
  CheckKeptAcrossInsertionReported<HashSet<std::uint64_t>>(10);
  CheckKeptAcrossInsertionReported<FlatHashSet<std::uint64_t>>(10);

  // the probability of the programs: always for a small storage (4 slots here, with room for the new element)
  HashMap<int, int> m;
  for (int k = 0; k < 3; ++k) {
    m.emplace(k, k);
  }
  const int* kept = &m.at(1);
  m.emplace(3, 3);
  EXPECT_DEATH(ReadBytes(*kept), "heap-use-after-free");
}

// The insertions up to the size given to reserve move nothing, also after erasures and clear(), in the copies which
// keep the index, after a move or a swap. The reservations of the tables themselves (range insertions, constructors
// with a bucket count, rehash) are not the ones of the user.
template <class C>
void CheckReservedRoom() {
  using K = typename C::key_type;
  const ChecksMoves always(Moves::kAlways);
  C t;
  t.reserve(20);
  EXPECT_EQ(hash_details::TestAccess::Reserved(t), 20U);
  InsertWith(t, 0, 0);
  const std::uintptr_t first = AddressOf(t, 0);
  for (int k = 1; k < 20; ++k) {
    InsertWith(t, k, static_cast<unsigned>(k));
  }
  t.erase(Make<K>(5));
  InsertWith(t, 100, 0);
  EXPECT_EQ(AddressOf(t, 0), first);
  t.reserve(10);  // the largest reservation is kept
  EXPECT_EQ(hash_details::TestAccess::Reserved(t), 20U);
  // a reservation which throws reserves nothing, also in a table of one element (inline in a SmallHashMap)
  EXPECT_THROW(t.reserve(std::numeric_limits<typename C::size_type>::max()), std::overflow_error);
  EXPECT_EQ(hash_details::TestAccess::Reserved(t), 20U);
  C failed;
  InsertWith(failed, 0, 0);
  EXPECT_THROW(failed.reserve(std::numeric_limits<typename C::size_type>::max()), std::overflow_error);
  EXPECT_EQ(hash_details::TestAccess::Reserved(failed), 0U);

  C copy(t);
  EXPECT_EQ(hash_details::TestAccess::Reserved(copy), 20U);
  const std::uintptr_t copyFirst = AddressOf(copy, 0);
  copy.erase(Make<K>(6));
  InsertWith(copy, 101, 1);
  EXPECT_EQ(AddressOf(copy, 0), copyFirst);
  C moved(std::move(copy));
  EXPECT_EQ(hash_details::TestAccess::Reserved(moved), 20U);
  EXPECT_EQ(hash_details::TestAccess::Reserved(copy), 0U);  // NOLINT(bugprone-use-after-move)
  C other;
  InsertWith(other, 0, 0);
  swap(moved, other);
  EXPECT_EQ(hash_details::TestAccess::Reserved(other), 20U);
  EXPECT_EQ(hash_details::TestAccess::Reserved(moved), 0U);
  C assigned;
  assigned = other;
  EXPECT_EQ(hash_details::TestAccess::Reserved(assigned), 20U);
  C moveAssigned;
  moveAssigned = std::move(assigned);  // into an empty table
  EXPECT_EQ(hash_details::TestAccess::Reserved(moveAssigned), 20U);
  C nonEmpty;
  InsertWith(nonEmpty, 0, 0);
  nonEmpty = std::move(moveAssigned);
  EXPECT_EQ(hash_details::TestAccess::Reserved(nonEmpty), 20U);
  EXPECT_EQ(hash_details::TestAccess::Reserved(moveAssigned), 0U);  // NOLINT(bugprone-use-after-move)
  const C movedWithAllocator(std::move(nonEmpty), typename C::allocator_type());
  EXPECT_EQ(hash_details::TestAccess::Reserved(movedWithAllocator), 20U);

  t.clear();
  for (int k = 0; k < 20; ++k) {
    InsertWith(t, k, static_cast<unsigned>(k));
  }
  EXPECT_EQ(AddressOf(t, 0), first);  // the first position again, in the same storage
  InsertWith(t, 20, 0);
  EXPECT_NE(AddressOf(t, 0), first);
  CheckTableLookups(t);

  // reserved by the table itself: a range insertion, the constructor with a bucket count
  std::vector<typename C::value_type> values;
  for (int k = 0; k < 20; ++k) {
    if constexpr (IsHashMap<C>::value) {
      values.emplace_back(Make<K>(k), Make<typename C::mapped_type>(k));
    } else {
      values.push_back(Make<K>(k));
    }
  }
  C ranged(values.begin(), values.end());
  C rangedWithBuckets(values.begin(), values.end(), 50);
  C withBuckets(100);
  withBuckets.insert(values.begin(), values.end());
  for (C* table : {&ranged, &rangedWithBuckets, &withBuckets}) {
    EXPECT_EQ(hash_details::TestAccess::Reserved(*table), 0U);
    table->erase(Make<K>(3));
    const std::uintptr_t before = AddressOf(*table, 0);
    InsertWith(*table, 3, 0);  // in the hole
    EXPECT_NE(AddressOf(*table, 0), before);
  }

  // what may shrink the table keeps at most the room left
  C shrunk;
  shrunk.reserve(1000);
  for (int k = 0; k < 10; ++k) {
    InsertWith(shrunk, k, 0);
  }
  shrunk.rehash(0);
  EXPECT_LT(hash_details::TestAccess::Reserved(shrunk), 1000U);
  EXPECT_GE(hash_details::TestAccess::Reserved(shrunk), 10U);
  C lowered;
  lowered.reserve(1000);
  lowered.max_load_factor(0.1F);  // the same index, which holds fewer elements
  EXPECT_LT(hash_details::TestAccess::Reserved(lowered), 1000U);
  if constexpr (!kFlatStorage<C>) {
    // a copy leaving out the holes (more than half of the positions), with the smallest index
    C holes;
    holes.reserve(100);
    for (int k = 0; k < 40; ++k) {
      InsertWith(holes, k, 0);
    }
    for (int k = 0; k < 30; ++k) {
      holes.erase(Make<K>(k));
    }
    const C compacted(holes);
    EXPECT_EQ(hash_details::TestAccess::Reserved(holes), 100U);
    EXPECT_LE(hash_details::TestAccess::Reserved(compacted), compacted.size());
  }
#ifdef AMC_NONSTD_FEATURES
  C fitted;
  fitted.reserve(1000);
  for (int k = 0; k < 10; ++k) {
    InsertWith(fitted, k, 0);
  }
  fitted.shrink_to_fit();
  EXPECT_LE(hash_details::TestAccess::Reserved(fitted), fitted.capacity());
#endif
}

TEST(HashTableTest, InvalidationChecksReservedRoom) {
  if (!hash_details::kInvalidationChecks) {
    GTEST_SKIP() << "without the invalidation checks";
  }
  CheckReservedRoom<HashMap<int, int>>();
  CheckReservedRoom<FlatHashMap<int, int>>();
  CheckReservedRoom<HashMap<std::string, std::string>>();
  CheckReservedRoom<SmallHashMap<int, int, 4>>();
  CheckReservedRoom<HashSet<std::string>>();
}

namespace {
/// A merge into a table of type MapType of 10 elements moves its storage once, before its first element moves, not when
/// it moves none, and keeps the reservation of the user.
template <class MapType>
void CheckMergeMoves() {
  const ChecksMoves always(Moves::kAlways);
  MapType dest;
  MapType src;
  for (int k = 0; k < 10; ++k) {
    dest.emplace(k, k);
  }
  for (int k = 100; k < 105; ++k) {
    src.emplace(k, k);
  }
  src.emplace(0, -1);
  const int* kept = &dest.at(1);
  ChecksAllocator::NbAllocations() = 0;
  dest.merge(src);  // no growth
  EXPECT_EQ(ChecksAllocator::NbAllocations(), 1);
  EXPECT_EQ(dest.size(), 15U);
  EXPECT_EQ(src.size(), 1U);
  EXPECT_DEATH(ReadBytes(*kept), "heap-use-after-free");
  const std::uintptr_t first = AddressOf(dest, 0);
  dest.merge(src);  // nothing to move
  EXPECT_EQ(AddressOf(dest, 0), first);
  dest.reserve(30);
  const std::uintptr_t reservedFirst = AddressOf(dest, 0);
  for (int k = 200; k < 210; ++k) {
    src.emplace(k, k);
  }
  ChecksAllocator::NbAllocations() = 0;
  dest.merge(src);
  EXPECT_EQ(ChecksAllocator::NbAllocations(), 0);
  EXPECT_EQ(AddressOf(dest, 0), reservedFirst);
  EXPECT_EQ(hash_details::TestAccess::Reserved(dest), 30U);
  EXPECT_EQ(dest.size(), 25U);
  CheckLookups(dest);
  CheckLookups(src);
}

/// The storage moving at each insertion, its allocation fails: the insertion into a table of type MapType throws, and
/// changes nothing.
template <class MapType>
void CheckFailedMove() {
  const ChecksMoves always(Moves::kAlways);
  MapType m;
  for (int k = 0; k < 10; ++k) {
    m.emplace(k, k);
  }
  const std::uintptr_t first = AddressOf(m, 0);
  ChecksAllocator::Fails() = true;
  EXPECT_THROW(m.emplace(100, 100), std::bad_alloc);
  EXPECT_THROW(m[101] = 101, std::bad_alloc);
  ChecksAllocator::Fails() = false;
  EXPECT_EQ(m.size(), 10U);
  EXPECT_EQ(AddressOf(m, 0), first);
  EXPECT_FALSE(m.contains(100));
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  m.emplace(100, 100);
  EXPECT_NE(AddressOf(m, 0), first);
  CheckLookups(m);
}

/// The storage moving at each insertion: the arguments of the insertions may refer to elements of the table.
template <class MapType>
void CheckArgumentsReferringToMovedElements() {
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  const ChecksMoves always(Moves::kAlways);
  MapType m;
  m[Make<K>(0)] = Make<V>(42);
  for (int i = 1; i < 40; ++i) {
    m.insert_or_assign(Make<K>(i), m.at(Make<K>(0)));
    m.try_emplace(Make<K>(1000 + i), m.at(Make<K>(0)));
    m.emplace(Make<K>(2000 + i), m.at(Make<K>(0)));
    m.insert(*m.find(Make<K>(i)));  // present
  }
  EXPECT_EQ(m.size(), 3U * 39U + 1U);
  for (const auto& kv : m) {
    ASSERT_EQ(ToInt(kv.second), 42);
  }
  CheckLookups(m);
}
}  // namespace

TEST(HashTableTest, InvalidationChecksOfMerges) {
  if (!hash_details::kInvalidationChecks) {
    GTEST_SKIP() << "without the invalidation checks";
  }
  CheckMergeMoves<ChecksMap<int, int>>();
  CheckMergeMoves<ChecksFlatMap<int, int>>();
  CheckMergeMoves<ChecksSmallMap<int, int, 4>>();

  // the source held by an element of the destination: no move, which would move the source
  const ChecksMoves always(Moves::kAlways);
  MapTree root;
  for (int i = 0; i < 4; ++i) {
    root.children[i].name = Make<std::string>(i);
  }
  for (int j = 0; j < 20; ++j) {
    root.children.at(1).children[1000 + j].name = Make<std::string>(1000 + j);
  }
  root.children.merge(root.children.at(1).children);
  EXPECT_EQ(root.children.size(), 24U);
  EXPECT_TRUE(root.children.at(1).children.empty());
  EXPECT_EQ(hash_details::TestAccess::Reserved(root.children), 0U);  // its growth is not a reservation of the user
  CheckLookups(root.children);

  // owned through a pointer by an element whose copy copies it: no move either
  const int nbLive = DeepPtrTree::NbLive();
  const auto children = [](DeepPtrTree& node) -> HashMap<int, DeepPtrTree>& { return node.Children(); };
  CheckMergeFromOwnedSource<HashMap<int, DeepPtrTree>>(5, 20, children);
  CheckMergeFromOwnedSource<SmallHashMap<int, DeepPtrTree, 4>>(9, 20, children);
  EXPECT_EQ(DeepPtrTree::NbLive(), nbLive);
}

TEST(HashTableTest, InvalidationChecksStrongGuarantee) {
  if (!hash_details::kInvalidationChecks) {
    GTEST_SKIP() << "without the invalidation checks";
  }
  CheckFailedMove<ChecksMap<int, int>>();
  CheckFailedMove<ChecksFlatMap<int, int>>();
  CheckFailedMove<ChecksSmallMap<int, int, 4>>();
  {
    const ChecksMoves always(Moves::kAlways);
    // the copy of an element whose move may throw
    HashMap<int, ThrowingMoveType> m;
    for (int k = 0; k < 10; ++k) {
      m.try_emplace(k, k);
    }
    const std::uintptr_t first = AddressOf(m, 0);
    ThrowingMoveType::NbCopiesBeforeThrow() = 3;
    EXPECT_THROW(m.try_emplace(100, 100), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(m.size(), 10U);
    EXPECT_EQ(AddressOf(m, 0), first);
    EXPECT_FALSE(m.contains(100));
    m.try_emplace(100, 100);
    EXPECT_EQ(m.at(100), 100);
    CheckLookups(m);

    // the construction of the element: nothing moved (see CheckFailedInsertions)
    CheckFailedInsertions<HashMap<int, int>>();
    CheckFailedInsertions<FlatHashMap<int, int>>();
    CheckFailedInsertions<HashMap<int, ComplexNonTriviallyRelocatableType>>();
    CheckFailedInsertions<HashMap<int, ThrowingMoveType>>();
    CheckFailedInsertions<SmallHashMap<int, ThrowingMoveType, 4>>();
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);

  CheckArgumentsReferringToMovedElements<HashMap<int, std::string>>();
  CheckArgumentsReferringToMovedElements<HashMap<int, ThrowingMoveType>>();
  CheckArgumentsReferringToMovedElements<FlatHashMap<int, int>>();
  CheckArgumentsReferringToMovedElements<SmallHashMap<std::string, std::string, 4>>();
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

// The storage moving at each insertion: the dense storage keeps the positions of its elements and its holes, and the
// annotations of all the tables match their state (see CheckDenseIterationOrder)
TEST(HashTableTest, InvalidationChecksKeepTheOrder) {
  if (!hash_details::kInvalidationChecks) {
    GTEST_SKIP() << "without the invalidation checks";
  }
  const ChecksMoves always(Moves::kAlways);
  CheckDenseIterationOrder<HashMap<std::uint32_t, std::uint32_t>>(11);
  CheckDenseIterationOrder<HashMap<std::string, std::string>>(12);
  CheckDenseIterationOrder<SmallHashMap<std::uint32_t, ThrowingMoveType, 4>>(13);
  CheckDenseIterationOrder<HashSet<std::string>>(14);
  EXPECT_EQ(ThrowingMoveType::NbLive(), 0);
}

}  // namespace amc
