// paq: port of Objective-CP's Clo/paq/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Peaceable armies of queens: place as many white and black queens as
// possible on an n x n board, the same number of each, so that no queen
// attacks a queen of the other color.
// Model: board[i][j] in {0 (empty), 1 (white), 2 (black)};
//  - nbQueens = #cells equal to 1 = #cells equal to 2, nbQueens in 1..n*n/2;
//  - for every pair of cells on a common row, column or diagonal, they do not
//    hold queens of opposite colors.
//    objcp states this per cell: board[i][j] == 1 implies every attacked cell
//    is < 2, and board[i][j] == 2 implies every attacked cell is != 1. Both
//    rules say the same thing about a pair, so each pair gets the two
//    constraints not(c1 == 1 and c2 == 2) and not(c1 == 2 and c2 == 1), as
//    b1 + b2 <= 1 on the reified tests. (objcp's per-cell rule also misses
//    one diagonal direction, i+k <= 0 being never true; the pair form
//    restores it, without changing the solutions since the other cell of the
//    pair covers that direction.)
// Objective: maximize nbQueens.
// Search: as objcp: cells in row-major order, each labelled from its largest
// value down (x == max, else x != max); then nbQueens.
//
// Usage:
//   paq [n (7)]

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
   if (n < 2) {
      std::cerr << "usage: " << argv[0] << " [n >= 2]\n";
      return 2;
   }
   CPSolver::Ptr cp = makeSolver();
   auto board = intVarMatrix(cp, n, n, 0, 2);
   auto nbQueens = makeIntVar(cp, 1, (n * n) / 2);
   Matrix<var<bool>::Ptr, 2> white({n, n}), black({n, n});
   std::vector<var<bool>::Ptr> allW, allB;
   for (int i = 0; i < n; i++)
      for (int j = 0; j < n; j++) {
         allW.push_back(white[i][j] = isEqual(board[i][j], 1));
         allB.push_back(black[i][j] = isEqual(board[i][j], 2));
      }
   cp->post(sum(allW, nbQueens));
   cp->post(sum(allB, nbQueens));

   auto attack = [](int i1, int j1, int i2, int j2) {
      return i1 == i2 || j1 == j2 || i1 - j1 == i2 - j2 || i1 + j1 == i2 + j2;
   };
   auto atMostOne = [cp](const var<bool>::Ptr& a, const var<bool>::Ptr& b) {
      cp->post(sum({a, b}) <= 1);
   };
   for (int c1 = 0; c1 < n * n; c1++)
      for (int c2 = c1 + 1; c2 < n * n; c2++) {
         const int i1 = c1 / n, j1 = c1 % n, i2 = c2 / n, j2 = c2 % n;
         if (!attack(i1, j1, i2, j2)) continue;
         atMostOne(white[i1][j1], black[i2][j2]);
         atMostOne(black[i1][j1], white[i2][j2]);
      }

   auto x = board.flat();
   DFSearch search(cp, [cp, x, nbQueens]() -> Branches {
      for (const auto& xk : x)
         if (!xk->isBound()) {
            const int v = xk->max();
            return [cp, xk, v] { cp->post(xk == v); }
                 | [cp, xk, v] { cp->post(xk != v); };
         }
      if (!nbQueens->isBound()) {
         const int v = nbQueens->min();
         return [cp, nbQueens, v] { cp->post(nbQueens == v); }
              | [cp, nbQueens, v] { cp->post(nbQueens != v); };
      }
      return Branches({});
   });
   search.onSolution([&] {
      for (int i = 0; i < n; i++) {
         for (int j = 0; j < n; j++)
            std::cout << std::setw(2) << board[i][j]->min() << " ";
         std::cout << "\n";
      }
      std::cout << "Number of queens: " << nbQueens->min() << std::endl;
   });
   auto stat = search.optimize(maximize(nbQueens));
   std::cout << stat << std::endl;
   return 0;
}
