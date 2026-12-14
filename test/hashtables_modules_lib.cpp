#include "hashtables_modules_lib.hpp"

namespace amc::modules_test {

FlatMap* NewFlatMap() { return new FlatMap(); }
DenseMap* NewDenseMap() { return new DenseMap(); }
SmallMap* NewSmallMap() { return new SmallMap(); }

bool IsEndInLibrary(const FlatMap& m, FlatMap::const_iterator it) { return it == m.end(); }
bool IsEndInLibrary(const DenseMap& m, DenseMap::const_iterator it) { return it == m.end(); }

}  // namespace amc::modules_test
