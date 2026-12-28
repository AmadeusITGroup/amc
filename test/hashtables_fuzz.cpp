// Differential test of the hash tables: an input decodes into a sequence of operations, applied to amc hash tables and
// to models of them (their contents in a std::map, DenseOrderModel for the iteration order of the dense storage),
// which must agree after each operation. In some configurations, the allocations, the constructions, copies, moves and
// assignments of the elements, the hash function or the key equality predicate throw at the call chosen by the input:
// the tables must then keep the exception guarantee documented for the operation (docs/compatibility.md), and leak
// nothing.
//
// Built from this file:
// - hashtables_fuzz_test, a test of CTest, runs pseudo-random inputs, then shorter ones whose operations fail at each
//   of their calls in turn (see SweepInput), or replays the input files given as arguments (see main);
// - hashtables_fuzz, with the CMake option AMC_ENABLE_FUZZING (Clang), a libFuzzer executable searching for failing
//   inputs: 'hashtables_fuzz -max_total_time=600 <corpus directory>'. AMC_FUZZ_TRACE=1 prints the operations.

// std::getenv reads the settings: the CRT of MSVC deprecates it (C4996, an error with the warnings of the CI)
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <algorithm>
#include <amc/hashmap.hpp>
#include <amc/hashset.hpp>
#include <amc/istransparent.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#ifdef AMC_CXX23
#include <ranges>
#endif
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

#include "hashtablemodels.hpp"

namespace amc {
namespace {

bool gTrace = false;

/// The bounds of max_load_factor.
constexpr float kMinMaxLoadFactor = hash_details::TableBase::kMinMaxLoadFactor;
constexpr float kMaxMaxLoadFactor = hash_details::TableBase::kMaxMaxLoadFactor;

/// The table being checked.
const char* gChecked = "";

/// The operation in progress which must not call the hash function nor the key equality predicate (nullptr if none):
/// the keys of the elements may then view released memory, as with the standard containers (see NoCallsIn).
const char* gNoCallsIn = nullptr;

/// Whether gNoCallsIn only forbids the calls of the hash function (see NoCallsIn::kHashOnly).
bool gHashCallsOnly = false;

[[noreturn]] void CheckFailed(const char* expr, int line);

#define AMC_FUZZ_CHECK(cond)        \
  do {                              \
    if (!(cond)) {                  \
      CheckFailed(#cond, __LINE__); \
    }                               \
  } while (false)

// Injected failures

/// Number of instrumented calls (allocations, constructions and assignments of the elements, hashes and key
/// comparisons) which still succeed before one throws InjectedFailure: negative if none throws.
int gCountdown = -1;

struct InjectedFailure {};

void MaybeFail() {
  if (gCountdown >= 0 && gCountdown-- == 0) {
    throw InjectedFailure();
  }
}

/// Live instrumented elements, and blocks of the instrumented allocators: none after each input.
long gNbLiveElements = 0;
long gNbLiveBlocks = 0;

/// Systematic failures (see SweepInput): the operation of index 'op' of the input fails at the call 'countdown',
/// instead of the failures armed by the input.
struct SweepPoint {
  std::size_t op;
  int countdown;
  bool reached = false;  // the input has this operation
  bool fired = false;    // the failure was thrown (the operation has more calls than 'countdown')
};

SweepPoint* gSweep = nullptr;

void CheckFailed(const char* expr, int line) {
  std::fprintf(stderr, "hashtables_fuzz.cpp:%d: check failed: %s (%s)\n", line, expr, gChecked);
  if (gNoCallsIn != nullptr) {
    std::fprintf(stderr, "during %s\n", gNoCallsIn);
  }
  if (gSweep != nullptr) {
    std::fprintf(stderr, "operation %u failing at its call %d (--sweep)\n", static_cast<unsigned>(gSweep->op),
                 gSweep->countdown);
  }
  std::abort();
}

/// Sets gNoCallsIn to 'operation' for its scope if 'forbidden' (and no enclosing operation set it): clear() (see
/// docs/compatibility.md), swap, the moves which take the storage, the destruction, the copies which keep the positions
/// of the elements, the rebuilds of an index from stored hashes. With kHashOnly, the key equality predicate may be
/// called (operator== reusing stored hashes).
class NoCallsIn {
 public:
  static constexpr bool kHashOnly = true;

  explicit NoCallsIn(const char* operation, bool forbidden = true, bool hashOnly = false) noexcept
      : _old(gNoCallsIn), _oldHashOnly(gHashCallsOnly) {
    if (forbidden && _old == nullptr) {
      gNoCallsIn = operation;
      gHashCallsOnly = hashOnly;
    }
  }

  NoCallsIn(const NoCallsIn&) = delete;
  NoCallsIn(NoCallsIn&&) noexcept = delete;
  NoCallsIn& operator=(const NoCallsIn&) = delete;
  NoCallsIn& operator=(NoCallsIn&&) noexcept = delete;

  ~NoCallsIn() {
    gNoCallsIn = _old;
    gHashCallsOnly = _oldHashOnly;
  }

 private:
  const char* _old;
  bool _oldHashOnly;
};

/// Element (key or mapped value) owning its integer on the heap, like a string: copies allocate, moves steal (-1 for a
/// moved from element). Its constructions and assignments call MaybeFail, its moves too unless 'kNothrowMove' (the
/// tables then copy it when they grow). Declared trivially relocatable if 'kRelocatable' (for the flat storage).
template <bool kNothrowMove, bool kRelocatable>
class Instr {
 public:
  using trivially_relocatable = std::bool_constant<kRelocatable>;

  Instr(int i = 0) : _p(New(i)) {}  // implicit: elements are built from integers
  Instr(const Instr& o) : _p(New(o.get())) {}
  Instr(Instr&& o) noexcept(kNothrowMove) : _p(Steal(o)) {}

  Instr& operator=(const Instr& o) {
    MaybeFail();
    if (_p == nullptr) {
      _p = new int(o.get());
    } else {
      *_p = o.get();
    }
    return *this;
  }

  Instr& operator=(Instr&& o) noexcept(kNothrowMove) {
    if constexpr (!kNothrowMove) {
      MaybeFail();
    }
    std::swap(_p, o._p);
    return *this;
  }

  ~Instr() {
    delete _p;
    --gNbLiveElements;
  }

  int get() const { return _p != nullptr ? *_p : -1; }

  friend bool operator==(const Instr& lhs, const Instr& rhs) { return lhs.get() == rhs.get(); }
  friend bool operator!=(const Instr& lhs, const Instr& rhs) { return !(lhs == rhs); }

 private:
  static int* New(int i) {
    MaybeFail();
    int* p = new int(i);
    ++gNbLiveElements;
    return p;
  }

  static int* Steal(Instr& o) noexcept(kNothrowMove) {
    if constexpr (!kNothrowMove) {
      MaybeFail();
    }
    ++gNbLiveElements;
    return std::exchange(o._p, nullptr);
  }

  int* _p;
};

/// Mapped value whose pair with a key is not a standard layout type (data members in two classes): the key is const in
/// the elements, which move with a copy of it, whereas the mapped value moves without exception.
class OtherLayout : public Instr<true, false> {
 public:
  OtherLayout(int i = 0) : Instr<true, false>(i) {}  // implicit: elements are built from integers

  int other = 0;
};

/// The same, which cannot be copied.
class MoveOnlyOtherLayout : public OtherLayout {
 public:
  MoveOnlyOtherLayout(int i = 0) : OtherLayout(i) {}  // implicit: elements are built from integers
  MoveOnlyOtherLayout(const MoveOnlyOtherLayout&) = delete;
  MoveOnlyOtherLayout(MoveOnlyOtherLayout&&) = default;
  MoveOnlyOtherLayout& operator=(const MoveOnlyOtherLayout&) = delete;
  MoveOnlyOtherLayout& operator=(MoveOnlyOtherLayout&&) = default;
  ~MoveOnlyOtherLayout() = default;
};

using MayThrowMove = Instr<false, false>;
using NothrowMove = Instr<true, false>;
using Relocatable = Instr<true, true>;
using RelocatableMayThrowMove = Instr<false, true>;

static_assert(!is_trivially_relocatable<MayThrowMove>::value, "");
static_assert(is_trivially_relocatable<Relocatable>::value, "");

/// Element which can only be moved, and whose moves may throw: the tables can then neither copy it when they grow nor
/// move it without exception, and a failed move empties them (see docs/compatibility.md).
class MoveOnly : public MayThrowMove {
 public:
  MoveOnly(int i = 0) : MayThrowMove(i) {}  // implicit: elements are built from integers
  MoveOnly(const MoveOnly&) = delete;
  MoveOnly(MoveOnly&&) = default;
  MoveOnly& operator=(const MoveOnly&) = delete;
  MoveOnly& operator=(MoveOnly&&) = default;
  ~MoveOnly() = default;
};

static_assert(!std::is_copy_constructible<MoveOnly>::value && !std::is_nothrow_move_constructible<MoveOnly>::value, "");
static_assert(!hash_details::IsPairLayoutCompatible<NothrowMove, OtherLayout>::value, "");
static_assert(hash_details::MovesWithKeyCopy<NothrowMove, OtherLayout>::value, "");
static_assert(hash_details::MovesWithKeyCopy<NothrowMove, MoveOnlyOtherLayout>::value, "");
static_assert(hash_details::MovesWithKeyCopy<MayThrowMove, NothrowMove>::value, "");

/// Key viewing an integer which it does not own (one of a static array), like a std::string_view viewing characters:
/// trivially copyable and of the size of a pointer, so the tables do not store its hash.
class ViewKey {
 public:
  ViewKey(int i = 0) : _p(Target(i)) {}  // implicit: elements are built from integers

  int get() const { return *_p; }

  bool operator==(ViewKey rhs) const { return get() == rhs.get(); }

 private:
  static const int* Target(int i) {
    static constexpr int kNbTargets = 8192;  // more than the keys of the inputs
    static const std::vector<int> kTargets = [] {
      std::vector<int> targets(kNbTargets);
      for (int t = 0; t < kNbTargets; ++t) {
        targets[static_cast<std::size_t>(t)] = t;
      }
      return targets;
    }();
    AMC_FUZZ_CHECK(i >= 0 && i < kNbTargets);
    return kTargets.data() + i;
  }

  const int* _p;
};

static_assert(std::is_trivially_copyable<ViewKey>::value && sizeof(ViewKey) <= 16U, "");

/// Element holding an integer, aligned on 'kAlign' bytes: more than std::max_align_t (see Check).
template <std::size_t kAlign>
struct alignas(kAlign) Aligned {
  Aligned(int i = 0) : v(i) {}  // implicit: elements are built from integers

  friend bool operator==(const Aligned& lhs, const Aligned& rhs) { return lhs.v == rhs.v; }

  int v;
};

const std::string kStringPrefix = "a key or value beyond the small string optimization #";

/// The integer of a key or of a mapped value of the tests (-1 for a default constructed string).
int IntOf(int i) { return i; }
int IntOf(std::uint32_t i) { return static_cast<int>(i); }
int IntOf(std::uint64_t i) { return static_cast<int>(i); }
int IntOf(const std::string& s) { return s.empty() ? -1 : std::stoi(s.substr(kStringPrefix.size())); }
int IntOf(ViewKey k) { return k.get(); }
template <std::size_t kAlign>
int IntOf(const Aligned<kAlign>& a) {
  return a.v;
}
template <bool kNothrowMove, bool kRelocatable>
int IntOf(const Instr<kNothrowMove, kRelocatable>& x) {
  return x.get();
}

template <class T>
T MakeT(int i) {
  if constexpr (std::is_same<T, std::string>::value) {
    return kStringPrefix + std::to_string(i);
  } else {
    return T(i);
  }
}

enum class HashKind {
  kStd,       // std::hash of the integer (the identity with libstdc++), mixed by the tables
  kConstant,  // the same hash for all the keys
  kFew,       // 3 different hashes
  kCrowded,   // used as is (not mixed): the same home group and class of fingerprints, saturating the counters
};

/// Used as is by the tables, without salt (see hash_details::HashUsedAsIs).
struct UsedAsIsHash : hash_details::HashUsedAsIs {};

struct MixedHash {};

/// Transparent hash of the keys of the tests and of their integers, calling MaybeFail if 'kThrows'. Never called while
/// gNoCallsIn is set.
template <HashKind kKind, bool kThrows>
struct FuzzHash : std::conditional<kKind == HashKind::kCrowded, UsedAsIsHash, MixedHash>::type {
  using is_transparent = void;

  template <class K>
  std::uint64_t operator()(const K& k) const noexcept(!kThrows) {
    AMC_FUZZ_CHECK(gNoCallsIn == nullptr);
    if constexpr (kThrows) {
      MaybeFail();
    }
    [[maybe_unused]] const auto i = static_cast<std::uint64_t>(IntOf(k));
    if constexpr (kKind == HashKind::kStd) {
      return std::hash<std::uint64_t>()(i);
    } else if constexpr (kKind == HashKind::kConstant) {
      return 0x9E3779B97F4A7C15ULL;
    } else if constexpr (kKind == HashKind::kFew) {
      return (i % 3U) * 0x9E3779B97F4A7C15ULL;
    } else {
      return (std::uint64_t{1} << 56U) | ((i + 1U) << 8U);
    }
  }
};

/// Transparent key equality of the keys of the tests and of their integers, calling MaybeFail if 'kThrows'. Never
/// called while gNoCallsIn is set, unless for the hash function only.
template <bool kThrows>
struct FuzzEqual {
  using is_transparent = void;

  template <class A, class B>
  bool operator()(const A& lhs, const B& rhs) const noexcept(!kThrows) {
    AMC_FUZZ_CHECK(gNoCallsIn == nullptr || gHashCallsOnly);
    if constexpr (kThrows) {
      MaybeFail();
    }
    return IntOf(lhs) == IntOf(rhs);
  }
};

/// Hash function of the keys of the tests with a seed, a data member: the tables of a run start with seeds of their own
/// (see Fuzzer::MakeHash), so that a key has other hashes in the other tables of the run. Never called while gNoCallsIn
/// is set.
struct SeededHash {
  template <class K>
  std::uint64_t operator()(const K& k) const noexcept {
    AMC_FUZZ_CHECK(gNoCallsIn == nullptr);
    return std::hash<std::uint64_t>()(static_cast<std::uint64_t>(IntOf(k))) + seed * 0x9E3779B97F4A7C15ULL;
  }

  std::uint64_t seed = 0;
};

/// Standard allocator whose allocations call MaybeFail, counting its live blocks.
template <class T>
struct FuzzAllocator {
  using value_type = T;

  FuzzAllocator() = default;
  template <class U>
  FuzzAllocator(const FuzzAllocator<U>&) noexcept {}

  T* allocate(std::size_t n) {
    MaybeFail();
    T* p = std::allocator<T>().allocate(n);
    ++gNbLiveBlocks;
    return p;
  }

  void deallocate(T* p, std::size_t n) noexcept {
    --gNbLiveBlocks;
    std::allocator<T>().deallocate(p, n);
  }

  template <class U>
  bool operator==(const FuzzAllocator<U>&) const noexcept {
    return true;
  }
  template <class U>
  bool operator!=(const FuzzAllocator<U>&) const noexcept {
    return false;
  }
};

/// Basic allocator of an arena (with 'reallocate', see amc::BasicAllocatorWrapper) whose allocations call MaybeFail:
/// allocators of different arenas are unequal, and do not propagate. Each block records its arena, checked when it
/// is reallocated or freed.
class FuzzArena {
 public:
  explicit FuzzArena(int arena = 0) noexcept : _arena(arena) {}

  void* allocate(std::size_t n) {
    MaybeFail();
    char* block = static_cast<char*>(std::malloc(n + kHeaderSize));
    if (block == nullptr) {
      throw std::bad_alloc();
    }
    std::memcpy(block, &_arena, sizeof(_arena));
    ++gNbLiveBlocks;
    return block + kHeaderSize;
  }

  void* reallocate(void* p, std::size_t, std::size_t newSize) {
    if (p == nullptr) {
      return allocate(newSize);
    }
    MaybeFail();
    char* block = static_cast<char*>(std::realloc(blockOf(p), newSize + kHeaderSize));
    if (block == nullptr) {
      throw std::bad_alloc();
    }
    return block + kHeaderSize;
  }

  void deallocate(void* p, std::size_t) noexcept {
    if (p != nullptr) {
      --gNbLiveBlocks;
      std::free(blockOf(p));
    }
  }

  bool operator==(const FuzzArena& o) const noexcept { return _arena == o._arena; }

  int id() const noexcept { return _arena; }

 private:
  static constexpr std::size_t kHeaderSize = alignof(std::max_align_t);

  char* blockOf(void* p) const noexcept {
    char* block = static_cast<char*>(p) - kHeaderSize;
    int arena;
    std::memcpy(&arena, block, sizeof(arena));
    AMC_FUZZ_CHECK(arena == _arena);
    return block;
  }

  int _arena;
};

template <class T>
using FuzzArenaAllocator = BasicAllocatorWrapper<T, FuzzArena>;

/// The arena of each live block of the propagating allocators.
std::map<const void*, int> gBlockArenas;

/// Standard allocator of an arena, whose allocations call MaybeFail, propagated by the copy and move assignments and
/// the swaps: allocators of different arenas are unequal, and a block must be freed by an allocator of its arena.
template <class T>
struct FuzzPropagatingAllocator {
  using value_type = T;
  using propagate_on_container_copy_assignment = std::true_type;
  using propagate_on_container_move_assignment = std::true_type;
  using propagate_on_container_swap = std::true_type;

  explicit FuzzPropagatingAllocator(const FuzzArena& a = FuzzArena()) noexcept : arena(a.id()) {}
  template <class U>
  FuzzPropagatingAllocator(const FuzzPropagatingAllocator<U>& o) noexcept : arena(o.arena) {}

  T* allocate(std::size_t n) {
    MaybeFail();
    T* p = std::allocator<T>().allocate(n);
    gBlockArenas.emplace(p, arena);
    ++gNbLiveBlocks;
    return p;
  }

  void deallocate(T* p, std::size_t n) noexcept {
    const auto it = gBlockArenas.find(p);
    AMC_FUZZ_CHECK(it != gBlockArenas.end() && it->second == arena);
    gBlockArenas.erase(it);
    --gNbLiveBlocks;
    std::allocator<T>().deallocate(p, n);
  }

  template <class U>
  bool operator==(const FuzzPropagatingAllocator<U>& o) const noexcept {
    return arena == o.arena;
  }
  template <class U>
  bool operator!=(const FuzzPropagatingAllocator<U>& o) const noexcept {
    return arena != o.arena;
  }

  int arena;
};

// Properties of the tables

template <class C>
struct TableInfo;

template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N, bool Flat>
struct TableInfo<HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, N, Flat>> {
  static constexpr bool kIsMap = !std::is_void<T>::value;
  static constexpr bool kFlat = Flat;
  static constexpr bool kTransparent = has_is_transparent<Hash>::value && has_is_transparent<KeyEqual>::value;
  /// Whether moving the inline elements may throw (they are then copied): a few operations of a SmallHashMap or
  /// SmallHashSet may then empty it (see docs/compatibility.md).
  static constexpr bool kInlineMovesMayThrow = N > 0 && !hash_details::InlineMovesNothrow<Key, T, N>::value;
  /// Whether the elements move with a copy of their key, a failed move leaving the table as it was.
  static constexpr bool kMovesWithKeyCopy = hash_details::MovesWithKeyCopy<Key, T>::value;
};

template <class C>
constexpr bool kIsMap = TableInfo<C>::kIsMap;
template <class C>
constexpr bool kFlat = TableInfo<C>::kFlat;
template <class C>
constexpr bool kTransparent = TableInfo<C>::kTransparent;

/// Whether the elements of a 'C' can neither be copied nor moved without exception (see MoveOnly): a failed move may
/// then empty the table, and the operations which may move them only give the basic guarantee.
template <class C>
constexpr bool kMovesMayEmpty =
    !std::is_copy_constructible<typename C::value_type>::value &&
    !std::is_nothrow_move_constructible<typename C::value_type>::value && !TableInfo<C>::kMovesWithKeyCopy;

template <class C>
typename C::size_type SizeOf(int n) {
  return static_cast<typename C::size_type>(n);
}

/// 'x' as a const lvalue, or as an rvalue if it cannot be copied (see MoveOnly): the insertions of a copy then insert a
/// moved element.
template <class T>
decltype(auto) CopiedOrMoved(T& x) {
  if constexpr (std::is_copy_constructible<T>::value) {
    return std::as_const(x);
  } else {
    return std::move(x);
  }
}

template <class C>
typename C::value_type MakeElement(int k, [[maybe_unused]] int v) {
  using K = typename C::key_type;
  if constexpr (kIsMap<C>) {
    return typename C::value_type(MakeT<K>(k), MakeT<typename C::mapped_type>(v));
  } else {
    return MakeT<K>(k);
  }
}

template <class C>
int KeyOf(const typename C::value_type& e) {
  if constexpr (kIsMap<C>) {
    return IntOf(e.first);
  } else {
    return IntOf(e);
  }
}

template <class C>
int ValueOf([[maybe_unused]] const typename C::value_type& e) {
  if constexpr (kIsMap<C>) {
    return IntOf(e.second);
  } else {
    return 0;
  }
}

/// The mapped value of the elements built by operator[] (0 for a set).
template <class C>
int DefaultValue() {
  if constexpr (kIsMap<C>) {
    return IntOf(typename C::mapped_type());
  } else {
    return 0;
  }
}

template <class C>
std::vector<int> KeysInOrder(const C& t) {
  std::vector<int> keys;
  for (const auto& e : t) {
    keys.push_back(KeyOf<C>(e));
  }
  return keys;
}

/// A hash table and its model.
template <class C>
struct Tracked {
  Tracked(const typename C::hasher& hash, const typename C::allocator_type& alloc) : t(MakeTable(hash, alloc)) {}

  /// A table with the hash function 'hash' if it is a SeededHash (the default one otherwise).
  static C MakeTable([[maybe_unused]] const typename C::hasher& hash, const typename C::allocator_type& alloc) {
    if constexpr (std::is_same<typename C::hasher, SeededHash>::value) {
      return C(0, hash, typename C::key_equal(), alloc);
    } else {
      return C(alloc);
    }
  }

  bool has(int k) const { return m.count(k) != 0; }

  /// Insertion of the absent key 'k' (with the mapped value 'v' for a map).
  void insert(int k, int v) {
    m.emplace(k, kIsMap<C> ? v : 0);
    order.Insert(k);
  }

  void erase(int k) {
    m.erase(k);
    order.Erase(k);
  }

  void clear() {
    m.clear();
    order.Clear();
    orderKnown = true;
  }

  /// The model of the iteration order after a compaction (the positions of the elements are in their order).
  void compactOrder() {
    if (orderKnown) {
      order.Compact();
    } else {
      order.Clear();
      for (int k : KeysInOrder(t)) {
        order.Insert(k);
      }
      orderKnown = true;
    }
  }

  /// The model of the iteration order of a copy of this table, which leaves out its holes if they are more than half
  /// of its positions.
  DenseOrderModel copiedOrder() const {
    DenseOrderModel copy = order;
    if (t.bucket_count() != 0 && 2U * order.Size() < order.NbPositions()) {
      copy.Compact();
    }
    return copy;
  }

  /// Whether a copy of this table may call its hash function (see docs/compatibility.md): the copy of a HashMap or
  /// HashSet whose holes are more than half of its positions leaves them out, and indexes its elements again unless
  /// their hashes are stored or they then fit inline. True if the positions are unknown.
  bool copyMayHash() const {
    if constexpr (kFlat<C> || hash_details::TestAccess::StoresHashes<C>()) {
      return false;
    } else {
      return !orderKnown ||
             (t.bucket_count() != 0 && 2U * order.Size() < order.NbPositions() && t.size() > C::kInlineCapacity);
    }
  }

  /// Whether rehash, reserve, shrink_to_fit and max_load_factor call neither the hash function nor the key equality
  /// predicate: a HashMap or HashSet stores the hashes of its elements (once they leave the inline storage) so that its
  /// index grows without hashing them again (see docs/hashtables.md).
  bool rebuildsFromStoredHashes() const {
    if constexpr (!kFlat<C> && hash_details::TestAccess::StoresHashes<C>()) {
      return t.bucket_count() != 0 || t.empty();
    } else {
      return false;
    }
  }

  C t;
  std::map<int, int> m;   // the elements: key -> mapped value (0 for a set)
  DenseOrderModel order;  // dense storage: the positions of the elements and the holes, if 'orderKnown'
  bool orderKnown = true;
};

/// The table of 'x' agrees with its model.
template <class C>
void Check(const Tracked<C>& x, int maxKey) {
  using K = typename C::key_type;
  const C& t = x.t;
  AMC_FUZZ_CHECK(t.size() == x.m.size());
  AMC_FUZZ_CHECK(t.empty() == x.m.empty());
  AMC_FUZZ_CHECK((t.begin() == t.end()) == t.empty());
  std::vector<int> keys;
  keys.reserve(x.m.size());
  for (const auto& e : t) {
    AMC_FUZZ_CHECK(reinterpret_cast<std::uintptr_t>(std::addressof(e)) % alignof(typename C::value_type) == 0U);
    const int k = KeyOf<C>(e);
    const auto it = x.m.find(k);
    AMC_FUZZ_CHECK(it != x.m.end());
    AMC_FUZZ_CHECK(ValueOf<C>(e) == it->second);
    keys.push_back(k);
  }
  AMC_FUZZ_CHECK(keys.size() == x.m.size());
  std::vector<int> sorted = keys;
  std::sort(sorted.begin(), sorted.end());
  AMC_FUZZ_CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
  for (const auto& kv : x.m) {
    const K key = MakeT<K>(kv.first);
    const auto it = t.find(key);
    AMC_FUZZ_CHECK(it != t.end() && KeyOf<C>(*it) == kv.first);
    AMC_FUZZ_CHECK(t.contains(key) && t.count(key) == 1U);
  }
  const K absent = MakeT<K>(maxKey + 1);  // never inserted
  AMC_FUZZ_CHECK(t.find(absent) == t.end() && !t.contains(absent) && t.count(absent) == 0U);
  if constexpr (!kFlat<C>) {
    if (x.orderKnown) {
      AMC_FUZZ_CHECK(keys == x.order.Order());
    }
  }
  const float mlf = t.max_load_factor();
  AMC_FUZZ_CHECK(mlf >= kMinMaxLoadFactor && mlf <= kMaxMaxLoadFactor);
  if (t.bucket_count() == 0) {
    AMC_FUZZ_CHECK(t.size() <= C::kInlineCapacity);
    AMC_FUZZ_CHECK(t.load_factor() == 0.0F);
  } else {
    AMC_FUZZ_CHECK(static_cast<double>(t.size()) <= static_cast<double>(mlf) * static_cast<double>(t.bucket_count()));
  }
  AMC_FUZZ_CHECK(t.size() <= t.max_size());
#ifdef AMC_NONSTD_FEATURES
  AMC_FUZZ_CHECK(t.capacity() >= t.size());
#endif
  AMC_FUZZ_CHECK(hash_details::TestAccess::AnnotationsMatch(t));
  AMC_FUZZ_CHECK(hash_details::TestAccess::CountersMatch(t));
  AMC_FUZZ_CHECK(hash_details::TestAccess::EmptyIsReset(t));
}

/// The keys of 'before' still in the table of 'x' keep their relative order (an operation never reorders the elements
/// which stay).
template <class C>
void CheckRelativeOrder(const std::vector<int>& before, const Tracked<C>& x, int maxKey) {
  std::vector<int> kept;
  std::vector<bool> wasThere(static_cast<std::size_t>(maxKey) + 1U);
  for (int k : before) {
    wasThere[static_cast<std::size_t>(k)] = true;
    if (x.has(k)) {
      kept.push_back(k);
    }
  }
  std::vector<int> after;
  for (int k : KeysInOrder(x.t)) {
    if (wasThere[static_cast<std::size_t>(k)]) {
      after.push_back(k);
    }
  }
  AMC_FUZZ_CHECK(after == kept);
}

/// The number of buckets of a table and the addresses of its elements, which an operation failing with the strong
/// guarantee leaves unchanged (it invalidates no iterator either).
template <class C>
struct Layout {
  explicit Layout(const C& t) : nbBuckets(t.bucket_count()) {
    for (const auto& e : t) {
      addresses.push_back(std::addressof(e));
    }
  }

  bool operator==(const Layout& o) const { return nbBuckets == o.nbBuckets && addresses == o.addresses; }

  typename C::size_type nbBuckets;
  std::vector<const typename C::value_type*> addresses;
};

/// A configuration: the type of the tables, and of a sibling table, with the same element and allocator types, for
/// the merges. With 'kUnequalAllocators', the second table of the type uses another arena.
template <class TableT, class SiblingT, bool kUnequalAllocatorsT = false>
struct Config {
  using Table = TableT;
  using Sibling = SiblingT;
  static constexpr bool kUnequalAllocators = kUnequalAllocatorsT;
};

/// The input of a run: integers read from its bytes, 0 once all are read.
class Input {
 public:
  Input(const std::uint8_t* data, std::size_t size) noexcept : _data(data), _size(size) {}

  bool empty() const noexcept { return _pos >= _size; }

  unsigned byte() noexcept { return _pos < _size ? _data[_pos++] : 0U; }

  /// In [lo, hi], with hi - lo < 65536.
  int range(int lo, int hi) noexcept {
    const auto span = static_cast<unsigned>(hi - lo) + 1U;
    unsigned v = byte();
    if (span > 256U) {
      v |= byte() << 8U;
    }
    return lo + static_cast<int>(v % span);
  }

  bool coin() noexcept { return (byte() & 1U) != 0; }

 private:
  const std::uint8_t* _data;
  std::size_t _size;
  std::size_t _pos = 0;
};

enum class Op : unsigned {
  kInsert,
  kInsert1,
  kInsert2,
  kInsert3,
  kInsert4,
  kInsert5,
  kErase,
  kErase1,
  kErase2,
  kEraseIterator,
  kEraseRange,
  kEraseIf,
  kLookup,
  kLookup1,
  kExtract,
  kInsertNode,
  kClear,
  kRehash,
  kReserve,
  kShrinkToFit,
  kMaxLoadFactor,
  kCopy,
  kCopyAssign,
  kMove,
  kMoveAssign,
  kMoveWithAllocator,
  kSwap,
  kMerge,
  kInsertRange,
  kInsertTable,
  kInitializerList,
  kConstruct,
  kEquality,
  kOther,
  kOther1,
  kCount
};

const char* const kOpNames[]{
    "insert",      "insert",      "insert",   "insert",     "insert",        "insert",      "erase",
    "erase",       "erase",       "eraseIt",  "eraseRange", "eraseIf",       "lookup",      "lookup",
    "extract",     "insertNode",  "clear",    "rehash",     "reserve",       "shrinkToFit", "maxLoadFactor",
    "copy",        "copyAssign",  "move",     "moveAssign", "moveWithAlloc", "swap",        "merge",
    "insertRange", "insertTable", "initList", "construct",  "equality",      "other",       "other",
};

static_assert(sizeof(kOpNames) / sizeof(kOpNames[0]) == static_cast<std::size_t>(Op::kCount), "");

/// Bytes from which an input arms a failure for its next operation (see Fuzzer::attempt).
constexpr unsigned kArmBytes = 240;

/// Applies the operations of an input to two tables of the type of configuration Cfg ('_a' and '_b'), and to a table
/// of its sibling type ('_s'), and checks them against their models.
template <class Cfg>
class Fuzzer {
  using C = typename Cfg::Table;
  using S = typename Cfg::Sibling;
  using K = typename C::key_type;
  using V = typename C::value_type;
  using Alloc = typename C::allocator_type;
  using Node = typename C::node_type;

  /// Whether the move assignments and the swaps take the allocator of the other table (see FuzzPropagatingAllocator).
  static constexpr bool kMovePropagates = std::allocator_traits<Alloc>::propagate_on_container_move_assignment::value;
  static constexpr bool kSwapPropagates = std::allocator_traits<Alloc>::propagate_on_container_swap::value;

  /// Whether the elements can be copied: otherwise (see MoveOnly) the tables are neither copied nor given copies of
  /// elements (initializer lists, iterators of the other tables), and the insertions of a copy move their argument.
  static constexpr bool kCopies = std::is_copy_constructible<V>::value;

  static_assert(std::is_same<Alloc, typename S::allocator_type>::value, "the sibling merges with the table");

  /// An extracted node, with the key and mapped value of its element.
  struct NodeRecord {
    Node nh;
    int k;
    int v;
  };

 public:
  explicit Fuzzer(Input& in)
      : _in(in),
        // within max_size() at the lowest maximum load factor, for the size type of 16 bits
        _maxKey(std::min(MaxKeyOf(in.byte()), sizeof(typename C::size_type) < 4U ? 1023 : 4095)),
        _a(MakeHash<C>(1), MakeAlloc(0)),
        _b(MakeHash<C>(2), MakeAlloc(Cfg::kUnequalAllocators ? 1 : 0)),
        _s(MakeHash<S>(3), MakeAlloc(Cfg::kUnequalAllocators && in.coin() ? 1 : 0)) {}

  Fuzzer(const Fuzzer&) = delete;
  Fuzzer(Fuzzer&&) noexcept = delete;
  Fuzzer& operator=(const Fuzzer&) = delete;
  Fuzzer& operator=(Fuzzer&&) noexcept = delete;

  ~Fuzzer() { gNoCallsIn = "the destruction of the tables and nodes"; }  // reset by RunInput, after the members

  void run() {
    std::size_t opIndex = 0;
    while (!_in.empty()) {
      const unsigned b = _in.byte();
      if (b >= kArmBytes) {
        // small countdowns fail the first calls of an operation, large ones the calls of the operations on many
        // elements (copies, growth)
        const int countdown = static_cast<int>(b - kArmBytes);
        _armed = countdown < 12 ? countdown : _in.range(0, 400);
        if (gSweep != nullptr) {
          _armed = -1;
        }
        continue;
      }
      if (gSweep != nullptr && opIndex == gSweep->op) {
        gSweep->reached = true;
        _armed = gSweep->countdown;
      }
      const auto op = static_cast<Op>(b % static_cast<unsigned>(Op::kCount));
      if (gTrace) {
        std::fprintf(stderr, "%s (armed %d), sizes %u %u %u\n", kOpNames[static_cast<unsigned>(op)], _armed,
                     static_cast<unsigned>(_a.t.size()), static_cast<unsigned>(_b.t.size()),
                     static_cast<unsigned>(_s.t.size()));
      }
      const std::vector<int> before = !kFlat<C> && !_a.orderKnown ? KeysInOrder(_a.t) : std::vector<int>();
      _failed = false;
      const bool inPlace = step(op);
      _armed = -1;
      if (gSweep != nullptr && opIndex == gSweep->op) {
        gSweep->fired = _failed;
      }
      ++opIndex;
      // all the operations on small tables, the others less often (the checks walk the elements and the capacity)
      if (_failed || ++_nbSteps % 16U == 0 || CheckedSize(_a.t) + CheckedSize(_b.t) + CheckedSize(_s.t) <= 1024U) {
        checkAll();
      }
      if (inPlace && !kFlat<C> && !_a.orderKnown) {
        CheckRelativeOrder(before, _a, _maxKey);
      }
    }
    checkAll();
  }

 private:
  /// Largest key of a run: tables of a few elements (in and out of the inline storage of the small tables) up to a
  /// few thousand ones.
  static int MaxKeyOf(unsigned b) {
    static constexpr int kMaxKeys[]{3, 15, 63, 255, 255, 1023, 4095, 15};
    return kMaxKeys[b % 8U];
  }

  /// The hash function of the table 'which' of the run: a seed of its own for a SeededHash.
  template <class X>
  static typename X::hasher MakeHash([[maybe_unused]] int which) {
    typename X::hasher hash{};
    if constexpr (std::is_same<typename X::hasher, SeededHash>::value) {
      hash.seed = static_cast<std::uint64_t>(which);
    }
    return hash;
  }

  static Alloc MakeAlloc(int arena) {
    if constexpr (std::is_constructible<Alloc, const FuzzArena&>::value) {
      return Alloc(FuzzArena(arena));
    } else {
      static_cast<void>(arena);
      return Alloc();
    }
  }

  int key() { return _in.range(0, _maxKey); }
  int value() { return _in.range(0, 999); }

  /// A key of 'x' if it has some (half of the time), otherwise any key.
  template <class X>
  int presentKey(const Tracked<X>& x) {
    if (x.m.empty() || _in.coin()) {
      return key();
    }
    return std::next(x.m.begin(), _in.range(0, static_cast<int>(x.m.size()) - 1))->first;
  }

  template <class X>
  typename X::const_iterator hint(const X& t) {
    const int choice = _in.range(0, 3);
    if (choice == 0 || t.empty()) {
      return t.cend();
    }
    if (choice == 1) {
      return t.cbegin();
    }
    return std::next(t.cbegin(), _in.range(0, static_cast<int>(t.size()) - 1));
  }

  /// Calls 'f', with the failure armed by the input for this operation if any. Returns false if the injected failure
  /// was thrown (out of 'f').
  template <class F>
  bool attempt(F&& f) {
    const int countdown = std::exchange(_armed, -1);
    if (countdown < 0) {
      f();
      return true;
    }
    gCountdown = countdown;
    try {
      f();
    } catch (const InjectedFailure&) {
      gCountdown = -1;
      _failed = true;
      if (gTrace) {
        std::fprintf(stderr, "  failed\n");
      }
      return false;
    }
    gCountdown = -1;
    return true;
  }

  /// The layout of 't' if the next operation is armed (it is checked if the operation fails).
  template <class X>
  std::optional<Layout<X>> armedLayout(const X& t) const {
    return _armed >= 0 ? std::optional<Layout<X>>(Layout<X>(t)) : std::nullopt;
  }

  /// After a failed operation of strong guarantee, which neither rebuilt the index nor moved the elements.
  template <class X>
  static void CheckUnchanged(const std::optional<Layout<X>>& layout, const X& t) {
    AMC_FUZZ_CHECK(layout.has_value() && Layout<X>(t) == *layout);
  }

  /// After a failed operation on 'x': whether the failed move of an element which can neither be copied nor moved
  /// without exception emptied it (see docs/compatibility.md and MoveOnly), the model then following.
  template <class X>
  static bool EmptiedByFailedMove(Tracked<X>& x) {
    if constexpr (kMovesMayEmpty<X>) {
      if (x.t.empty() && !x.m.empty()) {
        x.clear();
        return true;
      }
    }
    return false;
  }

  /// After a failed operation of strong guarantee which may move the elements of 'x' (growth): unchanged. Unless its
  /// elements can neither be copied nor moved without exception (the operation then only gives the basic guarantee):
  /// the same elements, maybe moved elsewhere, or none if a failed move emptied it.
  template <class X>
  static void CheckUnchangedOrEmptied([[maybe_unused]] const std::optional<Layout<X>>& layout, Tracked<X>& x) {
    if constexpr (kMovesMayEmpty<X>) {
      EmptiedByFailedMove(x);
    } else {
      CheckUnchanged(layout, x.t);
    }
  }

  /// The mapped value of an element (of a table or a node) which can neither be copied nor moved without exception,
  /// expected 'v' and found 'actual', after a failed operation moving it: unchanged, or moved from (-1), the operation
  /// having built the new element aside (from its moved mapped value) before failing to put it in place.
  static int MappedAfterFailedMove(int v, int actual) {
    AMC_FUZZ_CHECK(actual == v || actual == -1);
    return actual;
  }

  /// No failure for the rest of the operation (once its result leaves the table: moves of node handles...).
  static void Disarm() { gCountdown = -1; }

  /// The elements and the buckets of 't': Check walks both (see TestAccess::AnnotationsMatch and CountersMatch).
  template <class X>
  static std::size_t CheckedSize(const X& t) {
    return static_cast<std::size_t>(t.size()) + static_cast<std::size_t>(t.bucket_count());
  }

  void checkAll() {
    gChecked = "table a";
    Check(_a, _maxKey);
    gChecked = "table b";
    Check(_b, _maxKey);
    gChecked = "sibling table";
    Check(_s, _maxKey);
    gChecked = "nodes";
    for (const NodeRecord& rec : _nodes) {
      AMC_FUZZ_CHECK(!rec.nh.empty());
      if constexpr (kIsMap<C>) {
        AMC_FUZZ_CHECK(IntOf(rec.nh.key()) == rec.k && IntOf(rec.nh.mapped()) == rec.v);
      } else {
        AMC_FUZZ_CHECK(IntOf(rec.nh.value()) == rec.k);
      }
    }
    gChecked = "";
  }

  /// Returns whether the operation changed '_a' in place (the elements which stay keep their order), rather than
  /// replacing its elements.
  bool step(Op op) {
    switch (op) {
      case Op::kInsert:
      case Op::kInsert1:
      case Op::kInsert2:
      case Op::kInsert3:
      case Op::kInsert4:
      case Op::kInsert5:
        insertOne(_a);
        return true;
      case Op::kErase:
      case Op::kErase1:
      case Op::kErase2:
        eraseKey(_a);
        return true;
      case Op::kEraseIterator:
        eraseIterator(_a);
        return true;
      case Op::kEraseRange:
        eraseRange(_a);
        return true;
      case Op::kEraseIf:
        eraseIf(_a);
        return true;
      case Op::kLookup:
      case Op::kLookup1:
        lookup(_a);
        return true;
      case Op::kExtract:
        extract();
        return true;
      case Op::kInsertNode:
        insertNode();
        return true;
      case Op::kClear:
        if (_in.range(0, 3) == 0) {
          {
            const NoCallsIn noCallsIn("clear()");
            _a.t.clear();
          }
          _a.clear();
        }
        return false;
      case Op::kRehash:
        rehash(_a);
        return true;
      case Op::kReserve:
        reserve(_a);
        return true;
      case Op::kShrinkToFit:
        shrinkToFit(_a);
        return true;
      case Op::kMaxLoadFactor:
        maxLoadFactor(_a);
        return true;
      case Op::kCopy:
        if constexpr (kCopies) {
          copy();
        }
        return true;
      case Op::kCopyAssign:
        if constexpr (kCopies) {
          copyAssign();
        }
        return false;
      case Op::kMove:
        move();
        return true;
      case Op::kMoveAssign:
        moveAssign();
        return false;
      case Op::kMoveWithAllocator:
        moveWithAllocator();
        return false;
      case Op::kSwap:
        swapTables();
        return false;
      case Op::kMerge:
        return merge();
      case Op::kInsertRange:
        insertRange(_a);
        return true;
      case Op::kInsertTable:
        if constexpr (kCopies) {
          insertTable();
        }
        return true;
      case Op::kInitializerList:
        if constexpr (kCopies) {
          return initializerList();
        } else {
          return true;
        }
      case Op::kConstruct:
        construct();
        return false;
      case Op::kEquality:
        equality();
        return true;
      case Op::kOther:
      case Op::kOther1:
        other();
        return true;
      case Op::kCount:
        break;
    }
    return true;
  }

  /// One of the insertions of a single element (no effect if an exception is thrown).
  template <class X>
  void insertOne(Tracked<X>& x) {
    using XK = typename X::key_type;
    const int k = key();
    // Used by the maps only (older GCC warns for sets despite the discarded if constexpr branch)
    [[maybe_unused]] const int v = value();
    const unsigned variant = _in.byte();
    const bool absent = !x.has(k);
    const auto size = x.t.size();
    const auto h = hint(x.t);
    XK keyArg = MakeT<XK>(k);
    typename X::iterator it;
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    if constexpr (kIsMap<X>) {
      using M = typename X::mapped_type;
      typename X::value_type element = MakeElement<X>(k, v);
      M mapped = MakeT<M>(v);
      std::pair<XK, M> pair(MakeT<XK>(k), MakeT<M>(v));
      bool assigns = false;    // the mapped value of a present key becomes 'v'
      bool defaulted = false;  // inserted with a default mapped value
      const unsigned which = variant % 21U;
      const bool ok = attempt([&] {
        switch (which) {
          case 0:
            it = x.t.insert(CopiedOrMoved(element)).first;
            break;
          case 1:
            it = x.t.insert(std::move(element)).first;
            break;
          case 2:
            it = x.t.insert(h, CopiedOrMoved(element));
            break;
          case 3:
            it = x.t.insert(h, std::move(element));
            break;
          case 4:
            it = x.t.insert(std::move(pair)).first;
            break;
          case 5:
            it = x.t.emplace(std::move(keyArg), std::move(mapped)).first;
            break;
          case 6:
            it = x.t.emplace(std::as_const(keyArg), CopiedOrMoved(mapped)).first;
            break;
          case 7:
            // built aside, then moved into the table
            it = x.t.emplace(std::piecewise_construct, std::forward_as_tuple(std::move(keyArg)),
                             std::forward_as_tuple(std::move(mapped)))
                     .first;
            break;
          case 8:
            it = x.t.emplace(std::move(element)).first;
            break;
          case 9:
            it = x.t.emplace_hint(h, std::move(keyArg), std::move(mapped));
            break;
          case 10:
            it = x.t.try_emplace(std::as_const(keyArg), std::move(mapped)).first;
            break;
          case 11:
            it = x.t.try_emplace(std::move(keyArg), CopiedOrMoved(mapped)).first;
            break;
          case 12:
            it = x.t.try_emplace(h, std::as_const(keyArg), std::move(mapped));
            break;
          case 13:
            assigns = true;
            it = x.t.insert_or_assign(std::as_const(keyArg), std::move(mapped)).first;
            break;
          case 14:
            assigns = true;
            it = x.t.insert_or_assign(std::move(keyArg), CopiedOrMoved(mapped)).first;
            break;
          case 15:
            assigns = true;
            it = x.t.insert_or_assign(h, std::move(keyArg), std::move(mapped));
            break;
          case 16:
            defaulted = true;
            static_cast<void>(x.t[std::as_const(keyArg)]);
            Disarm();
            it = x.t.find(keyArg);
            break;
          case 17: {
            assigns = true;
            M& ref = x.t[std::move(keyArg)];
            Disarm();
            ref = std::move(mapped);
            it = x.t.find(MakeT<XK>(k));
            break;
          }
          case 18:
#ifdef AMC_NONSTD_FEATURES
          {
            const auto hash = [&] {
              const int countdown = std::exchange(gCountdown, -1);
              const auto hashed = x.t.hash_function()(keyArg);
              gCountdown = countdown;
              return hashed;
            }();
            it = x.t.try_emplace_hashed(hash, std::as_const(keyArg), std::move(mapped)).first;
            break;
          }
#endif
          case 19:
            if constexpr (std::is_constructible<typename X::value_type, int, int>::value) {
              // built aside from the integers
              it = x.t.emplace(k, v).first;
            } else {
              it = x.t.insert(CopiedOrMoved(element)).first;
            }
            break;
          default:
            if constexpr (kTransparent<X>) {
              // heterogeneous insertions (C++26): the key is built from the integer only if it is absent
              switch (variant / 21U % 4U) {
                case 0:
                  it = x.t.try_emplace(k, std::move(mapped)).first;
                  break;
                case 1:
                  assigns = true;
                  it = x.t.insert_or_assign(k, std::move(mapped)).first;
                  break;
                case 2:
                  defaulted = true;
                  static_cast<void>(x.t[k]);
                  Disarm();
                  it = x.t.find(k);
                  break;
                default:
                  it = x.t.try_emplace(h, k, std::move(mapped));
                  break;
              }
            } else {
              it = x.t.insert(CopiedOrMoved(element)).first;
            }
            break;
        }
      });
      if (!ok) {
        CheckUnchangedOrEmptied(layout, x);
        return;
      }
      if (absent) {
        x.insert(k, defaulted ? DefaultValue<X>() : v);
      } else if (assigns) {
        x.m[k] = v;
      }
    } else {
      const unsigned which = variant % 8U;
      const bool ok = attempt([&] {
        switch (which) {
          case 0:
            it = x.t.insert(std::as_const(keyArg)).first;
            break;
          case 1:
            it = x.t.insert(std::move(keyArg)).first;
            break;
          case 2:
            it = x.t.insert(h, std::as_const(keyArg));
            break;
          case 3:
            it = x.t.insert(h, std::move(keyArg));
            break;
          case 4:
            it = x.t.emplace(std::move(keyArg)).first;
            break;
          case 5:
            it = x.t.emplace_hint(h, std::as_const(keyArg));
            break;
          case 6:
            if constexpr (std::is_constructible<XK, int>::value) {
              // built aside from the integer
              it = x.t.emplace(k).first;
            } else {
              it = x.t.insert(std::as_const(keyArg)).first;
            }
            break;
          default:
            if constexpr (kTransparent<X>) {
              // heterogeneous insertions (C++26)
              it = _in.coin() ? x.t.insert(k).first : x.t.insert(h, k);
            } else {
              it = x.t.insert(std::move(keyArg)).first;
            }
            break;
        }
      });
      if (!ok) {
        CheckUnchangedOrEmptied(layout, x);
        return;
      }
      if (absent) {
        x.insert(k, 0);
      }
    }
    AMC_FUZZ_CHECK(x.t.size() == size + (absent ? 1U : 0U));
    AMC_FUZZ_CHECK(it != x.t.end() && KeyOf<X>(*it) == k && ValueOf<X>(*it) == x.m.at(k));
  }

  /// Lookups of a key, present or not (nothing changes, also if an exception is thrown).
  template <class X>
  void lookup(Tracked<X>& x) {
    using XK = typename X::key_type;
    const int k = presentKey(x);
    const unsigned variant = _in.byte() % 8U;
    const bool viaConst = _in.coin();
    const XK keyArg = MakeT<XK>(k);
    const bool present = x.has(k);
    const auto checkFound = [&](auto found) {
      AMC_FUZZ_CHECK((found != x.t.end()) == present);
      if (present) {
        AMC_FUZZ_CHECK(KeyOf<X>(*found) == k && ValueOf<X>(*found) == x.m.at(k));
      }
    };
#ifdef AMC_NONSTD_FEATURES
    const auto hash = x.t.hash_function()(keyArg);  // computed by the caller, without injected failures
#endif
    attempt([&] {
      const X& ct = x.t;
      switch (variant) {
        case 0:
          checkFound(x.t.find(keyArg));
          break;
        case 1:
          checkFound(ct.find(keyArg));
          break;
        case 2:
          AMC_FUZZ_CHECK(ct.count(keyArg) == (present ? 1U : 0U));
          break;
        case 3:
          AMC_FUZZ_CHECK(ct.contains(keyArg) == present);
          break;
        case 4: {
          const auto range = x.t.equal_range(keyArg);
          AMC_FUZZ_CHECK(std::distance(range.first, range.second) == (present ? 1 : 0));
          checkFound(range.first);
          break;
        }
        case 5:
          if constexpr (kIsMap<X>) {
            try {
              const int found = IntOf(viaConst ? ct.at(keyArg) : x.t.at(keyArg));
              AMC_FUZZ_CHECK(present && found == x.m.at(k));
            } catch (const std::out_of_range&) {
              AMC_FUZZ_CHECK(!present);
            }
          } else {
            checkFound(ct.find(keyArg));
          }
          break;
#ifdef AMC_NONSTD_FEATURES
        case 6:
          // lookups with the hash computed by the caller, after prefetches (no effect)
          x.t.prefetch(keyArg);
          x.t.prefetch_slot(keyArg);
          ct.prefetch_hashed(hash);
          ct.prefetch_slot_hashed(hash);
          checkFound(viaConst ? ct.find_hashed(hash, keyArg) : x.t.find_hashed(hash, keyArg));
          AMC_FUZZ_CHECK(ct.contains_hashed(hash, keyArg) == present);
          break;
#endif
        default:
          if constexpr (kTransparent<X>) {
            // heterogeneous lookups
            checkFound(ct.find(k));
            AMC_FUZZ_CHECK(ct.contains(k) == present && ct.count(k) == (present ? 1U : 0U));
            const auto range = ct.equal_range(k);
            AMC_FUZZ_CHECK(std::distance(range.first, range.second) == (present ? 1 : 0));
            if constexpr (kIsMap<X>) {
              try {
                const int found = IntOf(x.t.at(k));
                AMC_FUZZ_CHECK(present && found == x.m.at(k));
              } catch (const std::out_of_range&) {
                AMC_FUZZ_CHECK(!present);
              }
            }
          } else {
            checkFound(ct.find(keyArg));
          }
          break;
      }
    });
  }

  /// Erasure of a key, present or not (no effect if an exception is thrown).
  template <class X>
  void eraseKey(Tracked<X>& x) {
    using XK = typename X::key_type;
    const int k = presentKey(x);
    const bool present = x.has(k);
    const XK keyArg = MakeT<XK>(k);
    const bool heterogeneous = kTransparent<X> && _in.coin();
#ifdef AMC_NONSTD_FEATURES
    const bool hashed = !heterogeneous && _in.coin();
    const auto hash = x.t.hash_function()(keyArg);  // computed by the caller, without injected failures
#endif
    std::size_t n = 0;
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    const bool ok = attempt([&] {
      if constexpr (kTransparent<X>) {
        if (heterogeneous) {
          n = x.t.erase(k);
          return;
        }
      }
#ifdef AMC_NONSTD_FEATURES
      if (hashed) {
        n = x.t.erase_hashed(hash, keyArg);
        return;
      }
#endif
      n = x.t.erase(keyArg);
    });
    if (ok) {
      AMC_FUZZ_CHECK(n == (present ? 1U : 0U));
      x.erase(k);
    } else {
      CheckUnchanged(layout, x.t);
    }
  }

  /// erase(it) returns the iterator to the next element (no effect if an exception is thrown).
  template <class X>
  void eraseIterator(Tracked<X>& x) {
    if (x.t.empty()) {
      return;
    }
    const std::vector<int> keys = KeysInOrder(x.t);
    const int pos = _in.range(0, static_cast<int>(keys.size()) - 1);
    const bool mutableIterator = _in.coin();
    typename X::iterator next;
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    const bool ok = attempt([&] {
      if constexpr (kIsMap<X>) {
        if (mutableIterator) {
          next = x.t.erase(std::next(x.t.begin(), pos));
          return;
        }
      }
      next = x.t.erase(std::next(x.t.cbegin(), pos));
    });
    if (ok) {
      const std::size_t nextPos = static_cast<std::size_t>(pos) + 1U;
      AMC_FUZZ_CHECK(nextPos == keys.size() ? next == x.t.end()
                                            : next != x.t.end() && KeyOf<X>(*next) == keys[nextPos]);
      x.erase(keys[static_cast<std::size_t>(pos)]);
    } else {
      CheckUnchanged(layout, x.t);
    }
  }

  /// Erasure of the elements of 'keys' from 'x', in this order, until one throws: the ones before are erased, the
  /// other ones kept.
  template <class X>
  static void ErasedPrefix(Tracked<X>& x, const std::vector<int>& keys) {
    using XK = typename X::key_type;
    std::size_t i = 0;
    for (; i < keys.size() && !x.t.contains(MakeT<XK>(keys[i])); ++i) {
      x.erase(keys[i]);
    }
    for (; i < keys.size(); ++i) {
      AMC_FUZZ_CHECK(x.t.contains(MakeT<XK>(keys[i])));
    }
  }

  /// Up to 8 elements, or up to 40 (enough positions for the look-ahead of the dense storage, see eraseDenseRange).
  template <class X>
  void eraseRange(Tracked<X>& x) {
    const std::vector<int> keys = KeysInOrder(x.t);
    const int size = static_cast<int>(keys.size());
    const int first = _in.range(0, size);
    const int last = std::min(size, first + _in.range(0, _in.range(0, 3) == 0 ? 40 : 8));
    const std::vector<int> erased(keys.begin() + first, keys.begin() + last);
    typename X::iterator next;
    const bool ok = attempt([&] {
      const NoCallsIn noCallsIn("erase(begin(), end())", first == 0 && last == size);
      next = x.t.erase(std::next(x.t.cbegin(), first), std::next(x.t.cbegin(), last));
    });
    if (ok) {
      AMC_FUZZ_CHECK(last == size ? next == x.t.end() : next != x.t.end() && KeyOf<X>(*next) == keys[last]);
      for (int k : erased) {
        x.erase(k);
      }
    } else {
      ErasedPrefix(x, erased);
    }
  }

  /// The elements are visited in the order of the iteration: if an erasure throws, the elements already found are
  /// erased, the other ones kept.
  template <class X>
  void eraseIf(Tracked<X>& x) {
    const int modulo = _in.range(1, 4);
    const int remainder = _in.range(0, modulo - 1);
    std::vector<int> erased;
    for (int k : KeysInOrder(x.t)) {
      if (k % modulo == remainder) {
        erased.push_back(k);
      }
    }
    typename X::size_type n = 0;
    const bool ok = attempt(
        [&] { n = erase_if(x.t, [&](const typename X::value_type& e) { return KeyOf<X>(e) % modulo == remainder; }); });
    if (ok) {
      AMC_FUZZ_CHECK(static_cast<std::size_t>(n) == erased.size());
      for (int k : erased) {
        x.erase(k);
      }
    } else {
      ErasedPrefix(x, erased);
    }
  }

  /// extract leaves the table unchanged if an exception is thrown.
  void extract() {
    if (_nodes.size() >= 8U) {
      return;
    }
    const int k = presentKey(_a);
    const bool present = _a.has(k);
    const K keyArg = MakeT<K>(k);
    const unsigned variant = _in.byte() % 3U;
    Node nh;
    const std::optional<Layout<C>> layout = armedLayout(_a.t);
    const bool ok = attempt([&] {
      if (variant == 0 && present) {
        const auto it = _a.t.find(keyArg);
        Node extracted = _a.t.extract(it);
        Disarm();
        nh = std::move(extracted);
        return;
      }
      if constexpr (kTransparent<C>) {
        if (variant == 1) {
          Node extracted = _a.t.extract(k);
          Disarm();
          nh = std::move(extracted);
          return;
        }
      }
      Node extracted = _a.t.extract(keyArg);
      Disarm();
      nh = std::move(extracted);
    });
    if (!ok) {
      CheckUnchanged(layout, _a.t);
      return;
    }
    AMC_FUZZ_CHECK(nh.empty() == !present);
    if (present) {
      _nodes.push_back(NodeRecord{std::move(nh), k, _a.m.at(k)});
      _a.erase(k);
    }
  }

  /// Insertion of an extracted node, maybe with another key or mapped value: if an exception is thrown, the table and
  /// the node are unchanged.
  void insertNode() {
    if (_nodes.empty()) {
      return;
    }
    NodeRecord& rec = _nodes.back();
    if (!(rec.nh.get_allocator() == _a.t.get_allocator())) {
      _nodes.pop_back();  // a node goes into a table of an equal allocator
      return;
    }
    if (_in.coin()) {
      rec.k = key();
      if constexpr (kIsMap<C>) {
        rec.nh.key() = MakeT<K>(rec.k);
        if (_in.coin()) {
          rec.v = value();
          rec.nh.mapped() = MakeT<typename C::mapped_type>(rec.v);
        }
      } else {
        rec.nh.value() = MakeT<K>(rec.k);
      }
    }
    const bool absent = !_a.has(rec.k);
    const bool withHint = _in.coin();
    const auto h = hint(_a.t);
    const auto size = _a.t.size();
    typename C::iterator it;
    bool inserted = false;
    const std::optional<Layout<C>> layout = armedLayout(_a.t);
    const bool ok = attempt([&] {
      if (withHint) {
        it = _a.t.insert(h, std::move(rec.nh));
        inserted = rec.nh.empty();
      } else {
        auto ret = _a.t.insert(std::move(rec.nh));
        Disarm();
        it = ret.position;
        inserted = ret.inserted;
        if (!inserted) {
          AMC_FUZZ_CHECK(!ret.node.empty() && rec.nh.empty());
          rec.nh = std::move(ret.node);
        } else {
          AMC_FUZZ_CHECK(ret.node.empty());
        }
      }
    });
    if (!ok) {
      CheckUnchangedOrEmptied(layout, _a);
      if constexpr (kIsMap<C> && kMovesMayEmpty<C>) {
        AMC_FUZZ_CHECK(!rec.nh.empty());
        rec.v = MappedAfterFailedMove(rec.v, IntOf(rec.nh.mapped()));
      }
      return;  // checkAll checks the node
    }
    AMC_FUZZ_CHECK(inserted == absent);
    AMC_FUZZ_CHECK(_a.t.size() == size + (absent ? 1U : 0U));
    AMC_FUZZ_CHECK(it != _a.t.end() && KeyOf<C>(*it) == rec.k);
    if (inserted) {
      _a.insert(rec.k, rec.v);
      _nodes.pop_back();
    }
  }

  template <class X>
  void rehash(Tracked<X>& x) {
    const int count = _in.coin() ? 0 : _in.range(0, 4 * (_maxKey + 1));
    // rehash(0) moves the elements of a small table back inline, and frees the memory of an empty table
    const bool compacts =
        count == 0 && X::kInlineCapacity > 0 && x.t.bucket_count() != 0 && x.t.size() <= X::kInlineCapacity;
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    const bool fromStoredHashes = x.rebuildsFromStoredHashes();
    if (!attempt([&] {
          const NoCallsIn noCallsIn("rehash with stored hashes", fromStoredHashes);
          x.t.rehash(SizeOf<X>(count));
        })) {
      CheckUnchangedOrEmptied(layout, x);
    } else {
      if (compacts) {
        x.compactOrder();
      }
      AMC_FUZZ_CHECK(x.t.bucket_count() >= static_cast<std::size_t>(count));
      if (count == 0 && x.t.size() <= X::kInlineCapacity) {
        AMC_FUZZ_CHECK(x.t.bucket_count() == 0);
      }
    }
  }

  /// No insertion grows the table until it holds 'count' elements (the index never shrinks). Beyond max_size(), it
  /// throws std::overflow_error.
  template <class X>
  void reserve(Tracked<X>& x) {
    const int count = _in.range(0, 2 * (_maxKey + 1));
    const auto nbBuckets = x.t.bucket_count();
    if (static_cast<std::size_t>(count) > static_cast<std::size_t>(x.t.max_size())) {
      bool thrown = false;
      try {
        x.t.reserve(SizeOf<X>(count));
      } catch (const std::overflow_error&) {
        thrown = true;
      }
      AMC_FUZZ_CHECK(thrown);
      return;
    }
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    const bool fromStoredHashes = x.rebuildsFromStoredHashes();
    if (!attempt([&] {
          const NoCallsIn noCallsIn("reserve with stored hashes", fromStoredHashes);
          x.t.reserve(SizeOf<X>(count));
        })) {
      CheckUnchangedOrEmptied(layout, x);
    } else {
      AMC_FUZZ_CHECK(x.t.bucket_count() >= nbBuckets);
      if (x.t.bucket_count() == 0) {
        AMC_FUZZ_CHECK(static_cast<std::size_t>(count) <= X::kInlineCapacity);
      } else {
        AMC_FUZZ_CHECK(static_cast<double>(x.t.max_load_factor()) * static_cast<double>(x.t.bucket_count()) >=
                       static_cast<double>(count));
      }
#ifdef AMC_NONSTD_FEATURES
      AMC_FUZZ_CHECK(x.t.capacity() >= static_cast<std::size_t>(count));
#endif
    }
  }

  template <class X>
  void shrinkToFit([[maybe_unused]] Tracked<X>& x) {
#ifdef AMC_NONSTD_FEATURES
    const bool compacts = x.t.bucket_count() != 0;
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    const bool fromStoredHashes = x.rebuildsFromStoredHashes();
    if (!attempt([&] {
          const NoCallsIn noCallsIn("shrink_to_fit with stored hashes", fromStoredHashes);
          x.t.shrink_to_fit();
        })) {
      CheckUnchangedOrEmptied(layout, x);
    } else {
      if (compacts) {
        x.compactOrder();
      }
      if (x.t.size() <= X::kInlineCapacity) {
        AMC_FUZZ_CHECK(x.t.bucket_count() == 0);
      }
    }
#endif
  }

  template <class X>
  void maxLoadFactor(Tracked<X>& x) {
    static constexpr float kLoadFactors[]{0.01F, 0.0625F, 0.25F, 0.5F, 0.75F, 0.8125F, 0.9F, 0.9375F, 1.0F, 2.0F};
    const float ml = kLoadFactors[_in.range(0, 9)];
    const float before = x.t.max_load_factor();
    const std::optional<Layout<X>> layout = armedLayout(x.t);
    const bool fromStoredHashes = x.rebuildsFromStoredHashes();
    if (attempt([&] {
          const NoCallsIn noCallsIn("max_load_factor with stored hashes", fromStoredHashes);
          x.t.max_load_factor(ml);
        })) {
      // clamped, then rounded down to 1/65536
      const float clamped = std::min(std::max(ml, kMinMaxLoadFactor), kMaxMaxLoadFactor);
      AMC_FUZZ_CHECK(x.t.max_load_factor() ==
                     static_cast<float>(static_cast<std::uint16_t>(clamped * 65536.0F)) / 65536.0F);
    } else {
      AMC_FUZZ_CHECK(x.t.max_load_factor() == before);
      CheckUnchangedOrEmptied(layout, x);
    }
  }

  /// _a = C(_a), or a copy with an allocator: nothing changes if the copy throws.
  void copy() {
    const DenseOrderModel order = _a.copiedOrder();
    const bool withAllocator = _in.coin();
    const bool keepsPositions = !_a.copyMayHash();
    std::optional<C> copied;
    if (!attempt([&] {
          const NoCallsIn noCallsIn("a copy keeping the positions", keepsPositions);
          if (withAllocator) {
            copied.emplace(std::as_const(_a.t), _a.t.get_allocator());
          } else {
            copied.emplace(std::as_const(_a.t));
          }
        })) {
      return;
    }
    AMC_FUZZ_CHECK(*copied == _a.t);
    {
      const NoCallsIn noCallsIn("the move assignment of a copy", copied->get_allocator() == _a.t.get_allocator());
      _a.t = std::move(*copied);
    }
    _a.order = order;
  }

  /// If an exception is thrown, the destination is unchanged, or empty if the second copy of its inline elements
  /// threw.
  void copyAssign() {
    const bool toB = _in.coin();
    Tracked<C>& dst = toB ? _b : _a;
    Tracked<C>& src = toB ? _a : _b;
    const DenseOrderModel order = src.copiedOrder();
    if (_in.range(0, 7) == 0) {
      const C& same = dst.t;
      attempt([&] {
        const NoCallsIn noCallsIn("a self-assignment");
        dst.t = same;  // no effect
      });
      return;
    }
    const bool keepsPositions = !src.copyMayHash();
    if (attempt([&] {
          const NoCallsIn noCallsIn("a copy assignment keeping the positions", keepsPositions);
          dst.t = std::as_const(src.t);
        })) {
      dst.m = src.m;
      dst.order = order;
      dst.orderKnown = src.orderKnown;
    } else if (dst.t.empty() && !dst.m.empty()) {
      AMC_FUZZ_CHECK(TableInfo<C>::kInlineMovesMayThrow);
      dst.clear();
    }
  }

  /// The elements of _a move to a new table, which then moves back to _a: if the move construction throws, _a is
  /// unchanged (its inline elements are copied).
  void move() {
    std::optional<C> moved;
    if (!attempt([&] {
          const NoCallsIn noCallsIn("the move construction");
          moved.emplace(std::move(_a.t));
        })) {
      return;
    }
    AMC_FUZZ_CHECK(_a.t.empty() && moved->size() == _a.m.size());  // NOLINT(bugprone-use-after-move)
    const NoCallsIn noCallsIn("the move assignment");
    _a.t = std::move(*moved);
  }

  /// The source is left empty. Between unequal allocators which do not propagate, the elements are moved one by one,
  /// like a copy. If an exception is thrown, both tables are unchanged, or both empty (second copy of inline elements
  /// whose move may throw).
  void moveAssign() {
    const bool toB = _in.coin();
    Tracked<C>& dst = toB ? _b : _a;
    Tracked<C>& src = toB ? _a : _b;
    const bool takesStorage = kMovePropagates || dst.t.get_allocator() == src.t.get_allocator();
    const DenseOrderModel order = takesStorage ? src.order : src.copiedOrder();
    const bool noCalls = takesStorage || !src.copyMayHash();
    if (attempt([&] {
          const NoCallsIn noCallsIn("the move assignment", noCalls);
          dst.t = std::move(src.t);
        })) {
      AMC_FUZZ_CHECK(src.t.empty());  // NOLINT(bugprone-use-after-move)
      dst.m = src.m;
      dst.order = order;
      dst.orderKnown = src.orderKnown;
      src.clear();
      return;
    }
    const bool dstEmptied = dst.t.empty() && !dst.m.empty();
    const bool srcEmptied = src.t.empty() && !src.m.empty();
    if (dstEmptied || srcEmptied) {
      AMC_FUZZ_CHECK(TableInfo<C>::kInlineMovesMayThrow);
      AMC_FUZZ_CHECK(dst.t.empty() && src.t.empty());
      dst.clear();
      src.clear();
    }
  }

  /// C(std::move(_a), allocator of _b), then moved to _b: _a is left empty. If the construction throws, _a is
  /// unchanged.
  void moveWithAllocator() {
    const bool equalAllocators = _a.t.get_allocator() == _b.t.get_allocator();
    const DenseOrderModel order = equalAllocators ? _a.order : _a.copiedOrder();
    const bool noCalls = equalAllocators || !_a.copyMayHash();
    std::optional<C> moved;
    if (!attempt([&] {
          const NoCallsIn noCallsIn("the move construction with an allocator", noCalls);
          moved.emplace(std::move(_a.t), _b.t.get_allocator());
        })) {
      return;
    }
    AMC_FUZZ_CHECK(_a.t.empty());  // NOLINT(bugprone-use-after-move)
    {
      const NoCallsIn noCallsIn("the move assignment");
      _b.t = std::move(*moved);
    }
    _b.m = _a.m;
    _b.order = order;
    _b.orderKnown = _a.orderKnown;
    _a.clear();
  }

  /// If moving inline elements throws, both tables are emptied.
  void swapTables() {
    if constexpr (!kSwapPropagates) {
      if (!(_a.t.get_allocator() == _b.t.get_allocator())) {
        return;  // undefined behavior for unequal allocators which do not propagate
      }
    }
    const bool member = _in.coin();
    if (attempt([&] {
          const NoCallsIn noCallsIn("swap");
          if (member) {
            _a.t.swap(_b.t);
          } else {
            swap(_a.t, _b.t);
          }
        })) {
      std::swap(_a.m, _b.m);
      std::swap(_a.order, _b.order);
      std::swap(_a.orderKnown, _b.orderKnown);
      return;
    }
    if (!_a.m.empty() || !_b.m.empty()) {
      AMC_FUZZ_CHECK(TableInfo<C>::kInlineMovesMayThrow);
    }
    AMC_FUZZ_CHECK(_a.t.empty() && _b.t.empty());
    _a.clear();
    _b.clear();
  }

  /// Moves the elements of 'src' whose keys are absent from 'dst', in the order of 'src': if an exception is thrown,
  /// the elements already moved are in 'dst' (unless a failed move emptied it), the other ones in 'src'. From a copy of
  /// 'src' if 'fromTemporary' and its elements can be copied.
  template <class D, class Src>
  void mergeInto(Tracked<D>& dst, Tracked<Src>& src, [[maybe_unused]] bool fromTemporary) {
    using SrcK = typename Src::key_type;
    std::vector<int> moved;
    for (int k : KeysInOrder(src.t)) {
      if (!dst.has(k)) {
        moved.push_back(k);
      }
    }
    if constexpr (std::is_copy_constructible<typename Src::value_type>::value) {
      if (fromTemporary) {
        // from a copy of 'src', which is unchanged
        std::optional<Src> copied;
        {
          const NoCallsIn noCallsIn("a copy keeping the positions", !src.copyMayHash());
          copied.emplace(std::as_const(src.t));
        }
        if (attempt([&] { dst.t.merge(std::move(*copied)); })) {
          for (int k : moved) {
            dst.insert(k, src.m.at(k));
          }
          return;
        }
        std::size_t i = 0;
        for (; i < moved.size() && dst.t.contains(MakeT<SrcK>(moved[i])); ++i) {
          dst.insert(moved[i], src.m.at(moved[i]));
        }
        for (; i < moved.size(); ++i) {
          AMC_FUZZ_CHECK(!dst.t.contains(MakeT<SrcK>(moved[i])));
        }
        return;
      }
    }
    if (attempt([&] { dst.t.merge(src.t); })) {
      for (int k : moved) {
        dst.insert(k, src.m.at(k));
        src.erase(k);
      }
      return;
    }
    std::size_t i = 0;
    for (; i < moved.size() && !src.t.contains(MakeT<SrcK>(moved[i])); ++i) {
      dst.insert(moved[i], src.m.at(moved[i]));
      src.erase(moved[i]);
    }
    if constexpr (kIsMap<Src> && kMovesMayEmpty<Src>) {
      if (i < moved.size()) {
        // the element whose move failed
        const auto it = src.t.find(MakeT<SrcK>(moved[i]));
        AMC_FUZZ_CHECK(it != src.t.end());
        int& v = src.m.at(moved[i]);
        v = MappedAfterFailedMove(v, ValueOf<Src>(*it));
      }
    }
    for (; i < moved.size(); ++i) {
      AMC_FUZZ_CHECK(src.t.contains(MakeT<SrcK>(moved[i])));
    }
    EmptiedByFailedMove(dst);
    // the source may have forgotten its holes, if it was emptied before its elements came back
    src.orderKnown = false;
  }

  /// Returns whether _a is only changed in place.
  bool merge() {
    switch (_in.range(0, 4)) {
      case 0:
        mergeInto(_a, _b, false);
        return true;
      case 1:
        mergeInto(_b, _a, false);
        return true;
      case 2:
        mergeInto(_a, _b, true);
        return true;
      case 3:
        mergeInto(_a, _s, false);
        return true;
      default:
        mergeInto(_s, _a, false);
        return true;
    }
  }

  /// The elements of 'range' (key and mapped value) whose keys are absent from 'x', first occurrence of each key.
  template <class X>
  static std::vector<std::pair<int, int>> NewElements(const Tracked<X>& x,
                                                      const std::vector<std::pair<int, int>>& range) {
    std::vector<std::pair<int, int>> news;
    std::set<int> seen;
    for (const auto& kv : range) {
      if (!x.has(kv.first) && seen.insert(kv.first).second) {
        news.push_back(kv);
      }
    }
    return news;
  }

  /// The elements inserted before an exception stay: a prefix of 'news'.
  template <class X>
  static void InsertedPrefix(Tracked<X>& x, const std::vector<std::pair<int, int>>& news) {
    using XK = typename X::key_type;
    std::size_t i = 0;
    for (; i < news.size() && x.t.contains(MakeT<XK>(news[i].first)); ++i) {
      x.insert(news[i].first, news[i].second);
    }
    for (; i < news.size(); ++i) {
      AMC_FUZZ_CHECK(!x.t.contains(MakeT<XK>(news[i].first)));
    }
  }

  /// Up to 40 elements, or up to 1 000 (more than kEstimatedRange: the number of distinct keys is estimated).
  std::vector<std::pair<int, int>> randomRange() {
    const int maxLength = _in.range(0, 3) == 0 ? 1000 : 40;
    std::vector<std::pair<int, int>> range(static_cast<std::size_t>(_in.range(0, maxLength)));
    for (auto& kv : range) {
      kv.first = key();
      kv.second = value();
    }
    return range;
  }

  template <class X>
  static std::vector<typename X::value_type> ElementsOf(const std::vector<std::pair<int, int>>& range) {
    std::vector<typename X::value_type> elements;
    elements.reserve(range.size());
    for (const auto& kv : range) {
      elements.push_back(MakeElement<X>(kv.first, kv.second));
    }
    return elements;
  }

  /// insert(first, last) or insert_range: if an exception is thrown, the elements inserted before it stay (unless a
  /// failed move emptied the table). Elements which cannot be copied are moved from a vector.
  template <class X>
  void insertRange(Tracked<X>& x) {
    using XV = typename X::value_type;
    const std::vector<std::pair<int, int>> range = randomRange();
    const std::vector<std::pair<int, int>> news = NewElements(x, range);
    std::vector<XV> elements = ElementsOf<X>(range);
    [[maybe_unused]] const unsigned variant = _in.byte() % 6U;
    bool ok = false;
    if constexpr (!std::is_copy_constructible<XV>::value) {
      ok = attempt(
          [&] { x.t.insert(std::make_move_iterator(elements.begin()), std::make_move_iterator(elements.end())); });
    } else {
      const std::list<XV> list(elements.begin(), elements.end());
      std::size_t pos = 0;
      ok = attempt([&] {
        switch (variant) {
          case 0:
            x.t.insert(elements.cbegin(), elements.cend());  // random access: reserves room
            break;
          case 1:
            x.t.insert(list.begin(), list.end());
            break;
          case 2:
            x.t.insert(SinglePassIterator<XV>(elements, pos), SinglePassIterator<XV>());
            break;
#ifdef AMC_CXX23
          case 3:
            x.t.insert_range(std::as_const(elements));
            break;
          case 4:
            x.t.insert_range(list);
            break;
          default:
            // not sized
            x.t.insert_range(std::as_const(elements) | std::views::filter([](const XV&) { return true; }));
            break;
#else
          default:
            x.t.insert(elements.cbegin(), elements.cend());
            break;
#endif
        }
      });
    }
    if (ok) {
      for (const auto& kv : news) {
        x.insert(kv.first, kv.second);
      }
    } else if (!EmptiedByFailedMove(x)) {
      InsertedPrefix(x, news);
    }
  }

  /// The keys and mapped values of the elements of the positions [from, to) of the iteration of 'x'.
  template <class X>
  static std::vector<std::pair<int, int>> ElementsAt(const Tracked<X>& x, int from, int to) {
    std::vector<std::pair<int, int>> elements;
    auto it = std::next(x.t.cbegin(), from);
    for (int i = from; i < to; ++i, ++it) {
      elements.emplace_back(KeyOf<X>(*it), ValueOf<X>(*it));
    }
    return elements;
  }

  /// insert(first, last) or insert_range of the iterators of another table, the whole iteration or a part of it, from
  /// iterators or const ones: if an exception is thrown, the elements inserted before it stay. The iterators of a
  /// FlatHashMap or FlatHashSet make the table reserve room for their elements first (see
  /// HashTable::reserveForFlatRange): a table and its copy (copyAssign, merge into an empty table) share their salt,
  /// and the elements of the source come in the order of their home groups (see HashTable::_salt).
  template <class X, class Src>
  void insertFromTable(Tracked<X>& dst, Tracked<Src>& src) {
    const int size = static_cast<int>(src.t.size());
    const int from = _in.coin() ? 0 : _in.range(0, size);
    const int to = _in.coin() ? size : _in.range(from, size);
    const std::vector<std::pair<int, int>> news = NewElements(dst, ElementsAt(src, from, to));
    const unsigned variant = _in.byte() % 3U;
    const typename Src::const_iterator first = std::next(src.t.cbegin(), from);
    const typename Src::const_iterator last = std::next(src.t.cbegin(), to);
    const typename Src::iterator mutableFirst = std::next(src.t.begin(), from);
    const typename Src::iterator mutableLast = std::next(src.t.begin(), to);
    const bool ok = attempt([&] {
      switch (variant) {
        case 0:
          dst.t.insert(first, last);
          break;
        case 1:
          dst.t.insert(mutableFirst, mutableLast);
          break;
        default:
#ifdef AMC_CXX23
          dst.t.insert_range(std::ranges::subrange(first, last));
#else
          dst.t.insert(first, last);
#endif
          break;
      }
    });
    if (ok) {
      for (const auto& kv : news) {
        dst.insert(kv.first, kv.second);
      }
    } else {
      InsertedPrefix(dst, news);
    }
  }

  /// An insertion from the iterators of another table of the fuzzer, between the tables of the same type (half of the
  /// time) or with the sibling.
  void insertTable() {
    switch (_in.range(0, 7)) {
      case 0:
      case 1:
        insertFromTable(_a, _b);
        break;
      case 2:
      case 3:
        insertFromTable(_b, _a);
        break;
      case 4:
        insertFromTable(_a, _s);
        break;
      case 5:
        insertFromTable(_s, _a);
        break;
      case 6:
        insertFromTable(_b, _s);
        break;
      default:
        insertFromTable(_s, _b);
        break;
    }
  }

  /// insert of an initializer list (the elements inserted before an exception stay), or assignment of one (as for
  /// copyAssign, _a is unchanged after an exception, or empty if the second copy of its inline elements threw). Returns
  /// whether _a is only changed in place.
  bool initializerList() {
    const std::vector<std::pair<int, int>> range = {{key(), value()}, {key(), value()}, {key(), value()}};
    const std::initializer_list<V> list = {MakeElement<C>(range[0].first, range[0].second),
                                           MakeElement<C>(range[1].first, range[1].second),
                                           MakeElement<C>(range[2].first, range[2].second)};
    if (_in.coin()) {
      const std::vector<std::pair<int, int>> news = NewElements(_a, range);
      if (attempt([&] { _a.t.insert(list); })) {
        for (const auto& kv : news) {
          _a.insert(kv.first, kv.second);
        }
      } else {
        InsertedPrefix(_a, news);
      }
      return true;
    }
    const auto nbBuckets = _a.t.bucket_count();
    if (attempt([&] { _a.t = list; })) {
      AMC_FUZZ_CHECK(_a.t.bucket_count() >= nbBuckets);
      _a.clear();
      for (const auto& kv : NewElements(_a, range)) {
        _a.insert(kv.first, kv.second);
      }
    } else if (_a.t.empty() && !_a.m.empty()) {
      AMC_FUZZ_CHECK(TableInfo<C>::kInlineMovesMayThrow);
      _a.clear();
    }
    return false;
  }

  /// _a = C(first, last...): nothing changes if the construction throws. Elements which cannot be copied are moved from
  /// a vector.
  void construct() {
    const std::vector<std::pair<int, int>> range = randomRange();
    std::vector<V> elements = ElementsOf<C>(range);
    const int nbBuckets = _in.coin() ? 0 : _in.range(1, 4 * (_maxKey + 1));
    [[maybe_unused]] const unsigned variant = _in.byte() % 3U;
    std::optional<C> built;
    if (!attempt([&] {
          if constexpr (!kCopies) {
            built.emplace(std::make_move_iterator(elements.begin()), std::make_move_iterator(elements.end()),
                          SizeOf<C>(nbBuckets));
          } else {
            switch (variant) {
              case 0:
                built.emplace(elements.cbegin(), elements.cend(), SizeOf<C>(nbBuckets));
                break;
              case 1: {
                std::size_t pos = 0;
                built.emplace(SinglePassIterator<V>(elements, pos), SinglePassIterator<V>(), SizeOf<C>(nbBuckets));
                break;
              }
              default:
#if defined(AMC_CXX23) && defined(__cpp_lib_ranges_to_container)
                built.emplace(std::from_range, std::as_const(elements), SizeOf<C>(nbBuckets));
#else
                built.emplace(elements.cbegin(), elements.cend(), SizeOf<C>(nbBuckets));
#endif
                break;
            }
          }
        })) {
      return;
    }
    if (nbBuckets != 0) {
      AMC_FUZZ_CHECK(built->bucket_count() >= static_cast<std::size_t>(nbBuckets));
    }
    _a.t = std::move(*built);
    _a.clear();
    for (const auto& kv : NewElements(_a, range)) {
      _a.insert(kv.first, kv.second);
    }
  }

  /// A HashMap or HashSet whose hashes are stored does not hash the keys again when it compares them with a table of
  /// the same stateless hash function and salt, both indexed (see docs/hashtables.md).
  void equality() {
    bool reusesHashes = false;
    if constexpr (!kFlat<C> && hash_details::TestAccess::StoresHashes<C>() &&
                  std::is_empty<typename C::hasher>::value) {
      reusesHashes = _a.t.bucket_count() != 0 && _b.t.bucket_count() != 0 &&
                     hash_details::TestAccess::SaltOf(_a.t) == hash_details::TestAccess::SaltOf(_b.t);
    }
    const unsigned variant = _in.byte();
    if ((variant & 2U) != 0) {
      equalityWithRebuilt();
      return;
    }
    bool equal = false;
    if (attempt([&] {
          const NoCallsIn noCallsIn("operator== reusing the stored hashes", reusesHashes, NoCallsIn::kHashOnly);
          equal = (variant & 1U) != 0 ? _a.t == _b.t : !(_a.t != _b.t);
        })) {
      AMC_FUZZ_CHECK(equal == (_a.m == _b.m));
    }
  }

  /// _a and a table of the same elements, inserted in the order of their keys, with a salt of its own (and a seed of
  /// its own for a SeededHash): _a and _b seldom have the same size, without which operator== looks up nothing. Then
  /// with a key or a mapped value of the other table changed.
  void equalityWithRebuilt() {
    C rebuilt = Tracked<C>::MakeTable(MakeHash<C>(4), MakeAlloc(0));
    for (const auto& kv : _a.m) {
      if constexpr (kCopies) {
        rebuilt.insert(*std::as_const(_a.t).find(MakeT<K>(kv.first)));
      } else {
        rebuilt.insert(MakeElement<C>(kv.first, kv.second));
      }
    }
    bool equal = false;
    if (!attempt([&] { equal = _a.t == rebuilt && rebuilt == _a.t; })) {
      return;
    }
    AMC_FUZZ_CHECK(equal);
    if (_a.m.empty()) {
      return;
    }
    const auto changed = std::next(_a.m.begin(), _in.range(0, static_cast<int>(_a.m.size()) - 1));
    const bool changesKey = !kIsMap<C> || _in.coin();
    AMC_FUZZ_CHECK(rebuilt.erase(MakeT<K>(changed->first)) == 1U);
    rebuilt.insert(MakeElement<C>(changesKey ? _maxKey + 1 : changed->first, changed->second + 1));
    AMC_FUZZ_CHECK(rebuilt.size() == _a.t.size());
    AMC_FUZZ_CHECK(_a.t != rebuilt && rebuilt != _a.t);
  }

  /// An insertion, erasure or lookup in _b or in the sibling, without failure.
  void other() {
    _armed = -1;
    switch (_in.range(0, 5)) {
      case 0:
        insertOne(_b);
        break;
      case 1:
        eraseKey(_b);
        break;
      case 2:
        insertOne(_s);
        break;
      case 3:
        eraseKey(_s);
        break;
      case 4:
        insertRange(_s);
        break;
      default:
        lookup(_s);
        break;
    }
  }

  Input& _in;
  const int _maxKey;
  int _armed = -1;       // countdown of the failure of the next operation, if not negative
  bool _failed = false;  // whether the current operation threw an injected failure
  unsigned _nbSteps = 0;
  Tracked<C> _a;
  Tracked<C> _b;
  Tracked<S> _s;
  std::vector<NodeRecord> _nodes;
};

template <class T>
using SetAlloc = FuzzAllocator<T>;
template <class K, class T>
using MapAlloc = FuzzAllocator<std::pair<const K, T>>;
template <class K, class T>
using MapArena = FuzzArenaAllocator<std::pair<const K, T>>;
template <class K, class T>
using MapPropagating = FuzzPropagatingAllocator<std::pair<const K, T>>;

using ThrowingHash = FuzzHash<HashKind::kStd, true>;
using ThrowingEqual = FuzzEqual<true>;
using CrowdedHash = FuzzHash<HashKind::kCrowded, false>;
using FewHash = FuzzHash<HashKind::kFew, false>;
using ConstantHash = FuzzHash<HashKind::kConstant, false>;
using NothrowEqual = FuzzEqual<false>;
using StdHash = FuzzHash<HashKind::kStd, false>;

/// Hash function with a data member (an arena it would read).
struct StatefulHash : StdHash {
  int arena = 0;
};

using Configs = std::tuple<
    // the three storages, maps and sets
    Config<HashMap<uint32_t, uint32_t>, FlatHashMap<uint32_t, uint32_t>>,
    Config<FlatHashMap<uint32_t, uint32_t>, SmallHashMap<uint32_t, uint32_t, 4>>,
    Config<SmallHashMap<uint32_t, uint32_t, 4>, HashMap<uint32_t, uint32_t>>,
    Config<HashSet<uint32_t>, FlatHashSet<uint32_t>>, Config<FlatHashSet<uint32_t>, SmallHashSet<uint32_t, 1>>,
    Config<SmallHashSet<uint32_t, 1>, HashSet<uint32_t>>,
    // poor hash functions: saturated overflow counters, lost decrements
    Config<HashMap<uint64_t, uint32_t, CrowdedHash, NothrowEqual>,
           FlatHashMap<uint64_t, uint32_t, ConstantHash, NothrowEqual>>,
    Config<FlatHashMap<uint64_t, uint32_t, CrowdedHash, NothrowEqual>,
           HashMap<uint64_t, uint32_t, FewHash, NothrowEqual>>,
    Config<SmallHashMap<uint64_t, uint32_t, 2, FewHash, NothrowEqual,
                        amc::allocator<std::pair<const uint64_t, uint32_t>>, uint16_t>,
           HashMap<uint64_t, uint32_t, CrowdedHash, NothrowEqual>>,
    // injected failures
    Config<
        HashMap<MayThrowMove, MayThrowMove, ThrowingHash, ThrowingEqual, MapAlloc<MayThrowMove, MayThrowMove>>,
        SmallHashMap<MayThrowMove, MayThrowMove, 3, ThrowingHash, ThrowingEqual, MapAlloc<MayThrowMove, MayThrowMove>>>,
    Config<SmallHashMap<NothrowMove, MayThrowMove, 3, ThrowingHash, ThrowingEqual, MapAlloc<NothrowMove, MayThrowMove>>,
           HashMap<NothrowMove, MayThrowMove, ThrowingHash, ThrowingEqual, MapAlloc<NothrowMove, MayThrowMove>>>,
    Config<FlatHashMap<Relocatable, RelocatableMayThrowMove, ThrowingHash, ThrowingEqual,
                       MapArena<Relocatable, RelocatableMayThrowMove>>,
           HashMap<Relocatable, RelocatableMayThrowMove, FuzzHash<HashKind::kFew, true>, ThrowingEqual,
                   MapArena<Relocatable, RelocatableMayThrowMove>>>,
    // the dense storage of trivially relocatable elements whose moves may throw (copied out of the nodes, relocated
    // with 'realloc' and memcpy), inline and on the heap
    Config<SmallHashMap<Relocatable, RelocatableMayThrowMove, 3, ThrowingHash, ThrowingEqual,
                        MapArena<Relocatable, RelocatableMayThrowMove>>,
           FlatHashMap<Relocatable, RelocatableMayThrowMove, ThrowingHash, ThrowingEqual,
                       MapArena<Relocatable, RelocatableMayThrowMove>>,
           true>,
    Config<HashSet<MayThrowMove, FuzzHash<HashKind::kCrowded, true>, ThrowingEqual, SetAlloc<MayThrowMove>>,
           SmallHashSet<MayThrowMove, 2, ThrowingHash, ThrowingEqual, SetAlloc<MayThrowMove>>>,
    Config<HashMap<uint32_t, MayThrowMove, ThrowingHash, ThrowingEqual, MapArena<uint32_t, MayThrowMove>>,
           SmallHashMap<uint32_t, MayThrowMove, 2, ThrowingHash, ThrowingEqual, MapArena<uint32_t, MayThrowMove>>,
           true>,
    Config<FlatHashSet<Relocatable, FuzzHash<HashKind::kFew, true>, ThrowingEqual, FuzzArenaAllocator<Relocatable>>,
           HashSet<Relocatable, ThrowingHash, ThrowingEqual, FuzzArenaAllocator<Relocatable>>, true>,
    // keys viewing memory (hashes not stored) and a hash function with a data member: clear() never calls them, nor
    // any hash function of the user (see NoCallsIn)
    Config<HashMap<ViewKey, uint32_t, StdHash, NothrowEqual>,
           SmallHashMap<ViewKey, uint32_t, 2, FewHash, NothrowEqual>>,
    Config<SmallHashSet<ViewKey, 3, StdHash, NothrowEqual>, FlatHashSet<ViewKey, StdHash, NothrowEqual>>,
    Config<HashMap<uint32_t, uint32_t, StatefulHash, NothrowEqual>,
           FlatHashMap<uint32_t, uint32_t, StatefulHash, NothrowEqual>>,
    // strings: hashes stored next to the elements, not trivially relocatable with libstdc++
    Config<HashMap<std::string, std::string>, SmallHashMap<std::string, std::string, 2>>,
    // a hash function with a seed of its own in each table (see Fuzzer::MakeHash): the same key has other hashes in
    // the other tables, which their stored hashes must not carry over
    Config<HashMap<std::string, uint32_t, SeededHash, NothrowEqual>,
           SmallHashMap<std::string, uint32_t, 2, SeededHash, NothrowEqual>>,
    Config<SmallHashSet<std::string, 3, SeededHash, NothrowEqual>, HashSet<std::string, SeededHash, NothrowEqual>>,
    // elements aligned on more than std::max_align_t
    Config<FlatHashMap<Aligned<32>, uint32_t, StdHash, NothrowEqual>,
           HashMap<Aligned<32>, uint32_t, StdHash, NothrowEqual>>,
    Config<SmallHashMap<uint32_t, Aligned<64>, 2>, FlatHashMap<uint32_t, Aligned<64>>>,
    // allocators propagated by the assignments and the swaps, unequal in the two tables of the type
    Config<HashMap<uint32_t, MayThrowMove, ThrowingHash, ThrowingEqual, MapPropagating<uint32_t, MayThrowMove>>,
           SmallHashMap<uint32_t, MayThrowMove, 2, ThrowingHash, ThrowingEqual, MapPropagating<uint32_t, MayThrowMove>>,
           true>,
    Config<FlatHashSet<Relocatable, ThrowingHash, ThrowingEqual, FuzzPropagatingAllocator<Relocatable>>,
           SmallHashSet<Relocatable, 2, ThrowingHash, ThrowingEqual, FuzzPropagatingAllocator<Relocatable>>, true>,
    // elements which can only be moved, whose moves may throw (no copying operation)
    Config<HashMap<uint32_t, MoveOnly, ThrowingHash, ThrowingEqual, MapAlloc<uint32_t, MoveOnly>>,
           HashMap<uint32_t, MoveOnly, FuzzHash<HashKind::kFew, true>, ThrowingEqual, MapAlloc<uint32_t, MoveOnly>>>,
    // elements moved with a copy of their key, which may throw: const in the element, or whose move may throw
    Config<HashMap<NothrowMove, OtherLayout, ThrowingHash, ThrowingEqual, MapAlloc<NothrowMove, OtherLayout>>,
           SmallHashMap<NothrowMove, OtherLayout, 3, ThrowingHash, ThrowingEqual, MapAlloc<NothrowMove, OtherLayout>>>,
    Config<SmallHashMap<MayThrowMove, NothrowMove, 3, ThrowingHash, ThrowingEqual, MapArena<MayThrowMove, NothrowMove>>,
           HashMap<MayThrowMove, NothrowMove, ThrowingHash, ThrowingEqual, MapArena<MayThrowMove, NothrowMove>>, true>,
    Config<HashMap<NothrowMove, MoveOnlyOtherLayout, ThrowingHash, ThrowingEqual,
                   MapAlloc<NothrowMove, MoveOnlyOtherLayout>>,
           SmallHashMap<NothrowMove, MoveOnlyOtherLayout, 2, FuzzHash<HashKind::kFew, true>, ThrowingEqual,
                        MapAlloc<NothrowMove, MoveOnlyOtherLayout>>>>;

constexpr std::size_t kNbConfigs = std::tuple_size<Configs>::value;

/// Runs the input with the configuration 'config'. The fuzzer, which holds the tables, is on the heap: at each throw,
/// AddressSanitizer unpoisons the stack unless frames live on its fake stack (detect_stack_use_after_return), and the
/// annotations of the tables are checked after their operations which fail.
template <std::size_t... I>
void RunConfig(std::size_t config, Input& in, std::index_sequence<I...>) {
  static_cast<void>(
      ((config == I ? (std::make_unique<Fuzzer<std::tuple_element_t<I, Configs>>>(in)->run(), true) : false) || ...));
}

void RunInput(const std::uint8_t* data, std::size_t size);

/// Runs the input with each of its operations failing at its first instrumented call, then at the second one, and so
/// on until it completes, and returns the number of runs. Returns early, after 'maxRuns' runs.
long SweepInput(const std::uint8_t* data, std::size_t size, long maxRuns) {
  long nbRuns = 0;
  for (std::size_t op = 0; nbRuns < maxRuns; ++op) {
    for (int countdown = 0; nbRuns < maxRuns; ++countdown) {
      SweepPoint point{op, countdown};
      gSweep = &point;
      RunInput(data, size);
      gSweep = nullptr;
      ++nbRuns;
      if (!point.reached) {
        return nbRuns;  // past the last operation
      }
      if (!point.fired) {
        break;  // the operation completed: all its calls were failed once
      }
    }
  }
  return nbRuns;
}

void RunInput(const std::uint8_t* data, std::size_t size) {
  Input in(data, size);
  const unsigned configByte = in.byte();
  const std::size_t config = configByte % kNbConfigs;
  // with the invalidation checks, the storages move at each insertion for half of the inputs (see
  // HashTable::movesForChecks)
  using Moves = hash_details::TestAccess::Moves;
  const hash_details::TestAccess::ChecksMoves moves((configByte / kNbConfigs) % 2U != 0 ? Moves::kAlways
                                                                                        : Moves::kSometimes);
  if (gTrace) {
    std::fprintf(stderr, "configuration %u\n", static_cast<unsigned>(config));
  }
  gCountdown = -1;
  RunConfig(config, in, std::make_index_sequence<kNbConfigs>());
  gNoCallsIn = nullptr;  // set by ~Fuzzer
  AMC_FUZZ_CHECK(gNbLiveElements == 0);
  AMC_FUZZ_CHECK(gNbLiveBlocks == 0);
}

}  // namespace
}  // namespace amc

#ifdef AMC_FUZZ_LIBFUZZER

namespace {
/// With AMC_FUZZ_SWEEP=1, each operation of each input fails at each of its calls in turn (see SweepInput), to replay
/// a corpus: AMC_FUZZ_SWEEP=1 hashtables_fuzz -runs=0 <corpus directory>.
bool gSweepInputs = false;
}  // namespace

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  amc::gTrace = std::getenv("AMC_FUZZ_TRACE") != nullptr;
  gSweepInputs = std::getenv("AMC_FUZZ_SWEEP") != nullptr;
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (gSweepInputs) {
    amc::SweepInput(data, size, 20000);
  } else {
    amc::RunInput(data, size);
  }
  return 0;
}

#else

/// hashtables_fuzz_test [--sweep] [input files]: replays the input files (with --sweep, each operation of each input
/// fails at each of its instrumented calls in turn, see SweepInput). Without files, runs pseudo-random inputs, then
/// sweeps shorter ones: AMC_FUZZ_RUNS and AMC_FUZZ_SWEEPS set their numbers, AMC_FUZZ_SEED their seed, and
/// AMC_FUZZ_SAVE is the path of a file where each input is written before it runs.
int main(int argc, char** argv) {
#ifdef _MSC_VER
  // A failed check aborts, as do the asserts of the headers: print and exit instead of the modal dialogs of the debug
  // CRT of MSVC, which kept the test waiting until the timeout of the CI job
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
  amc::gTrace = std::getenv("AMC_FUZZ_TRACE") != nullptr;
  static constexpr long kMaxSweepRuns = 20000;  // per input (static: MSVC wants a capture for a local constant)
  long nbRuns = 0;
  const auto run = [&nbRuns](const std::vector<std::uint8_t>& input, bool sweep) {
    if (sweep) {
      nbRuns += amc::SweepInput(input.data(), input.size(), kMaxSweepRuns);
    } else {
      amc::RunInput(input.data(), input.size());
      ++nbRuns;
    }
  };
  if (argc > 1) {
    const bool sweep = std::strcmp(argv[1], "--sweep") == 0;
    for (int i = sweep ? 2 : 1; i < argc; ++i) {
      std::ifstream file(argv[i], std::ios::binary);
      const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      run(std::vector<std::uint8_t>(bytes.begin(), bytes.end()), sweep);
    }
    std::printf("%d inputs replayed (%ld runs)\n", argc - (sweep ? 2 : 1), nbRuns);
    return 0;
  }
  const auto envOr = [](const char* name, long value) {
    const char* var = std::getenv(name);
    return var != nullptr ? std::strtol(var, nullptr, 10) : value;
  };
  const long seed = envOr("AMC_FUZZ_SEED", 1);
  const long nbInputs[]{envOr("AMC_FUZZ_RUNS", 400), envOr("AMC_FUZZ_SWEEPS", 40)};
  const char* savePath = std::getenv("AMC_FUZZ_SAVE");
  std::mt19937 rng(static_cast<std::mt19937::result_type>(seed));
  std::vector<std::uint8_t> input;
  for (const bool sweep : {false, true}) {
    for (long i = 0; i < nbInputs[sweep ? 1 : 0]; ++i) {
      input.resize(rng() % (sweep ? 96U : 4096U));
      for (std::uint8_t& b : input) {
        b = static_cast<std::uint8_t>(rng());
      }
      if (savePath != nullptr) {
        std::ofstream(savePath, std::ios::binary)
            .write(reinterpret_cast<const char*>(input.data()), static_cast<std::streamsize>(input.size()));
      }
      run(input, sweep);
    }
  }
  std::printf("%ld pseudo-random inputs and %ld swept ones of seed %ld (%ld runs)\n", nbInputs[0], nbInputs[1], seed,
              nbRuns);
  return 0;
}

#endif
