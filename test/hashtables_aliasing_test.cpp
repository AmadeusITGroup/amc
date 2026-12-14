// Tests of the assignments and merges of hash tables from tables owned by their own elements, and of the order of the
// merges.

#include "hashtablestestcommon.hpp"

namespace amc {

// A hash table may be assigned from a table held by one of its own elements (recursive mapped type): it takes the
// elements before it destroys the old ones. Assigning the whole enclosing object
// ('root = std::move(root.children.at(k))') is undefined for any container: its implicit assignment reads the other
// members of the source after the map destroyed it.
TEST(HashTableTest, AssignmentFromOwnElement) {
  // 'nbChildren' children of the root, each with 'nbGrandChildren' children
  const auto build = [](int nbChildren, int nbGrandChildren) {
    MapTree root;
    root.name = Make<std::string>(0);
    for (int i = 0; i < nbChildren; ++i) {
      MapTree& child = root.children[i];
      child.name = Make<std::string>(100 + i);
      for (int j = 0; j < nbGrandChildren; ++j) {
        child.children[j].name = Make<std::string>(1000 + 10 * i + j);
      }
    }
    return root;
  };
  {
    MapTree root = build(8, 40);
    root.children = std::move(root.children.at(2).children);
    EXPECT_EQ(root.children.size(), 40U);
    EXPECT_EQ(root.children.at(7).name, Make<std::string>(1027));
    CheckLookups(root.children);
  }
  {
    MapTree root = build(4, 20);
    root.children = root.children.at(1).children;  // a copy of the elements of its own element
    EXPECT_EQ(root.children.size(), 20U);
    EXPECT_EQ(root.children.at(7).name, Make<std::string>(1017));
    CheckLookups(root.children);
  }
  {
    // the source holds elements of the destination (not the other way round): nothing special
    MapTree root = build(4, 20);
    MapTree child = std::move(root.children.at(1));
    root.children = std::move(child.children);
    EXPECT_EQ(root.children.size(), 20U);
    CheckLookups(root.children);
  }
}

namespace {
/// Tree whose nodes own their children through pointers, in a SmallHashMap whose elements may be inline: the source
/// of an assignment may be the map of a node owned by an element of the destination, with inline elements.
struct PtrTree {
  SmallHashMap<int, std::unique_ptr<PtrTree>, 4> children;
  std::string name;
};

/// Same, with a stateful allocator propagating on move assignment: the one of the source is taken before the source
/// is destroyed with the elements of the destination.
struct ArenaPtrTree {
  using Alloc = PropagatingArenaAllocator<std::pair<const int, std::unique_ptr<ArenaPtrTree>>>;

  explicit ArenaPtrTree(int arena) : children(Alloc(ArenaAllocator(arena))) {}

  SmallHashMap<int, std::unique_ptr<ArenaPtrTree>, 4, std::hash<int>, std::equal_to<int>, Alloc> children;
  std::string name;
};

/// Root of 'nbChildren' children, each with 'nbGrandChildren' children: the map of the children of the child i is in
/// the arena 10 + i (for ArenaPtrTree).
template <class Tree>
std::unique_ptr<Tree> BuildPtrTree(int nbChildren, int nbGrandChildren) {
  const auto makeNode = [](int arena, int nameId) {
    std::unique_ptr<Tree> node;
    if constexpr (std::is_same<Tree, PtrTree>::value) {
      (void)arena;
      node = std::make_unique<Tree>();
    } else {
      node = std::make_unique<Tree>(arena);
    }
    node->name = Make<std::string>(nameId);
    return node;
  };
  std::unique_ptr<Tree> root = makeNode(1, 0);
  for (int i = 0; i < nbChildren; ++i) {
    std::unique_ptr<Tree> child = makeNode(10 + i, 100 + i);
    for (int j = 0; j < nbGrandChildren; ++j) {
      child->children.emplace(j, makeNode(0, 1000 + 10 * i + j));
    }
    root->children.emplace(i, std::move(child));
  }
  return root;
}
}  // namespace

// The source of a move assignment may be owned through a pointer by an element of the destination, inline or not on
// both sides: its storage (and its allocator, when it propagates) is taken aside before the destination destroys its
// elements, and never read after (ASan reports the reads otherwise).
TEST(HashTableTest, MoveAssignmentFromMapOwnedByOwnElement) {
  const int64_t nbLive = ArenaAllocator::NbLiveAllocations();
  // (number of children, number of grand children): inline (at most 4) or indexed, for the destination and the source
  for (const auto& [nbChildren, nbGrandChildren] :
       {std::pair{3, 2}, std::pair{8, 3}, std::pair{3, 10}, std::pair{8, 10}}) {
    SCOPED_TRACE(::testing::Message() << nbChildren << " children of " << nbGrandChildren << " children");
    {
      std::unique_ptr<PtrTree> root = BuildPtrTree<PtrTree>(nbChildren, nbGrandChildren);
      root->children = std::move(root->children.at(1)->children);
      ASSERT_EQ(root->children.size(), static_cast<std::size_t>(nbGrandChildren));
      for (int j = 0; j < nbGrandChildren; ++j) {
        EXPECT_EQ(root->children.at(j)->name, Make<std::string>(1010 + j));
      }
      CheckLookups(root->children);
    }
    {
      std::unique_ptr<ArenaPtrTree> root = BuildPtrTree<ArenaPtrTree>(nbChildren, nbGrandChildren);
      root->children = std::move(root->children.at(2)->children);
      ASSERT_EQ(root->children.size(), static_cast<std::size_t>(nbGrandChildren));
      EXPECT_TRUE(root->children.get_allocator() == ArenaPtrTree::Alloc(ArenaAllocator(12)));  // propagated
      for (int j = 0; j < nbGrandChildren; ++j) {
        EXPECT_EQ(root->children.at(j)->name, Make<std::string>(1020 + j));
      }
      root->children.emplace(100, std::make_unique<ArenaPtrTree>(0));  // allocates from the propagated arena
      CheckLookups(root->children);
    }
  }
  EXPECT_EQ(ArenaAllocator::NbArenaMismatches(), 0);
  EXPECT_EQ(ArenaAllocator::NbLiveAllocations(), nbLive);
}

namespace {
/// Element of a FlatHashMap holding a HashMap of the same element type, declared trivially relocatable (a HashMap is):
/// the source of a merge into the FlatHashMap may be held by one of its elements.
struct FlatNode {
  using trivially_relocatable = std::true_type;

  HashMap<int, FlatNode> children;
  int value = 0;
};
}  // namespace

// The source of a merge may be held by an element of the destination, which the growth of the destination moves: the
// destination grows first, once, and finds the source at its new place. The elements whose keys are in the destination
// stay in the source. ASan reports the reads at the old place otherwise.
TEST(HashTableTest, MergeFromMapHeldByOwnElement) {
  {
    // HashMap: its array of elements grows
    MapTree root;
    for (int i = 0; i < 4; ++i) {
      root.children[i].name = Make<std::string>(i);
    }
    HashMap<int, MapTree>& source = root.children.at(1).children;
    for (int j = 0; j < 100; ++j) {
      source[1000 + j].name = Make<std::string>(1000 + j);
    }
    source[2].name = "kept";  // the key 2 is in the destination: stays in the source
    root.children.merge(root.children.at(1).children);
    ASSERT_EQ(root.children.size(), 104U);
    ASSERT_EQ(root.children.at(1).children.size(), 1U);
    EXPECT_EQ(root.children.at(1).children.at(2).name, "kept");
    EXPECT_EQ(root.children.at(2).name, Make<std::string>(2));
    for (int j = 0; j < 100; ++j) {
      ASSERT_EQ(root.children.at(1000 + j).name, Make<std::string>(1000 + j));
    }
    CheckLookups(root.children);
    root.children.merge(root.children.at(1).children);  // nothing to move: no growth
    EXPECT_EQ(root.children.at(1).children.size(), 1U);
    EXPECT_EQ(root.children.size(), 104U);
  }
  {
    // SmallHashMap: its elements leave the inline storage, keeping their positions
    SmallHashMap<int, MapTree, 4> small;
    for (int i = 0; i < 3; ++i) {
      small[i].name = Make<std::string>(i);
    }
    HashMap<int, MapTree>& source = small.at(1).children;
    for (int j = 0; j < 20; ++j) {
      source[100 + j].name = Make<std::string>(100 + j);
    }
    source[0].name = "kept";
    small.merge(small.at(1).children);
    ASSERT_EQ(small.size(), 23U);
    ASSERT_EQ(small.at(1).children.size(), 1U);
    EXPECT_EQ(small.at(1).children.at(0).name, "kept");
    for (int j = 0; j < 20; ++j) {
      ASSERT_EQ(small.at(100 + j).name, Make<std::string>(100 + j));
    }
    CheckLookups(small);
  }
  {
    // FlatHashMap: its index is rebuilt, the element holding the source moves to another slot
    FlatHashMap<int, FlatNode> flat;
    for (int i = 0; i < 4; ++i) {
      flat[i].value = i;
    }
    HashMap<int, FlatNode>& source = flat.at(1).children;
    for (int j = 0; j < 100; ++j) {
      source[1000 + j].value = 1000 + j;
    }
    source[3].value = -3;
    flat.merge(flat.at(1).children);
    ASSERT_EQ(flat.size(), 104U);
    ASSERT_EQ(flat.at(1).children.size(), 1U);
    EXPECT_EQ(flat.at(1).children.at(3).value, -3);
    EXPECT_EQ(flat.at(3).value, 3);
    for (int j = 0; j < 100; ++j) {
      ASSERT_EQ(flat.at(1000 + j).value, 1000 + j);
    }
    CheckLookups(flat);
  }
  {
    // FlatHashMap whose index doubles (from 1 to 2 groups): the element holding the source is followed too
    FlatHashMap<int, FlatNode> flat;
    for (int i = 0; i < 4; ++i) {
      flat[i].value = i;
    }
    HashMap<int, FlatNode>& source = flat.at(1).children;
    for (int j = 0; j < 8; ++j) {
      source[1000 + j].value = 1000 + j;
    }
    const auto nbBuckets = flat.bucket_count();
    flat.merge(flat.at(1).children);
    EXPECT_EQ(flat.bucket_count(), 2U * nbBuckets);
    ASSERT_EQ(flat.size(), 12U);
    EXPECT_TRUE(flat.at(1).children.empty());
    for (int j = 0; j < 8; ++j) {
      ASSERT_EQ(flat.at(1000 + j).value, 1000 + j);
    }
    CheckLookups(flat);
  }
}

namespace {
/// Hash and equality of the integers of the same tens.
struct SameTensHash {
  std::size_t operator()(int k) const { return std::hash<int>()(k / 10); }
};
struct SameTensEqual {
  bool operator()(int lhs, int rhs) const { return lhs / 10 == rhs / 10; }
};
}  // namespace

// The source of the merge is owned through a pointer by an element of the destination whose move may throw: growing the
// destination copies, then destroys this element and the source. The elements to merge leave the source first, in the
// same growth, so that the copy of the source has the elements left in it (ASan reports the reads of the destroyed
// source otherwise).
TEST(HashTableTest, MergeFromMapOwnedThroughPointerByOwnElement) {
  using Map = HashMap<int, DeepPtrTree>;
  using SmallMap = SmallHashMap<int, DeepPtrTree, 4>;
  static_assert(!std::is_nothrow_move_constructible<DeepPtrTree>::value, "");
  const auto children = [](DeepPtrTree& node) -> HashMap<int, DeepPtrTree>& { return node.Children(); };
  const auto smallChildren = [](DeepPtrTree& node) -> SmallHashMap<int, DeepPtrTree, 8>& {
    return node.SmallChildren();
  };
  const int nbLive = DeepPtrTree::NbLive();
  // storage of 4 elements full or not, inline elements, source with inline elements
  for (int nbElems : {3, 4, 9}) {
    CheckMergeFromOwnedSource<Map>(nbElems, 100, children);
    CheckMergeFromOwnedSource<Map>(nbElems, 5, smallChildren);
    CheckMergeFromOwnedSource<SmallMap>(nbElems, 100, children);
    CheckMergeFromOwnedSource<SmallMap>(nbElems, 5, smallChildren);
  }
  EXPECT_EQ(DeepPtrTree::NbLive(), nbLive);

  // keys equivalent in the destination, not in the source: the first one of each tens goes, the others stay
  {
    HashMap<int, DeepPtrTree, SameTensHash, SameTensEqual> dest;
    for (int i = 0; i < 4; ++i) {
      dest[10 * i].name = Make<std::string>(i);
    }
    HashMap<int, DeepPtrTree>& source = dest.at(10).Children();
    for (int j = 0; j < 100; ++j) {
      source[1000 + j].name = Make<std::string>(1000 + j);
    }
    source[5].name = "kept";
    std::map<int, int> firstOfTens;  // tens -> its first key in the iteration order of the source
    for (const auto& elem : source) {
      if (elem.first >= 1000) {
        firstOfTens.emplace(elem.first / 10, elem.first);
      }
    }
    dest.merge(dest.at(10).Children());
    ASSERT_EQ(dest.size(), 14U);
    const HashMap<int, DeepPtrTree>& left = *dest.at(10).children;
    ASSERT_EQ(left.size(), 91U);
    EXPECT_EQ(left.at(5).name, "kept");
    for (const auto& [tens, key] : firstOfTens) {
      const auto it = dest.find(key);
      ASSERT_TRUE(it != dest.end());
      ASSERT_EQ(it->first, key);
      ASSERT_EQ(it->second.name, Make<std::string>(key));
      ASSERT_FALSE(left.contains(key));
      for (int j = 10 * tens; j < 10 * tens + 10; ++j) {
        ASSERT_EQ(left.contains(j), j != key);
      }
    }
  }
  EXPECT_EQ(DeepPtrTree::NbLive(), nbLive);

  // the copies throw: of an element of the source (nothing changed), of an element of the destination after the
  // source elements left the source (they go back to it), and then of one of them going back (the others are lost)
  const auto checkThrows = [&](auto dest, auto sourceOf) {
    for (int i = 0; i < 4; ++i) {
      dest[i].name = Make<std::string>(i);
    }
    auto& source = sourceOf(dest.at(1));
    for (int j = 0; j < 6; ++j) {
      source[1000 + j].name = Make<std::string>(1000 + j);
    }
    source[2].name = "kept";
    DeepPtrTree::NbCopiesBeforeThrow() = 3;
    EXPECT_THROW(dest.merge(sourceOf(dest.at(1))), CopyException);
    EXPECT_EQ(dest.size(), 4U);
    EXPECT_EQ(sourceOf(dest.at(1)).size(), 7U);
    DeepPtrTree::NbCopiesBeforeThrow() = 6;
    EXPECT_THROW(dest.merge(sourceOf(dest.at(1))), CopyException);
    EXPECT_EQ(dest.size(), 4U);
    EXPECT_EQ(sourceOf(dest.at(1)).size(), 7U);
    for (int j = 0; j < 6; ++j) {
      ASSERT_EQ(sourceOf(dest.at(1)).at(1000 + j).name, Make<std::string>(1000 + j));
    }
    DeepPtrTree::NbCopiesBeforeThrow() = 6;
    DeepPtrTree::NbCopiesBeforeNextThrow() = 2;
    EXPECT_THROW(dest.merge(sourceOf(dest.at(1))), CopyException);
    DeepPtrTree::NbCopiesBeforeThrow() = -1;
    DeepPtrTree::NbCopiesBeforeNextThrow() = -1;
    EXPECT_EQ(dest.size(), 4U);
    EXPECT_EQ(sourceOf(dest.at(1)).size(), 3U);  // the key 2 and two elements given back
    CheckLookups(dest);
    CheckLookups(sourceOf(dest.at(1)));
    dest.merge(sourceOf(dest.at(1)));
    EXPECT_EQ(dest.size(), 6U);
    EXPECT_EQ(sourceOf(dest.at(1)).size(), 1U);
    CheckLookups(dest);
  };
  checkThrows(Map(), children);
  checkThrows(Map(), smallChildren);
  checkThrows(SmallMap(), children);
  checkThrows(SmallMap(), smallChildren);
  EXPECT_EQ(DeepPtrTree::NbLive(), nbLive);
}

// merge moves the elements in the order of the source, also when the destination copies its elements to grow and keys
// distinct in the source are equivalent in the destination (the first one goes). If a copy of an element of the
// destination throws, the elements go back to their positions in the source, or in the same order to its first
// positions when they emptied it.
TEST(HashTableTest, MergeKeepsTheOrderOfTheSource) {
  using Dest = HashMap<int, ThrowingMoveType, SameTensHash, SameTensEqual>;
  using Source = HashMap<int, ThrowingMoveType>;
  const int nbLive = ThrowingMoveType::NbLive();
  // the destination has a full storage of 4 elements (of the tens 0 to 3), the source the keys 10 t + 1 of the tens 4
  // to 23, then other keys of 3 of these tens and of 2 tens of the destination, and 2 holes
  const auto build = [](Dest& dest, Source& src, DenseOrderModel& destModel, DenseOrderModel& srcModel) {
    for (int k : {0, 10, 20, 30}) {
      dest.try_emplace(k, k);
      destModel.Insert(k);
    }
    std::vector<int> keys;
    for (int tens = 4; tens < 24; ++tens) {
      keys.push_back(10 * tens + 1);
    }
    keys.insert(keys.end(), {42, 92, 142, 5, 35, 7777, 8888});
    for (int k : keys) {
      src.try_emplace(k, k);
      srcModel.Insert(k);
    }
    for (int k : {7777, 8888}) {
      src.erase(k);
      srcModel.Erase(k);
    }
  };
  const auto insertInSource = [](Source& src, DenseOrderModel& srcModel) {
    for (int k = 9000; k < 9030; ++k) {
      src.try_emplace(k, k);
      srcModel.Insert(k);
    }
  };
  {
    Dest dest;
    Source src;
    DenseOrderModel destModel;
    DenseOrderModel srcModel;
    build(dest, src, destModel, srcModel);
    dest.merge(src);
    // the first key of each tens absent from the destination, in the order of the source
    std::set<int> tens{0, 1, 2, 3};
    for (int k : srcModel.Order()) {
      if (tens.insert(k / 10).second) {
        destModel.Insert(k);
        srcModel.Erase(k);
      }
    }
    EXPECT_EQ(KeysInOrder(dest), destModel.Order());
    EXPECT_EQ(KeysInOrder(src), srcModel.Order());
    // erased from the source in this order too: its next insertions fill its holes from the last one left
    insertInSource(src, srcModel);
    EXPECT_EQ(KeysInOrder(src), srcModel.Order());
    CheckLookups(dest);
    CheckLookups(src);
  }
  {
    Dest dest;
    Source src;
    DenseOrderModel destModel;
    DenseOrderModel srcModel;
    build(dest, src, destModel, srcModel);
    // the 20 elements to move are copied to the new storage of the destination, then its own elements: the second one
    // throws
    ThrowingMoveType::NbCopiesBeforeThrow() = 21;
    EXPECT_THROW(dest.merge(src), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(KeysInOrder(dest), destModel.Order());
    EXPECT_EQ(KeysInOrder(src), srcModel.Order());
    // back at their positions, and the holes of the source as they were
    insertInSource(src, srcModel);
    EXPECT_EQ(KeysInOrder(src), srcModel.Order());
    CheckLookups(dest);
    CheckLookups(src);
  }
  {
    // all the elements of the source move (their tens are absent from the destination), which empties it: it forgets
    // its holes, and gets its elements back in the same order, at its first positions
    Dest dest;
    Source src;
    DenseOrderModel destModel;
    DenseOrderModel srcModel;
    for (int k : {0, 10, 20, 30}) {
      dest.try_emplace(k, k);
      destModel.Insert(k);
    }
    for (int tens = 4; tens < 24; ++tens) {
      src.try_emplace(10 * tens + 1, 10 * tens + 1);
      src.try_emplace(10 * tens + 2, 10 * tens + 2);
      srcModel.Insert(10 * tens + 1);
    }
    for (int tens = 4; tens < 24; ++tens) {
      src.erase(10 * tens + 2);  // a hole after each element
    }
    ThrowingMoveType::NbCopiesBeforeThrow() = 21;
    EXPECT_THROW(dest.merge(src), CopyException);
    ThrowingMoveType::NbCopiesBeforeThrow() = -1;
    EXPECT_EQ(KeysInOrder(dest), destModel.Order());
    EXPECT_EQ(KeysInOrder(src), srcModel.Order());
    insertInSource(src, srcModel);  // after its elements
    EXPECT_EQ(KeysInOrder(src), srcModel.Order());
    CheckLookups(dest);
    CheckLookups(src);
  }
  {
    // the source has a pre-existing hole before its staying elements and its last element (at _end - 1) is moved: when
    // copying the destination's elements throws, undo puts the last element back at _end instead of into the earlier
    // hole, keeping both the iteration order and the holes of the source
    const auto buildWithLeadingHole = [](Dest& dest, Source& src, DenseOrderModel& destModel,
                                         DenseOrderModel& srcModel) {
      for (int k : {0, 10, 20, 30}) {
        dest.try_emplace(k, k);
        destModel.Insert(k);
      }
      src.try_emplace(999, 999);
      srcModel.Insert(999);
      src.try_emplace(5, 5);  // stays in src (tens 0 already in dest)
      srcModel.Insert(5);
      for (int tens = 4; tens < 14; ++tens) {
        src.try_emplace(10 * tens + 1, 10 * tens + 1);  // moved, including the last one at _end - 1
        srcModel.Insert(10 * tens + 1);
      }
      ASSERT_EQ(src.erase(999), 1U);  // hole at position 0, before the staying element 5
      srcModel.Erase(999);
    };
    {
      Dest dest;
      Source src;
      DenseOrderModel destModel;
      DenseOrderModel srcModel;
      buildWithLeadingHole(dest, src, destModel, srcModel);
      ThrowingMoveType::NbCopiesBeforeThrow() = 11;  // 10 moved elements copied, then the 2nd of dest throws
      EXPECT_THROW(dest.merge(src), CopyException);
      ThrowingMoveType::NbCopiesBeforeThrow() = -1;
      EXPECT_EQ(KeysInOrder(dest), destModel.Order());
      EXPECT_EQ(KeysInOrder(src), srcModel.Order());
      insertInSource(src, srcModel);
      EXPECT_EQ(KeysInOrder(src), srcModel.Order());
      CheckLookups(dest);
      CheckLookups(src);
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(dest));
      EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(src));
    }
    {
      // undo itself throws on the first element given back (the one that moved _end back): the free list of the source
      // is restored, no element leaks, and the source remains valid
      using TreeDest = HashMap<int, DeepPtrTree, SameTensHash, SameTensEqual>;
      using TreeSource = HashMap<int, DeepPtrTree>;
      const int nbTreeLive = DeepPtrTree::NbLive();
      {
        auto dest = std::make_unique<TreeDest>();
        auto src = std::make_unique<TreeSource>();
        for (int k : {0, 10, 20, 30}) {
          (*dest)[k].name = Make<std::string>(k);
        }
        (*src)[999].name = "hole";
        (*src)[5].name = "kept";
        for (int tens = 4; tens < 14; ++tens) {
          (*src)[10 * tens + 1].name = Make<std::string>(10 * tens + 1);
        }
        ASSERT_EQ(src->erase(999), 1U);
        DeepPtrTree::NbCopiesBeforeThrow() = 10;     // 10 moved elements copied, then the 1st of dest throws
        DeepPtrTree::NbCopiesBeforeNextThrow() = 0;  // 1st copy in undo (the element at _end - 1) throws
        EXPECT_THROW(dest->merge(*src), CopyException);
        DeepPtrTree::NbCopiesBeforeThrow() = -1;
        DeepPtrTree::NbCopiesBeforeNextThrow() = -1;
        EXPECT_EQ(dest->size(), 4U);
        EXPECT_EQ(src->size(), 1U);
        EXPECT_TRUE(src->contains(5));
        CheckLookups(*dest);
        CheckLookups(*src);
        EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*dest));
        EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*src));
        // subsequent insertions reuse the restored free list without corruption
        for (int k = 1000; k < 1020; ++k) {
          (*src)[k].name = Make<std::string>(k);
        }
        CheckLookups(*src);
        EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(*src));
      }
      EXPECT_EQ(DeepPtrTree::NbLive(), nbTreeLive);
    }
  }
  EXPECT_EQ(ThrowingMoveType::NbLive(), nbLive);
}

}  // namespace amc
