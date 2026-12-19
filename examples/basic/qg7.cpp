// qg7: port of Objective-CP's Clo/qg7/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Quasigroup existence problem QG7: find an idempotent Latin square q of
// order n (q[r][r] = r) satisfying the identity
//    q[i][q[j][i]] == q[q[j][i]][j]     for all i, j.
// Model (indices from 0, as in objcp):
//  - alldifferent (domain consistent) on every row and column;
//  - q[r][r] == r;
//  - the identity, as two element constraints over variable arrays (row i
//    and column j) indexed by the same variable q[j][i], with equal results;
//  - symmetry breaking q[i][n-1] + 2 >= i.
// Search: first solution, first fail on all cells (objcp's default heuristic
// FF).
//
// Usage:
//   qg7 [n (7)]

#include <iostream>
#include <iomanip>
#include <cstdlib>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int n = argc > 1 ? atoi(argv[1]) : 7;
   if (n < 1) {
      std::cerr << "usage: " << argv[0] << " [n >= 1]\n";
      return 2;
   }
   CPSolver::Ptr cp = makeSolver();
   auto q = intVarMatrix(cp, n, n, 0, n - 1);
   std::vector<std::vector<var<int>::Ptr>> row(n), col(n);
   for (int i = 0; i < n; i++)
      for (int j = 0; j < n; j++) {
         row[i].push_back(q[i][j]);
         col[j].push_back(q[i][j]);
      }
   for (int r = 0; r < n; r++) {
      cp->post(allDifferentAC(row[r]));
      cp->post(allDifferentAC(col[r]));
      cp->post(q[r][r] == r);
   }
   for (int i = 0; i < n; i++) {
      for (int j = 0; j < n; j++) {
         auto z = elementVar(row[i], q[j][i]);    // z == q[i][q[j][i]]
         cp->post(elementVar(col[j], q[j][i], z)); // z == q[q[j][i]][j]
      }
      cp->post(q[i][n - 1] >= i - 2);
   }

   auto all = q.flat();
   DFSearch search(cp, firstFail(cp, all));
   search.onSolution([&] {
      for (int i = 0; i < n; i++) {
         for (int j = 0; j < n; j++)
            std::cout << std::setw(2) << q[i][j]->min() << " ";
         std::cout << "\n";
      }
      for (int i = 0; i < n; i++)          // check the identity
         for (int j = 0; j < n; j++) {
            const int k = q[j][i]->min();
            if (q[i][k]->min() != q[k][j]->min())
               std::cout << "identity violated at " << i << "," << j << "\n";
         }
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
