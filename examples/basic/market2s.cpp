// market2s: port of Objective-CP's Clo/market2s/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Market split (Cornuejols and Dawande): choose a 0/1 vector x such that every
// one of the m rows hits its right-hand side exactly, sum_j w[i][j] * x[j] == rhs[i].
// Model: x[j] in {0,1}; one knapsack(x, w[i], r[i]) per row with r[i] == rhs[i]
// (domain consistent, see Knapsack).
// Search (objcp's): the unbound variables by decreasing total weight
// sum_i w[i][j], x == 0 first, then x == 1; the first solution stops the search.
//
// Usage:
//   market2s [instance (0)] [file]
// data/knapsack/market.dta holds 8 instances (2 to 5 rows, 10 to 40 columns);
// objcp reads only the first. A header line "m n 1" starts each one, followed by
// m rows of n coefficients and the right-hand side; other lines are ignored.
// Check: a solution is checked row by row; "no solution" is checked by counting
// the solutions independently (meet in the middle over the two halves of x).

#include <algorithm>
#include <fstream>
#include <map>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"

struct Market {
   int m = 0, n = 0;
   std::vector<std::vector<int>> w;
   std::vector<int> rhs;
};

static std::vector<int> ints(const std::string& line, bool& clean)
{
   std::istringstream ss(line);
   std::vector<int> v;
   int k;
   while (ss >> k) v.push_back(k);
   clean = ss.eof();   // nothing but integers
   return v;
}

static std::vector<Market> readMarkets(const std::string& path)
{
   std::ifstream f(path);
   std::vector<std::string> lines;
   for (std::string l; std::getline(f, l);) lines.push_back(l);
   std::vector<Market> all;
   for (size_t k = 0; k < lines.size(); k++) {
      bool clean;
      auto h = ints(lines[k], clean);
      if (!clean || h.size() != 3 || h[0] < 1 || h[1] < 1) continue;
      Market mk{h[0], h[1], {}, {}};
      size_t r = k + 1;
      while ((int)mk.w.size() < mk.m && r < lines.size()) {
         auto row = ints(lines[r++], clean);
         if (row.empty()) continue;
         if (!clean || (int)row.size() != mk.n + 1) break;
         mk.rhs.push_back(row.back());
         row.pop_back();
         mk.w.push_back(row);
      }
      if ((int)mk.w.size() == mk.m) {
         all.push_back(mk);
         k = r - 1;
      }
   }
   return all;
}

// Number of 0/1 vectors meeting every row: the row sums of the first half of x
// are matched against the remaining right-hand sides of the second half.
static long long countSolutions(const Market& mk)
{
   const int h = mk.n / 2;
   auto sums = [&](int from, int to) {
      std::map<std::vector<int>, long long> out;
      const int k = to - from;
      for (long long code = 0; code < (1LL << k); code++) {
         std::vector<int> s(mk.m, 0);
         for (int j = 0; j < k; j++)
            if ((code >> j) & 1)
               for (int i = 0; i < mk.m; i++) s[i] += mk.w[i][from + j];
         out[s] += 1;
      }
      return out;
   };
   const auto left = sums(0, h), right = sums(h, mk.n);
   long long count = 0;
   for (const auto& [s, k] : left) {
      std::vector<int> rest(mk.m);
      for (int i = 0; i < mk.m; i++) rest[i] = mk.rhs[i] - s[i];
      auto it = right.find(rest);
      if (it != right.end()) count += k * it->second;
   }
   return count;
}

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int which = argc > 1 ? atoi(argv[1]) : 0;
   const std::string path = argc > 2 ? argv[2] : "data/knapsack/market.dta";
   const auto markets = readMarkets(path);
   if (which < 0 || which >= (int)markets.size()) {
      std::cerr << "usage: " << argv[0] << " [instance 0.." << (int)markets.size() - 1 << "] [file]\n";
      return 2;
   }
   const Market& mk = markets[which];
   std::cout << "Instance " << which << ": " << mk.m << " rows, " << mk.n << " columns" << std::endl;

   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, mk.n, 0, 1);
   bool rootFail = false;
   TRYFAIL
      for (int i = 0; i < mk.m; i++)
         cp->post(knapsack(x, mk.w[i], makeIntVar(cp, mk.rhs[i], mk.rhs[i])));
   ONFAIL
      rootFail = true;
   ENDFAIL
   auto checkNone = [&] {   // the solver found no solution: confirm there is none
      const long long k = countSolutions(mk);
      std::cout << "No solution; independent count: " << k << std::endl
                << "Check: " << (k == 0 ? "passed" : "FAILED") << std::endl;
      return k == 0 ? 0 : 1;
   };
   if (rootFail) {
      std::cout << "Root propagation fails" << std::endl;
      return checkNone();
   }

   // Static order: decreasing total weight, ties by index (objcp's forall orderedBy).
   std::vector<int> tw(mk.n, 0), order(mk.n);
   for (int i = 0; i < mk.m; i++)
      for (int j = 0; j < mk.n; j++) tw[j] += mk.w[i][j];
   std::iota(order.begin(), order.end(), 0);
   std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return tw[a] > tw[b]; });

   int nbErrors = 0;
   DFSearch search(cp, [cp, x, order]() -> Branches {
      for (int j : order)
         if (!x[j]->isBound()) {
            auto xj = x[j];
            return [cp, xj] { cp->post(xj == 0); }
                 | [cp, xj] { cp->post(xj == 1); };
         }
      return Branches({});
   });
   search.onSolution([&] {
      std::cout << "Solution: " << x << std::endl;
      for (int i = 0; i < mk.m; i++) {
         int lhs = 0;
         for (int j = 0; j < mk.n; j++) lhs += mk.w[i][j] * x[j]->min();
         if (lhs != mk.rhs[i]) {
            std::cout << "Check error: row " << i << " sums to " << lhs << " != " << mk.rhs[i] << std::endl;
            nbErrors += 1;
         }
      }
      std::cout << "Check: " << (nbErrors == 0 ? "passed" : "FAILED") << std::endl;
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() > 0; });
   std::cout << stat << std::endl;
   if (stat.numberOfSolutions() == 0)
      return stat.getCompleted() ? checkNone() : 1;
   return nbErrors == 0 ? 0 : 1;
}
