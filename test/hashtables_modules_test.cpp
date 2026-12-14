// The hash tables made by a shared library with hidden symbols (like a Windows DLL), which has its own copies of the
// inline variables of the headers (the static empty index), are used, compared and destroyed by the program: the
// tables never compare these addresses. A plain executable, reporting failures with its exit code.

#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include "hashtables_modules_lib.hpp"

namespace {

int gNbFailures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++gNbFailures;
  }
}

}  // namespace

int main() {
  using namespace amc::modules_test;
  {
    const std::unique_ptr<FlatMap> neverFilled(NewFlatMap());
    const std::unique_ptr<DenseMap> neverFilledDense(NewDenseMap());
    const std::unique_ptr<SmallMap> neverFilledSmall(NewSmallMap());
    Check(neverFilled->bucket_count() == 0 && neverFilledDense->bucket_count() == 0, "no index");
  }
  {
    const std::unique_ptr<FlatMap> m(NewFlatMap());
    Check(m->begin() == m->end() && IsEndInLibrary(*m, m->end()) && IsEndInLibrary(*m, m->find(3)), "flat end");
    m->clear();
    m->rehash(0);
    for (int i = 0; i < 100; ++i) {
      (*m)[i] = i;
    }
    Check(m->size() == 100 && m->at(42) == 42 && IsEndInLibrary(*m, m->find(1000)), "flat map");
    FlatMap other(std::move(*m));
    Check(other.size() == 100 && m->empty(), "flat move");
  }
  {
    const std::unique_ptr<DenseMap> m(NewDenseMap());
    Check(m->begin() == m->end() && IsEndInLibrary(*m, m->end()) && IsEndInLibrary(*m, m->find(3)), "dense end");
    m->reserve(0);
    m->clear();
    for (int i = 0; i < 100; ++i) {
      (*m)[i] = std::to_string(i);
    }
    Check(m->size() == 100 && m->at(42) == "42" && IsEndInLibrary(*m, m->find(1000)), "dense map");
    DenseMap other;
    other.swap(*m);
    Check(other.size() == 100 && m->empty() && IsEndInLibrary(*m, m->begin()), "dense swap");
  }
  {
    const std::unique_ptr<SmallMap> m(NewSmallMap());
    for (int i = 0; i < 10; ++i) {
      (*m)[i] = i;
    }
    Check(m->size() == 10 && m->at(7) == 7, "small map");
  }
  return gNbFailures == 0 ? 0 : 1;
}
