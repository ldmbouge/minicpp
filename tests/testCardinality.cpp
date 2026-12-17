// Cardinality tests, from the (commented-out) testCard cases of Objective-CP's
// Clo/AtomicTest/main.m: s variables over 0..n-1, every value used 2 or 3
// times; each solution is checked and the number of solutions is compared.
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <map>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

template <class Post>
int countSolutions(int n, int s, Post post) {
   using namespace Factory;
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, s, 0, n - 1);
   std::map<int, int> low, up;
   for (int v = 0; v < n; v++) {
      low[v] = 2;
      up[v] = 3;
   }
   int nbSol = 0;
   TRYFAIL
      cp->post(post(x, low, up));
   ONFAIL
      cp.dealloc();
      return 0;
   ENDFAIL
   DFSearch search(cp, firstFail(cp, x));
   search.onSolution([&] {
      std::vector<int> cnt(n, 0);
      for (auto& xi : x)
         cnt[xi->min()]++;
      for (int v = 0; v < n; v++)
         assert(cnt[v] >= 2 && cnt[v] <= 3);
      nbSol++;
   });
   search.solve();
   cp.dealloc();
   return nbSol;
}

int main() {
   using namespace Factory;
   auto bc = [](auto& x, auto& lo, auto& up) { return cardinality(x, lo, up); };
   auto dc = [](auto& x, auto& lo, auto& up) { return cardinalityDC(x, lo, up); };
   // 8 values each used at least twice cannot fit in 8 variables.
   assert(countSolutions(8, 8, bc) == 0);
   assert(countSolutions(8, 8, dc) == 0);
   // 4 values, 8 variables: every value exactly twice, 8! / 2^4 = 2520.
   assert(countSolutions(4, 8, bc) == 2520);
   assert(countSolutions(4, 8, dc) == 2520);
   // 3 values, 8 variables: counts (3,3,2) in some order: 3 * 8!/(3!3!2!) = 1680.
   assert(countSolutions(3, 8, bc) == 1680);
   assert(countSolutions(3, 8, dc) == 1680);
   std::cout << "cardinality: OK" << std::endl;
   return 0;
}
