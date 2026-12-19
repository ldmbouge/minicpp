// langford: port of Objective-CP's Clo/langford/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Langford's problem L(k, n) (CSPLib prob024): arrange k copies of each of
// the numbers 1..n in a sequence so that consecutive copies of j are j
// numbers apart (j+1 positions apart).
// Model: x[0..kn-1] in 1..n is the sequence; p[i][j] in 0..kn-1 is the
// position of the i-th copy of j (positions are 0-based here, 1-based in
// objcp);
//  - cardinality: every j occurs exactly k times in x;
//  - x[p[i][j]] == j (element over the variable array x);
//  - p[i][j] < p[i+1][j];
//  - x[p[i][j] + j + 1] == j for the first k-1 copies;
//  - x[0] <= x[kn-1] (breaks the reversal symmetry).
// objcp asks for domain consistency on the element constraints; minicpp's
// Element1DVar is domain consistent.
// Search: all solutions, first fail on x then p (objcp's default heuristic FF
// over all the variables; the labelling of p that follows has nothing left).
//
// Option -s (not in objcp) adds the redundant link
//    p[i+1][j] == p[i][j] + j + 1
// between consecutive copies. objcp's model only implies it through the
// cardinality and element constraints, which propagate it weakly: for k >= 3
// the faithful model is very slow (L(3,7), which has no solution, takes
// minutes). The solutions are the same with or without -s.
//
// Usage:
//   langford [-s] [k (2)] [n (7)]
// L(2,7) has 26 solutions; L(3,9) has 3.

#include <iostream>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   bool strong = false;
   std::vector<int> nums;
   for (int a = 1; a < argc; a++) {
      if (std::string(argv[a]) == "-s") strong = true;
      else nums.push_back(atoi(argv[a]));
   }
   const int k = nums.size() > 0 ? nums[0] : 2;
   const int n = nums.size() > 1 ? nums[1] : 7;
   if (k < 2 || n < 1 || nums.size() > 2) {
      std::cerr << "usage: " << argv[0] << " [-s] [k >= 2] [n >= 1]\n";
      return 2;
   }
   std::cout << "Params: k=" << k << " n=" << n << (strong ? " (with -s)" : "") << std::endl;
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, k * n, 1, n);
   auto p = intVarMatrix(cp, k, n, 0, k * n - 1);   // p[i][j-1]: i-th copy of j
   std::map<int, int> occ;
   for (int j = 1; j <= n; j++)
      occ[j] = k;
   cp->post(cardinality(x, occ, occ));
   for (int i = 0; i < k; i++)
      for (int j = 1; j <= n; j++)
         cp->post(elementVar(x, p[i][j - 1]) == j);
   for (int i = 0; i < k - 1; i++)
      for (int j = 1; j <= n; j++) {
         cp->post(p[i][j - 1] < p[i + 1][j - 1]);
         cp->post(elementVar(x, p[i][j - 1] + (j + 1)) == j);
         // Option -s (an addition, not in objcp): post the redundant constraint
         //    p[i+1][j] == p[i][j] + j + 1
         // i.e. the next copy of j sits exactly j+1 positions after this one.
         //
         // Why it is redundant (implied by the constraints above). Fix j and
         // write q_i = p[i][j] for i = 1..k. The model states:
         //   (a) x[q_i] == j                  (element)
         //   (b) q_1 < q_2 < ... < q_k        (ordering)
         //   (c) exactly k positions of x hold j   (cardinality)
         //   (d) x[q_i + j + 1] == j for i < k     (element)
         // By (a) and (b) the q_i are k distinct positions holding j, so by (c)
         // they are all the positions holding j. By (d), q_i + j + 1 holds j,
         // hence q_i + j + 1 == q_f(i) for some index f(i). Since
         // q_f(i) > q_i, (b) gives f(i) > i; and since q_i + j + 1 grows with
         // i, (b) makes f strictly increasing. So f maps {1..k-1} strictly
         // increasingly into {2..k}, two sets of k-1 elements: the only such
         // map is f(i) = i + 1. Therefore q_{i+1} == q_i + j + 1 holds in every
         // solution, and adding it removes none.
         //
         // Why it helps. The model only reaches this through the counting
         // argument above, which the propagators do not perform: cardinality
         // counts values in x, element links one position at a time, and
         // neither ties p[i+1][j] to p[i][j]. As a single linear equality it
         // fixes every copy of j as soon as one is fixed, and moves bounds on
         // p between copies at every node. For k = 2 the argument is short
         // (f(1) can only be 2) and the gain is small; for k >= 3 the faithful
         // model is very slow (L(3,7), which has no solution, takes minutes).
         if (strong)
            cp->post(equal(p[i + 1][j - 1], p[i][j - 1], j + 1));   // p[i+1][j] == p[i][j] + j + 1
      }
   cp->post(x[0] <= x[k * n - 1]);

   std::vector<var<int>::Ptr> all(x.begin(), x.end());
   for (auto& v : p.flat())
      all.push_back(v);
   DFSearch search(cp, firstFail(cp, all));
   search.onSolution([&x] { std::cout << "Sol: " << x << std::endl; });
   auto stat = search.solve();
   std::cout << "#sol: " << stat.numberOfSolutions() << std::endl;
   std::cout << stat << std::endl;
   return 0;
}
