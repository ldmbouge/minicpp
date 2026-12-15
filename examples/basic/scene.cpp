// scene: port of Objective-CP's Clo/scene/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Scene allocation (from Van Hentenryck's OPL book): schedule the shooting of
// 19 scenes over 5 days, at most 5 scenes a day. Every actor is paid a daily
// fee for each day on which at least one of their scenes is shot; minimize
// the total fees.
// Model: shoot[s] in 0..4 is the day of scene s;
//  - cardinality (domain consistent, as objcp's dc annotation): at most 5
//    scenes per day;
//  - works[a][d] <-> OR_{s in which[a]} (shoot[s] == d), as an isClause over
//    reified equalities;
//  - minimize sum_{a, d} fee[a] * works[a][d].
// Search: as objcp. Repeatedly pick the unbound scene minimizing
// (domain size << 20) - (sum of the fees of its actors), then try its days in
// increasing order, restricted to days <= 1 + the largest day already used
// (this breaks the symmetry between days).
//
// Usage:
//   scene [instance (data/scene/scene.txt)]
// The instance is objcp's data/scene.xml in plain text; see the file header.

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <map>
#include <vector>
#include <functional>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const char* path = argc > 1 ? argv[1] : "data/scene/scene.txt";
   std::ifstream in(path);
   if (!in) {
      std::cerr << "cannot open " << path << std::endl;
      return 2;
   }
   // Skip comment lines, then read the whitespace-separated rest.
   std::stringstream body;
   for (std::string line; std::getline(in, line);)
      if (line.empty() || line[0] != '#')
         body << line << '\n';
   int nbActors, nbScenes, nbDays, maxPerDay;
   body >> nbActors >> nbScenes >> nbDays >> maxPerDay;
   std::vector<std::string> name(nbActors);
   std::vector<int> fee(nbActors);
   for (int a = 0; a < nbActors; a++)
      body >> name[a] >> fee[a];
   std::vector<std::vector<int>> appears(nbScenes);     // actors of scene s
   std::vector<std::vector<int>> which(nbActors);       // scenes of actor a
   for (int s = 0; s < nbScenes; s++) {
      int k;
      body >> k;
      appears[s].resize(k);
      for (auto& a : appears[s]) {
         body >> a;
         which[a].push_back(s);
      }
   }
   if (!body) {
      std::cerr << "malformed instance " << path << std::endl;
      return 2;
   }

   CPSolver::Ptr cp = makeSolver();
   auto shoot = intVarArray(cp, nbScenes, 0, nbDays - 1);
   std::map<int, int> low, up;
   for (int d = 0; d < nbDays; d++) {
      low[d] = 0;
      up[d] = maxPerDay;
   }
   cp->post(cardinalityDC(shoot, low, up));

   std::vector<var<int>::Ptr> cost;
   for (int a = 0; a < nbActors; a++)
      for (int d = 0; d < nbDays; d++) {
         std::vector<var<bool>::Ptr> on;
         for (int s : which[a])
            on.push_back(isEqual(shoot[s], d));
         auto works = makeBoolVar(cp);
         cp->post(isClause(works, on));
         cost.push_back(works * fee[a]);
      }
   auto obj = sum(cost);

   std::vector<int> castFee(nbScenes, 0);
   for (int s = 0; s < nbScenes; s++)
      for (int a : appears[s])
         castFee[s] += fee[a];
   DFSearch search(cp, [=]() -> Branches {
      int best = -1;
      long long bestKey = 0;
      int mday = -1;
      for (int s = 0; s < nbScenes; s++) {
         if (shoot[s]->isBound()) {
            mday = std::max(mday, shoot[s]->min());
            continue;
         }
         const long long key = ((long long)shoot[s]->size() << 20) - castFee[s];
         if (best < 0 || key < bestKey) { best = s; bestKey = key; }
      }
      if (best < 0)
         return Branches({});
      auto x = shoot[best];
      std::vector<std::function<void(void)>> alts;
      for (int d = 0; d < nbDays && d <= mday + 1; d++)
         if (x->contains(d))
            alts.push_back([cp, x, d] { cp->post(x == d); });
      if (alts.empty())
         alts.push_back([] { failNow(); });
      return Branches(alts);
   });
   search.onSolution([&] {
      std::cout << "Sol:(" << obj->min() << ") [";
      for (int s = 0; s < nbScenes; s++)
         std::cout << shoot[s]->min() << (s + 1 < nbScenes ? "," : "]");
      std::cout << std::endl;
   });
   auto stat = search.optimize(minimize(obj));
   std::cout << stat << std::endl;
   return 0;
}
