// Knapsack tests: sum_i w[i] * x[i] == c, x[i] in {0,1}. Seeded random instances with
// partial domains for x and c (holes included), checked against brute force:
//  - after posting, every domain is exactly the set of supported values (domain consistency);
//  - search enumerates exactly the solutions.
// Small weights exercise single-word bitsets, large ones shifts across 64-bit words.
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <set>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

struct Instance {
   std::vector<int> w;
   std::vector<std::vector<int>> dx;   // domain of each x[i], a subset of {0,1}
   std::vector<int> dc;                // domain of c
};

using Sol = std::vector<int>;          // x[0..n-1], then c

std::set<Sol> brute(const Instance& in) {
   const int n = (int)in.w.size();
   std::set<int> dc(in.dc.begin(),in.dc.end());
   std::set<Sol> sols;
   for (int code = 0;code < (1 << n);code++) {
      Sol s(n);
      int sum = 0;
      bool ok = true;
      for (int i = 0;i < n;i++) {
         s[i] = (code >> i) & 1;
         ok &= std::find(in.dx[i].begin(),in.dx[i].end(),s[i]) != in.dx[i].end();
         sum += s[i] * in.w[i];
      }
      if (!ok || !dc.count(sum)) continue;
      s.push_back(sum);
      sols.insert(s);
   }
   return sols;
}

struct Model {
   CPSolver::Ptr cp;
   std::vector<var<int>::Ptr> x;
   var<int>::Ptr c;
   bool failed = false;
};

Model build(const Instance& in) {
   using namespace Factory;
   Model m;
   m.cp = makeSolver();
   for (auto& d : in.dx) m.x.push_back(makeIntVar(m.cp,d));
   m.c = makeIntVar(m.cp,in.dc);
   TRYFAIL
      m.cp->post(knapsack(m.x,in.w,m.c));
   ONFAIL
      m.failed = true;
   ENDFAIL
   return m;
}

void check(const Instance& in,int t) {
   const int n = (int)in.w.size();
   const auto exp = brute(in);
   // Domain consistency at the root.
   {
      Model m = build(in);
      if (exp.empty()) {
         if (!m.failed) {
            std::cout << "instance " << t << ": no solution, but posting succeeded" << std::endl;
            assert(false);
         }
      } else {
         assert(!m.failed);
         std::vector<std::set<int>> supp(n + 1);
         for (auto& s : exp)
            for (int i = 0;i <= n;i++) supp[i].insert(s[i]);
         for (int i = 0;i <= n;i++) {
            auto v = i < n ? m.x[i] : m.c;
            std::set<int> dom;
            for (int k = v->min();k <= v->max();k++)
               if (v->contains(k)) dom.insert(k);
            if (dom != supp[i]) {
               std::cout << "instance " << t << ": " << (i < n ? "x[" + std::to_string(i) + "]" : "c")
                         << " has " << dom.size() << " values, " << supp[i].size() << " supported" << std::endl;
               assert(false);
            }
         }
      }
      m.cp.dealloc();
   }
   // All solutions by search.
   {
      Model m = build(in);
      std::set<Sol> got;
      if (!m.failed) {
         std::vector<var<int>::Ptr> all(m.x);
         all.push_back(m.c);
         DFSearch search(m.cp,firstFail(m.cp,all));
         search.onSolution([&] {
            Sol s;
            for (auto& v : all) s.push_back(v->min());
            got.insert(s);
         });
         search.solve();
      }
      m.cp.dealloc();
      if (got != exp) {
         std::cout << "instance " << t << ": " << got.size() << " solutions, expected " << exp.size() << std::endl;
         assert(false);
      }
   }
}

int main() {
   unsigned seed = 7;
   auto rnd = [&seed](int k) { seed = seed * 1103515245u + 12345u; return (int)((seed >> 16) % (unsigned)k); };
   int nbSols = 0,nbEmpty = 0;
   for (int t = 0;t < 600;t++) {
      const bool big = t % 3 == 2;                  // weights spanning several 64-bit words
      const int n = 1 + rnd(big ? 9 : 11);
      Instance in;
      int total = 0;
      for (int i = 0;i < n;i++) {
         in.w.push_back(big ? rnd(150) : rnd(10));  // zero weights included
         total += in.w.back();
         const int r = rnd(6);
         in.dx.push_back(r == 0 ? std::vector<int>{0} : r == 1 ? std::vector<int>{1} : std::vector<int>{0,1});
      }
      // c: an interval, possibly past the total weight, with some holes
      const int lo = rnd(total + 2),hi = lo + rnd(total + 3);
      for (int v = lo;v <= hi;v++)
         if (rnd(4)) in.dc.push_back(v);
      if (in.dc.empty()) in.dc.push_back(lo);
      check(in,t);
      const int k = (int)brute(in).size();
      nbSols += k;
      nbEmpty += k == 0;
   }
   std::cout << "knapsack: 600 random instances OK (" << nbSols << " solutions, "
             << nbEmpty << " infeasible)" << std::endl;

   // Domain consistency on a fixed case: weights 3,5,7 and c in {8,12}.
   // 8 = 3+5 and 12 = 5+7, so x1 = 1 is forced while x0 and x2 stay free.
   {
      Instance in{{3,5,7},{{0,1},{0,1},{0,1}},{8,12}};
      Model m = build(in);
      assert(!m.failed && m.x[1]->isBound() && m.x[1]->min() == 1);
      assert(!m.x[0]->isBound() && !m.x[2]->isBound());
      m.cp.dealloc();
      std::cout << "knapsack: fixed case OK" << std::endl;
   }
   return 0;
}
