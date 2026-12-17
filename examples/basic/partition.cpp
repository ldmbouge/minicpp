// partition: port of Objective-CP's Clo/partition/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Number partitioning (CSPLib prob049): split 1..2n into two sets x and y of
// n numbers each, with the same sum and the same sum of squares.
// Model: x[0..n-1], y[0..n-1] in 1..2n,
//  - x and y increasing, x[0] < y[0] (symmetry breaking);
//  - alldifferent (domain consistent) on x ++ y;
//  - sx[i] == x[i]^2, sy[i] == y[i]^2 (Square, domain consistent as objcp's
//    dc annotation asks);
//  - sum x == sum y == n(2n+1)/2 and sum sx == sum sy == n(2n+1)(4n+1)/6
//    (objcp posts the sum-of-squares constant on sx twice; here it is posted
//    on sx and on sy, which the sx == sy constraint makes equivalent).
//    objcp computes the constants with integer division; when they are not
//    integers (n odd) there is no solution, and the truncated constants make
//    the search prove it.
// Search: first solution, first fail on x ++ y (objcp's default heuristic FF).
//
// Usage:
//   partition [n (8)]
// objcp's default size is 7, which has no solution (1 + ... + 14 is odd).

#include <iostream>
#include <cstdlib>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   using V = std::vector<var<int>::Ptr>;
   const int n = argc > 1 ? atoi(argv[1]) : 8;
   if (n < 1) {
      std::cerr << "usage: " << argv[0] << " [n >= 1]\n";
      return 2;
   }
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, n, 1, 2 * n);
   auto y = intVarArray(cp, n, 1, 2 * n);
   for (int i = 0; i <= n - 2; i++) {
      cp->post(x[i] < x[i + 1]);
      cp->post(y[i] < y[i + 1]);
   }
   cp->post(x[0] < y[0]);
   V xy(x.begin(), x.end());
   xy.insert(xy.end(), y.begin(), y.end());
   auto sx = intVarArray(cp, n, 1, 4 * n * n);
   auto sy = intVarArray(cp, n, 1, 4 * n * n);
   for (int i = 0; i < n; i++) {
      cp->post(mul(x[i], x[i], sx[i]));
      cp->post(mul(y[i], y[i], sy[i]));
   }
   cp->post(allDifferentAC(xy));
   V xmy, sxmsy;
   for (int i = 0; i < n; i++) {
      xmy.push_back(x[i]);
      xmy.push_back(-y[i]);
      sxmsy.push_back(sx[i]);
      sxmsy.push_back(-sy[i]);
   }
   cp->post(sum(xmy, 0));
   cp->post(sum(sxmsy, 0));
   const int s1 = 2 * n * (2 * n + 1) / 4;
   const int s2 = 2 * n * (2 * n + 1) * (4 * n + 1) / 12;
   cp->post(sum(x, s1));
   cp->post(sum(y, s1));
   cp->post(sum(sx, s2));
   cp->post(sum(sy, s2));

   DFSearch search(cp, firstFail(cp, xy));
   search.onSolution([&] { std::cout << "Sol: " << x << " -- " << y << std::endl; });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
