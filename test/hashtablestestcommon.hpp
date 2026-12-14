#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <amc/config.hpp>
#include <amc/flatset.hpp>
#include <amc/hashmap.hpp>
#include <amc/hashset.hpp>
#include <amc/smallset.hpp>
#include <amc/vector.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "hashtablemodels.hpp"
#include "testtypes.hpp"

namespace amc {

/// Strings longer than the small string optimization: they own heap memory, and are not trivially relocatable in
/// libstdc++.
inline const std::string kStringPrefix = "a key or value beyond the small string optimization #";

/// Values of the test types from integers, and back.
template <class T, class = void>
struct Conv {
  static T Make(int i) { return T(static_cast<std::uint32_t>(i)); }
  static int ToInt(const T& v) { return static_cast<int>(static_cast<std::uint32_t>(v)); }
};

template <class T>
struct Conv<T, typename std::enable_if<std::is_arithmetic<T>::value>::type> {
  static T Make(int i) { return static_cast<T>(i); }
  static int ToInt(T v) { return static_cast<int>(v); }
};

template <>
struct Conv<std::string> {
  static std::string Make(int i) { return kStringPrefix + std::to_string(i); }
  static int ToInt(const std::string& s) { return std::stoi(s.substr(kStringPrefix.size())); }
};

template <>
struct Conv<Foo> {
  static Foo Make(int i) { return Foo(i); }
  static int ToInt(const Foo& f) { return static_cast<int32_t>(f); }
};

template <class T>
T Make(int i) {
  return Conv<T>::Make(i);
}

template <class T>
int ToInt(const T& v) {
  return Conv<T>::ToInt(v);
}

/// Hash of the test types converting to an integer: the identity of the integer (like std::hash of integers in
/// libstdc++), which the hash tables have to mix.
struct ConvHash {
  template <class T>
  std::size_t operator()(const T& v) const noexcept {
    return static_cast<std::size_t>(ToInt(v));
  }
};

/// Hash returning the same value for all the keys.
struct ConstantHash {
  std::size_t operator()(std::uint64_t) const noexcept { return static_cast<std::size_t>(0x9E3779B97F4A7C15ULL); }
};

/// Identity hash of 64 bits on all platforms, which the hash tables use as is, without salt (see
/// hash_details::HashUsedAsIs), so tests choose the home groups (low bits) and the fingerprints (high byte) of their
/// keys.
struct IdentityHash : hash_details::HashUsedAsIs {
  std::uint64_t operator()(std::uint64_t k) const noexcept { return k; }
};

struct HashException {};

/// Hash of integers throwing HashException for the key 'ThrowingKey()' (never if negative).
struct ThrowingHash {
  static int& ThrowingKey() {
    static int key = -1;
    return key;
  }

  std::size_t operator()(int k) const {
    if (k == ThrowingKey()) {
      throw HashException();
    }
    return std::hash<int>()(k);
  }
};

/// std::hash counting its calls.
template <class T>
struct CountingHash {
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }

  std::size_t operator()(const T& k) const {
    ++NbCalls();
    return std::hash<T>()(k);
  }
};

/// CountingHash which cannot throw.
template <class T>
struct NothrowCountingHash {
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }

  std::size_t operator()(const T& k) const noexcept {
    ++NbCalls();
    return std::hash<T>()(k);
  }
};

/// std::equal_to counting its calls: a lookup compares the key with the ones of the slots whose fingerprints match in
/// each group it reads, so that the calls for absent keys (an 8 bits fingerprint matches about one slot in 256) tell
/// how far the lookups probe.
template <class T>
struct CountingEqual {
  static int& NbCalls() {
    static int nbCalls = 0;
    return nbCalls;
  }

  bool operator()(const T& lhs, const T& rhs) const {
    ++NbCalls();
    return lhs == rhs;
  }
};

/// Hash of integers whose copies and swaps throw HashException when 'Throws()' is set. Its moves cannot throw.
struct ThrowingCopyHash {
  static bool& Throws() {
    static bool throws = false;
    return throws;
  }

  ThrowingCopyHash() = default;
  ThrowingCopyHash(const ThrowingCopyHash&) { Check(); }
  ThrowingCopyHash(ThrowingCopyHash&&) noexcept {}
  ThrowingCopyHash& operator=(const ThrowingCopyHash&) {
    Check();
    return *this;
  }
  ThrowingCopyHash& operator=(ThrowingCopyHash&&) noexcept { return *this; }
  ~ThrowingCopyHash() = default;

  std::size_t operator()(int k) const noexcept { return std::hash<int>()(k); }

  friend void swap(ThrowingCopyHash&, ThrowingCopyHash&) { Check(); }

  static void Check() {
    if (Throws()) {
      throw HashException();
    }
  }
};

/// Transparent hash of strings, for the heterogeneous lookups.
struct TransparentStringHash {
  using is_transparent = void;
  std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>()(s); }
};

inline std::size_t HashIntFunction(const int& k) { return std::hash<int>()(k); }

struct FinalIntHash final {
  std::size_t operator()(int k) const noexcept { return std::hash<int>()(k); }
};

struct ConversionException {};

/// Argument whose conversion to an integer throws ConversionException: building an element from it throws.
struct ThrowingConversion {
  operator int32_t() const {
    AlwaysThrow<ConversionException>();
    return 0;
  }
};

/// Key holding a string, which counts its constructions from a std::string_view, its heterogeneous key (see
/// TransparentKeyHash): the heterogeneous insertions build it only when they insert it. Building it from
/// kThrowingName throws ConversionException.
struct NamedKey {
  static constexpr std::string_view kThrowingName = "a name whose key cannot be built";

  static int& NbBuilt() {
    static int nbBuilt = 0;
    return nbBuilt;
  }

  explicit NamedKey(std::string_view s) : name(s) {
    if (s == kThrowingName) {
      throw ConversionException();
    }
    ++NbBuilt();
  }

  friend bool operator==(const NamedKey& lhs, const NamedKey& rhs) { return lhs.name == rhs.name; }

  std::string name;
};

/// Heterogeneous key of IdKey.
struct IdView {
  std::uint32_t id;
};

/// Trivially copyable key (for the flat storage), which counts its constructions from an IdView like NamedKey.
struct IdKey {
  static int& NbBuilt() {
    static int nbBuilt = 0;
    return nbBuilt;
  }

  explicit IdKey(IdView v) noexcept : id(v.id) { ++NbBuilt(); }

  friend bool operator==(const IdKey& lhs, const IdKey& rhs) { return lhs.id == rhs.id; }

  std::uint32_t id;
};

/// Transparent hash of NamedKey and IdKey, and of their heterogeneous keys, std::string_view and IdView.
struct TransparentKeyHash {
  using is_transparent = void;
  std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>()(s); }
  std::size_t operator()(const NamedKey& k) const noexcept { return (*this)(std::string_view(k.name)); }
  std::size_t operator()(IdView v) const noexcept { return std::hash<std::uint32_t>()(v.id); }
  std::size_t operator()(const IdKey& k) const noexcept { return (*this)(IdView{k.id}); }
};

/// Transparent key equality of NamedKey and IdKey, also with their heterogeneous keys.
struct TransparentKeyEqual {
  using is_transparent = void;
  bool operator()(std::string_view lhs, const NamedKey& rhs) const noexcept { return lhs == rhs.name; }
  bool operator()(const NamedKey& lhs, const NamedKey& rhs) const noexcept { return lhs.name == rhs.name; }
  bool operator()(IdView lhs, const IdKey& rhs) const noexcept { return lhs.id == rhs.id; }
  bool operator()(const IdKey& lhs, const IdKey& rhs) const noexcept { return lhs.id == rhs.id; }
};

/// TransparentKeyHash which may throw (it does not): debug builds then do not check the hash of the keys built by the
/// heterogeneous insertions, which run the code of the release builds.
struct MayThrowKeyHash {
  using is_transparent = void;
  template <class K>
  std::size_t operator()(const K& k) const {
    return TransparentKeyHash()(k);
  }
};

/// Transparent hash of NamedKey whose hash of a std::string_view differs from the one of the key of the same name: the
/// heterogeneous insertions would index their elements by the wrong hash (undefined behavior).
struct InconsistentNameHash {
  using is_transparent = void;
  std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>()(s) + 1U; }
  std::size_t operator()(const NamedKey& k) const noexcept { return std::hash<std::string_view>()(k.name); }
};

/// Whether the elements of the hash table C are stored in the slots of its index (flat storage: FlatHashMap and
/// FlatHashSet), rather than in an array in allocation order (dense storage).
template <class C>
struct IsFlatTable : std::false_type {};

template <class Key, class T, class Hash, class KeyEqual, class Alloc, class SizeType, std::uintmax_t N, bool Flat>
struct IsFlatTable<HashTable<Key, T, Hash, KeyEqual, Alloc, SizeType, N, Flat>> : std::bool_constant<Flat> {};

template <class C>
constexpr bool kFlatStorage = IsFlatTable<C>::value;

template <class C>
typename C::size_type SizeOf(std::size_t n) {
  return static_cast<typename C::size_type>(n);
}

/// Content of a map as a std::map of integers.
template <class MapType>
std::map<int, int> ToRef(const MapType& m) {
  std::map<int, int> ref;
  for (const auto& kv : m) {
    EXPECT_TRUE(ref.emplace(ToInt(kv.first), ToInt(kv.second)).second);
  }
  return ref;
}

template <class MapType>
MapType MakeMap(std::initializer_list<std::pair<int, int>> list) {
  using K = typename MapType::key_type;
  using V = typename MapType::mapped_type;
  MapType m;
  for (const auto& kv : list) {
    m.emplace(Make<K>(kv.first), Make<V>(kv.second));
  }
  return m;
}

/// Checks that all the elements of 'm' are found, that its size is the one of its range, and that the iteration starts
/// at the element of the lowest address (begin() does not scan the holes before the first element), and that its
/// AddressSanitizer annotations are the ones of its state (see TestAccess::AnnotationsMatch).
template <class MapType>
void CheckLookups(const MapType& m) {
  EXPECT_TRUE(hash_details::TestAccess::AnnotationsMatch(m));
  EXPECT_EQ(static_cast<std::size_t>(std::distance(m.begin(), m.end())), static_cast<std::size_t>(m.size()));
  const auto address = [](const auto& v) { return reinterpret_cast<std::uintptr_t>(std::addressof(v)); };
  for (auto it = m.begin(); it != m.end(); ++it) {
    const auto found = m.find(it->first);
    ASSERT_TRUE(found == it);
    ASSERT_GE(address(*it), address(*m.begin()));
  }
}

/// Whether the hash table C is a map (rather than a set).
template <class C, class = void>
struct IsHashMap : std::false_type {};

template <class C>
struct IsHashMap<C, std::void_t<typename C::mapped_type>> : std::true_type {};

/// Key of the element 'v' of a hash table C, as an integer.
template <class C>
int KeyInt(const typename C::value_type& v) {
  if constexpr (IsHashMap<C>::value) {
    return ToInt(v.first);
  } else {
    return ToInt(v);
  }
}

/// Keys of the elements of 't', as integers, in the order of its iteration.
template <class C>
std::vector<int> KeysInOrder(const C& t) {
  std::vector<int> keys;
  for (const auto& v : t) {
    keys.push_back(KeyInt<C>(v));
  }
  return keys;
}

/// Key of the element of the node handle 'nh' of a hash table C, which can be modified.
template <class C>
typename C::key_type& NodeKey(typename C::node_type& nh) {
  if constexpr (IsHashMap<C>::value) {
    return nh.key();
  } else {
    return nh.value();
  }
}

/// Inserts the key 'k' in the hash table 't' (with the mapped value 'k' for a map) with the insertion function chosen
/// by 'variant'. Returns whether it was inserted.
template <class C>
bool InsertWith(C& t, int k, unsigned variant) {
  using K = typename C::key_type;
  const auto size = t.size();
  if constexpr (IsHashMap<C>::value) {
    using V = typename C::mapped_type;
    switch (variant % 9U) {
      case 0:
        t[Make<K>(k)] = Make<V>(k);
        break;
      case 1:
        t.try_emplace(Make<K>(k), Make<V>(k));
        break;
      case 2:
        t.emplace(Make<K>(k), Make<V>(k));
        break;
      case 3:
        t.insert(typename C::value_type(Make<K>(k), Make<V>(k)));
        break;
      case 4:
        t.insert_or_assign(Make<K>(k), Make<V>(k));
        break;
      case 5:
        // built aside, then moved into the table
        t.emplace(std::piecewise_construct, std::forward_as_tuple(Make<K>(k)), std::forward_as_tuple(Make<V>(k)));
        break;
      case 6:
        t.try_emplace(t.cbegin(), Make<K>(k), Make<V>(k));
        break;
      case 7:
        t.emplace_hint(t.cbegin(), Make<K>(k), Make<V>(k));
        break;
      default: {
#ifdef AMC_NONSTD_FEATURES
        const K key = Make<K>(k);
        t.try_emplace_hashed(t.hash_function()(key), key, Make<V>(k));
#else
        t.insert(std::make_pair(Make<K>(k), Make<V>(k)));
#endif
        break;
      }
    }
  } else {
    switch (variant % 4U) {
      case 0:
        t.insert(Make<K>(k));
        break;
      case 1:
        t.emplace(Make<K>(k));
        break;
      case 2:
        t.insert(t.cbegin(), Make<K>(k));
        break;
      default:
        t.emplace_hint(t.cbegin(), Make<K>(k));
        break;
    }
  }
  return t.size() != size;
}

/// Random operations on two hash tables of type C, of the dense storage (insertions, erasures, node handles, copies,
/// moves, swaps, merges, growth, rehash, compaction...), checking after each one that both iterate over their elements
/// in the order of their models (see DenseOrderModel).
template <class C>
void CheckDenseIterationOrder(std::uint32_t seed) {
  using K = typename C::key_type;
  using Node = typename C::node_type;

  static constexpr bool kIsMap = IsHashMap<C>::value;

  C t;
  C other;
  DenseOrderModel model;
  DenseOrderModel otherModel;
  std::vector<Node> nodes;  // extracted from 't', inserted again later (with another key, sometimes)
  std::mt19937 rng(seed);
  const auto random = [&rng](std::size_t n) { return static_cast<std::size_t>(rng() % n); };  // in [0, n)
  const int maxKey = std::min(static_cast<int>(t.max_size()) - 1, 200);
  const auto randomKey = [&] { return static_cast<int>(random(static_cast<std::size_t>(maxKey))); };
  const auto elementOf = [](int k) {
    if constexpr (kIsMap) {
      return std::make_pair(Make<K>(k), Make<typename C::mapped_type>(k));
    } else {
      return Make<K>(k);
    }
  };
  // a copy leaves out the holes of an indexed table when they are more than half of its positions
  const auto copiedModel = [](const C& src, const DenseOrderModel& srcModel) {
    DenseOrderModel copy = srcModel;
    if (src.bucket_count() != 0 && 2U * srcModel.Size() < srcModel.NbPositions()) {
      copy.Compact();
    }
    return copy;
  };
  // the elements of the source whose keys are absent from the destination, in the order of the source
  const auto mergeModels = [](DenseOrderModel& dest, DenseOrderModel& src) {
    for (int k : src.Order()) {
      if (!dest.Contains(k)) {
        dest.Insert(k);
        src.Erase(k);
      }
    }
  };

  for (int i = 0; i < 6000; ++i) {
    // phases of growth (mostly insertions) and of shrinkage (mostly erasures): the size goes up to about half of the
    // keys and down to a few elements, in and out of the inline storage of the small tables
    const std::size_t nbInsertions = (i / 500) % 2 == 0 ? 36U : 8U;
    const std::size_t op = random(100);
    if (op < nbInsertions) {
      const int k = randomKey();
      ASSERT_EQ(InsertWith(t, k, static_cast<unsigned>(rng())), !model.Contains(k));
      model.Insert(k);
    } else if (op < 52U) {
      // half of them of present keys
      const std::vector<int> present = model.Order();
      const int k = !present.empty() && random(2) == 0 ? present[random(present.size())] : randomKey();
      ASSERT_EQ(t.erase(Make<K>(k)), model.Contains(k) ? 1U : 0U);
      model.Erase(k);
    } else if (op < 60U) {
      if (!t.empty()) {
        const auto it = std::next(t.cbegin(), static_cast<std::ptrdiff_t>(random(t.size())));
        const int k = KeyInt<C>(*it);
        t.erase(it);
        model.Erase(k);
      }
    } else {
      switch (op) {
        case 60:
        case 61: {
          // in the order of the iteration
          const std::size_t size = t.size();
          const std::size_t first = random(size + 1U);
          const std::size_t last = std::min(size, first + random(4));
          const auto firstIt = std::next(t.cbegin(), static_cast<std::ptrdiff_t>(first));
          const auto lastIt = std::next(t.cbegin(), static_cast<std::ptrdiff_t>(last));
          for (auto it = firstIt; it != lastIt; ++it) {
            model.Erase(KeyInt<C>(*it));
          }
          t.erase(firstIt, lastIt);
          break;
        }
        case 62:
        case 63:
          // by key or by iterator
          if (nodes.size() < 8U && !t.empty()) {
            const auto it = std::next(t.cbegin(), static_cast<std::ptrdiff_t>(random(t.size())));
            const int k = KeyInt<C>(*it);
            nodes.push_back(op == 62U ? t.extract(Make<K>(k)) : t.extract(it));
            model.Erase(k);
          }
          break;
        case 64:
        case 65:
          // with or without hint
          if (!nodes.empty()) {
            Node nh = std::move(nodes.back());
            nodes.pop_back();
            if (random(2) == 0) {
              NodeKey<C>(nh) = Make<K>(randomKey());
            }
            const int k = ToInt(NodeKey<C>(nh));
            const bool absent = !model.Contains(k);
            if (op == 64U) {
              ASSERT_EQ(t.insert(std::move(nh)).inserted, absent);
            } else {
              t.insert(t.cbegin(), std::move(nh));
              ASSERT_EQ(nh.empty(), absent);  // NOLINT(bugprone-use-after-move): unchanged if not inserted
            }
            model.Insert(k);
          }
          break;
        case 66: {
          // in the order of the iteration
          const int modulo = 2 + static_cast<int>(random(3));
          const int remainder = static_cast<int>(random(static_cast<std::size_t>(modulo)));
          const auto nbErased =
              erase_if(t, [&](const typename C::value_type& v) { return KeyInt<C>(v) % modulo == remainder; });
          std::size_t nbExpected = 0;
          for (int k : model.Order()) {
            if (k % modulo == remainder) {
              model.Erase(k);
              ++nbExpected;
            }
          }
          ASSERT_EQ(static_cast<std::size_t>(nbErased), nbExpected);
          break;
        }
        case 67:
          if (random(4) == 0) {
            t.clear();
            model.Clear();
          }
          break;
        case 68: {
          const DenseOrderModel copy = copiedModel(t, model);
          t = C(t);
          model = copy;
          break;
        }
        case 69:
          otherModel = copiedModel(t, model);
          other = t;
          break;
        case 70: {
          C moved(std::move(t));
          t = std::move(moved);  // the positions and the holes are kept
          break;
        }
        case 71:
          other = std::move(t);
          t.clear();  // empty, without memory
          otherModel = model;
          model.Clear();
          break;
        case 72:
          if (random(2) == 0) {
            t.swap(other);
          } else {
            swap(t, other);
          }
          std::swap(model, otherModel);
          break;
        case 73:
          t.reserve(SizeOf<C>(random(static_cast<std::size_t>(maxKey) + 1U)));
          break;
        case 74:
        case 75: {
          // rehash(0) moves the elements of a small table back inline, and frees the memory of an empty table
          const std::size_t count = op == 74U ? random(static_cast<std::size_t>(maxKey) + 1U) : 0U;
          if (count == 0 && t.bucket_count() != 0 && t.size() <= C::kInlineCapacity) {
            model.Compact();
          }
          t.rehash(SizeOf<C>(count));
          break;
        }
        case 76:
#ifdef AMC_NONSTD_FEATURES
          if (t.bucket_count() != 0) {
            model.Compact();
          }
          t.shrink_to_fit();
#endif
          break;
        case 77: {
          // a lower maximum load factor may rebuild the index (if it holds all the keys with it)
          const bool holdsAllKeysAtHalf =
              static_cast<std::size_t>(t.max_bucket_count()) / 2U > static_cast<std::size_t>(maxKey);
          const float loadFactors[] = {0.75F, 0.8125F, 0.875F, holdsAllKeysAtHalf ? 0.5F : 0.75F};
          t.max_load_factor(loadFactors[random(4)]);
          break;
        }
        case 78:
          t.merge(other);
          mergeModels(model, otherModel);
          break;
        case 79:
          other.merge(t);
          mergeModels(otherModel, model);
          break;
        case 80: {
          // from a temporary copy of 'other', which is unchanged
          DenseOrderModel copy = copiedModel(other, otherModel);
          t.merge(C(other));
          mergeModels(model, copy);
          break;
        }
        case 81:
        case 82: {
          // the first occurrence of each key, in the order of the range, in this table or in a new one
          std::vector<decltype(elementOf(0))> elements;
          if (op == 82U) {
            model.Clear();
          }
          for (std::size_t n = random(20); n != 0; --n) {
            const int k = randomKey();
            elements.push_back(elementOf(k));
            model.Insert(k);
          }
          if (op == 81U) {
            t.insert(elements.begin(), elements.end());
          } else {
            t = C(elements.begin(), elements.end());
          }
          break;
        }
        case 83:
        case 84: {
          // assignment (if 83) or insertion of an initializer list, with a key twice
          const int k1 = randomKey();
          const int k2 = randomKey();
          if (op == 83U) {
            model.Clear();
          }
          if constexpr (kIsMap) {
            using V = typename C::mapped_type;
            if (op == 83U) {
              t = {{Make<K>(k1), Make<V>(k1)}, {Make<K>(k2), Make<V>(k2)}, {Make<K>(k1), Make<V>(0)}};
            } else {
              t.insert({{Make<K>(k1), Make<V>(k1)}, {Make<K>(k2), Make<V>(k2)}, {Make<K>(k1), Make<V>(0)}});
            }
          } else {
            if (op == 83U) {
              t = {Make<K>(k1), Make<K>(k2), Make<K>(k1)};
            } else {
              t.insert({Make<K>(k1), Make<K>(k2), Make<K>(k1)});
            }
          }
          model.Insert(k1);
          model.Insert(k2);
          break;
        }
        default: {
          // the other table
          const int k = randomKey();
          if (op < 93U) {
            ASSERT_EQ(InsertWith(other, k, static_cast<unsigned>(rng())), !otherModel.Contains(k));
            otherModel.Insert(k);
          } else {
            ASSERT_EQ(other.erase(Make<K>(k)), otherModel.Contains(k) ? 1U : 0U);
            otherModel.Erase(k);
          }
          break;
        }
      }
    }
    ASSERT_EQ(KeysInOrder(t), model.Order()) << "operation " << i << " (" << op << ")";
    ASSERT_EQ(KeysInOrder(other), otherModel.Order()) << "operation " << i << " (" << op << ")";
    ASSERT_TRUE(hash_details::TestAccess::AnnotationsMatch(t)) << "operation " << i << " (" << op << ")";
    ASSERT_TRUE(hash_details::TestAccess::AnnotationsMatch(other)) << "operation " << i << " (" << op << ")";
  }
  for (int k : model.Order()) {
    ASSERT_TRUE(t.contains(Make<K>(k)));
  }
}

template <class SetType>
std::set<int> ToRefSet(const SetType& s) {
  std::set<int> ref;
  for (const auto& v : s) {
    EXPECT_TRUE(ref.insert(ToInt(v)).second);
  }
  return ref;
}

template <class SetType>
void CheckSetLookups(const SetType& s) {
  EXPECT_EQ(static_cast<std::size_t>(std::distance(s.begin(), s.end())), static_cast<std::size_t>(s.size()));
  const auto address = [](const auto& v) { return reinterpret_cast<std::uintptr_t>(std::addressof(v)); };
  for (auto it = s.begin(); it != s.end(); ++it) {
    ASSERT_TRUE(s.find(*it) == it);
    ASSERT_GE(address(*it), address(*s.begin()));
  }
}

/// Reads the bytes of an element, like an access through a pointer, a reference or an iterator kept to it: reported by
/// AddressSanitizer if one of them is poisoned (see the annotations of HashTable).
using annotations_test::ReadBytes;

/// Hash of strings returning the same value for all of them.
struct ConstantStringHash {
  std::size_t operator()(const std::string&) const noexcept { return 42; }
};

/// Identity hash whose is_avalanching is std::false_type: the tables mix its results.
struct FalseAvalanchingHash {
  using is_avalanching = std::false_type;
  std::uint64_t operator()(std::uint64_t k) const noexcept { return k; }
};

/// Moves of the storage by the insertions for the invalidation checks, set for a scope (see
/// TestAccess::ChecksMoves).
using ChecksMoves = hash_details::TestAccess::ChecksMoves;
using Moves = hash_details::TestAccess::Moves;

/// Insertions whose element construction throws, also when the table grows or in the hole of an erased element: nothing
/// changes (size, buckets, and the places of the elements).
template <class MapType>
void CheckFailedInsertions() {
  MapType m;
  for (int i = 0; i < 200; ++i) {
    const auto size = m.size();
    const auto nbBuckets = m.bucket_count();
    const typename MapType::value_type* first = m.empty() ? nullptr : std::addressof(*m.find(0));
    EXPECT_THROW(m.try_emplace(i, ThrowingConversion()), ConversionException);
    EXPECT_THROW(m.emplace(i, ThrowingConversion()), ConversionException);
    EXPECT_THROW(
        m.emplace(std::piecewise_construct, std::forward_as_tuple(i), std::forward_as_tuple(ThrowingConversion())),
        ConversionException);
    ASSERT_EQ(m.size(), size);
    ASSERT_EQ(m.bucket_count(), nbBuckets);
    if (first != nullptr) {
      ASSERT_EQ(std::addressof(*m.find(0)), first);
    }
    m.try_emplace(i, i);
    if (i % 10 == 9) {
      ASSERT_EQ(m.erase(i - 5), 1U);
    }
  }
  for (int i = 0; i < 200; ++i) {
    if (i % 10 == 4) {
      ASSERT_FALSE(m.contains(i));
    } else {
      ASSERT_EQ(static_cast<int>(m.at(i)), i);
    }
  }
}

/// Tree whose nodes hold their children in a HashMap, and are moved and copied from one of their own children: the
/// assignments of a hash table take the elements of their source before they destroy their own.
struct MapTree {
  HashMap<int, MapTree> children;
  std::string name;
};

/// Tree whose nodes own their children through pointers and copy them (value semantics, like std::indirect). Without
/// move constructor, a move is a copy, which may throw: the tables copy these elements when they grow. The copies throw
/// as set by NbCopiesBeforeThrow (then NbCopiesBeforeNextThrow), and the live nodes are counted.
struct DeepPtrTree {
  static int& NbCopiesBeforeThrow() {
    static int nbCopiesBeforeThrow = -1;
    return nbCopiesBeforeThrow;
  }
  static int& NbCopiesBeforeNextThrow() {
    static int nbCopiesBeforeNextThrow = -1;
    return nbCopiesBeforeNextThrow;
  }
  static int& NbLive() {
    static int nbLive = 0;
    return nbLive;
  }

  DeepPtrTree() { ++NbLive(); }
  DeepPtrTree(const DeepPtrTree& o) : name(o.name) {
    int& nbCopiesBeforeThrow = NbCopiesBeforeThrow();
    if (nbCopiesBeforeThrow >= 0 && nbCopiesBeforeThrow-- == 0) {
      nbCopiesBeforeThrow = NbCopiesBeforeNextThrow();
      throw CopyException();
    }
    if (o.children != nullptr) {
      children = std::make_unique<HashMap<int, DeepPtrTree>>(*o.children);
    }
    if (o.smallChildren != nullptr) {
      smallChildren = std::make_unique<SmallHashMap<int, DeepPtrTree, 8>>(*o.smallChildren);
    }
    ++NbLive();
  }
  DeepPtrTree& operator=(const DeepPtrTree& o) {
    DeepPtrTree copy(o);
    children.swap(copy.children);
    smallChildren.swap(copy.smallChildren);
    name.swap(copy.name);
    return *this;
  }
  ~DeepPtrTree() { --NbLive(); }

  HashMap<int, DeepPtrTree>& Children() {
    if (children == nullptr) {
      children = std::make_unique<HashMap<int, DeepPtrTree>>();
    }
    return *children;
  }
  SmallHashMap<int, DeepPtrTree, 8>& SmallChildren() {
    if (smallChildren == nullptr) {
      smallChildren = std::make_unique<SmallHashMap<int, DeepPtrTree, 8>>();
    }
    return *smallChildren;
  }

  std::unique_ptr<HashMap<int, DeepPtrTree>> children;
  std::unique_ptr<SmallHashMap<int, DeepPtrTree, 8>> smallChildren;
  std::string name;
};

/// Merges into a table of type Dest of 'nbElems' elements (keys 0 to nbElems - 1, at least 3) the table
/// 'sourceOf(dest.at(1))' owned by its element 1, of 'nbMoved' elements of keys 1000 + j, and of the key 2 (in the
/// destination: it stays in the source).
template <class Dest, class SourceOf>
void CheckMergeFromOwnedSource(int nbElems, int nbMoved, SourceOf sourceOf) {
  SCOPED_TRACE(::testing::Message() << nbElems << " elements, " << nbMoved << " moved");
  Dest dest;
  for (int i = 0; i < nbElems; ++i) {
    dest[i].name = Make<std::string>(i);
  }
  auto& source = sourceOf(dest.at(1));
  for (int j = 0; j < nbMoved; ++j) {
    source[1000 + j].name = Make<std::string>(1000 + j);
  }
  source[2].name = "kept";
  dest.merge(sourceOf(dest.at(1)));
  ASSERT_EQ(dest.size(), static_cast<std::size_t>(nbElems + nbMoved));
  auto& left = sourceOf(dest.at(1));
  ASSERT_EQ(left.size(), 1U);
  EXPECT_EQ(left.at(2).name, "kept");
  for (int i = 0; i < nbElems; ++i) {
    ASSERT_EQ(dest.at(i).name, Make<std::string>(i));
  }
  for (int j = 0; j < nbMoved; ++j) {
    ASSERT_EQ(dest.at(1000 + j).name, Make<std::string>(1000 + j));
  }
  CheckLookups(dest);
}

}  // namespace amc
