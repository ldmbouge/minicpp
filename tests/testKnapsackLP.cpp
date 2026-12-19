// KnapsackLPBound tests (Factory::knapsackLPBound): the Dantzig bound of each row of a
// multi-dimensional 0/1 knapsack on obj = sum_j p_j x_j, with fixing.
// Seeded random instances (8..12 items, 1..3 rows), checked against brute force:
//  - maximizing with the bounds reaches the brute-force optimum (as without them);
//  - with obj >= T for a random threshold T, search enumerates exactly the brute-force
//    solutions: every bound and fixing deduction is sound;
//  - the bounds do prune (fewer nodes in total than without them).
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <random>
#include <set>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

using namespace Factory;

struct Instance {
   int n, m;
   std::vector<int> p, b;
   std::vector<std::vector<int>> w;   // w[i][j]: weight of item j in row i
};

Instance randomInstance(std::mt19937& rng) {
   Instance in;
   in.n = 8 + rng() % 5;
   in.m = 1 + rng() % 3;
   in.p.resize(in.n);
   for (auto& pj : in.p) pj = 1 + rng() % 40;
   in.w.assign(in.m,std::vector<int>(in.n));
   in.b.resize(in.m);
   for (int i = 0; i < in.m; i++) {
      int tot = 0;
      for (auto& wij : in.w[i]) { wij = rng() % 25; tot += wij; }   // zero weights included
      in.b[i] = tot / (2 + rng() % 2);
   }
   return in;
}

// all feasible 0/1 vectors with profit >= T (as profit, then x)
std::set<std::vector<int>> brute(const Instance& in,int T,int& opt) {
   std::set<std::vector<int>> sols;
   opt = -1;
   for (int code = 0; code < (1 << in.n); code++) {
      int prof = 0;
      bool ok = true;
      for (int i = 0; i < in.m && ok; i++) {
         int load = 0;
         for (int j = 0; j < in.n; j++) load += ((code >> j) & 1) * in.w[i][j];
         ok = load <= in.b[i];
      }
      if (!ok) continue;
      std::vector<int> s(in.n);
      for (int j = 0; j < in.n; j++) {
         s[j] = (code >> j) & 1;
         prof += s[j] * in.p[j];
      }
      opt = std::max(opt,prof);
      if (prof >= T) sols.insert(s);
   }
   return sols;
}

struct Model {
   CPSolver::Ptr cp;
   std::vector<var<int>::Ptr> x;
   var<int>::Ptr obj;
};

Model build(const Instance& in,bool lp) {
   Model md;
   md.cp = makeSolver();
   for (int j = 0; j < in.n; j++) md.x.push_back(makeIntVar(md.cp,0,1));
   std::vector<var<int>::Ptr> prof;
   for (int j = 0; j < in.n; j++) prof.push_back(md.x[j] * in.p[j]);
   md.obj = sum(prof);
   for (int i = 0; i < in.m; i++)
      md.cp->post(knapsack(md.x,in.w[i],makeIntVar(md.cp,0,in.b[i])));
   if (lp)
      for (int i = 0; i < in.m; i++)
         md.cp->post(knapsackLPBound(md.x,in.p,in.w[i],in.b[i],md.obj));
   return md;
}

int main() {
   std::mt19937 rng(20261215);
   const int nbInst = 300;
   long nodesLP = 0, nodesPlain = 0, nbSols = 0;
   for (int t = 0; t < nbInst; t++) {
      Instance in = randomInstance(rng);
      int opt;
      brute(in,0,opt);
      // 1. optimum, with and without the bounds
      for (bool lp : {false,true}) {
         Model md = build(in,lp);
         DFSearch search(md.cp,firstFail(md.cp,md.x));
         int best = -1;
         search.onSolution([&] { best = md.obj->min(); });
         auto st = search.optimize(maximize(md.obj));
         if (best != opt) {
            std::cerr << "instance " << t << (lp ? " with" : " without") << " LP bounds: best "
                      << best << " != optimum " << opt << std::endl;
            assert(false);
         }
         (lp ? nodesLP : nodesPlain) += st.numberOfNodes();
      }
      // 2. every solution with profit >= T, under the bounds (exercises the fixing)
      const int T = opt <= 0 ? 0 : (int)(rng() % (opt + 1));
      int dummy;
      auto expected = brute(in,T,dummy);
      Model md = build(in,true);
      std::set<std::vector<int>> found;
      bool rootFailed = false;
      TRYFAIL
         md.cp->post(md.obj >= T);
      ONFAIL
         rootFailed = true;
      ENDFAIL
      if (!rootFailed) {
         DFSearch search(md.cp,firstFail(md.cp,md.x));
         search.onSolution([&] {
            std::vector<int> s;
            for (auto& xj : md.x) s.push_back(xj->min());
            assert(!found.count(s));
            found.insert(s);
         });
         search.solve();
      }
      if (found != expected) {
         std::cerr << "instance " << t << ", T = " << T << ": " << found.size() << " solutions, "
                   << expected.size() << " expected" << std::endl;
         assert(false);
      }
      nbSols += expected.size();
   }
   std::cout << "testKnapsackLP: " << nbInst << " instances, " << nbSols << " solutions above T; "
             << "optimization nodes " << nodesPlain << " plain, " << nodesLP << " with LP bounds" << std::endl;
   assert(nodesLP < nodesPlain);
   std::cout << "testKnapsackLP: all passed" << std::endl;
   return 0;
}
