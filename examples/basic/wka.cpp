// wka: port of Objective-CP's Clo/wka/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// "Who killed Agatha?" (Dreadsbury Mansion puzzle, TPTP PUZ001). Agatha,
// the butler and Charles live in the mansion; someone in it killed Agatha.
//  - a killer always hates, and is never richer than, the victim;
//  - Charles hates no one that Agatha hates;
//  - Agatha hates everybody except the butler;
//  - the butler hates everyone not richer than Agatha, and everyone Agatha
//    hates;
//  - no one hates everyone.
// Model (people 1 = Agatha, 2 = butler, 3 = Charles; hates and richer are
// 0/1 matrices, stored 0-based):
//  - hates[killer][victim] == 1, richer[killer][victim] == 0, as element
//    constraints over the flattened matrices indexed by 3*killer + victim - 4;
//  - richer[i][i] == 0 and, for i != j, richer[i][j] == (richer[j][i] == 0),
//    i.e. richer[i][j] + richer[j][i] == 1;
//  - hates[a][i] => !hates[c][i]; !richer[i][a] => hates[b][i];
//    hates[a][i] => hates[b][i]; sum_j hates[i][j] <= 2;
//  - hates[a][c] = hates[a][a] = 1, hates[a][b] = 0, victim == Agatha.
// Search: all solutions, labelling killer, victim, hates, richer in that
// order (objcp labels [model intVars], the variables in creation order).
//
// Usage:
//   wka

#include <iostream>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int agatha = 0, butler = 1, charles = 2;
   const char* name[] = {"Agatha", "the butler", "Charles"};

   CPSolver::Ptr cp = makeSolver();
   auto killer = makeIntVar(cp, 1, 3);
   auto victim = makeIntVar(cp, 1, 3);
   auto hates = intVarMatrix(cp, 3, 3, 0, 1);
   auto richer = intVarMatrix(cp, 3, 3, 0, 1);

   auto idx = makeIntVar(cp, 0, 8);                  // 3*(killer-1) + (victim-1)
   cp->post(sum(std::vector<var<int>::Ptr>{killer * 3, victim, -idx}, 4));
   cp->post(elementVar(hates.flat(), idx) == 1);
   cp->post(elementVar(richer.flat(), idx) == 0);

   for (int i = 0; i < 3; i++) {
      cp->post(richer[i][i] == 0);
      for (int j = i + 1; j < 3; j++)
         cp->post(sum(std::vector<var<int>::Ptr>{richer[i][j], richer[j][i]}, 1));
   }
   for (int i = 0; i < 3; i++) {
      cp->post(hates[agatha][i] + hates[charles][i] <= 1);
      cp->post(richer[i][agatha] + hates[butler][i] >= 1);
      cp->post(hates[agatha][i] <= hates[butler][i]);
      cp->post(sum({hates[i][0], hates[i][1], hates[i][2]}) <= 2);
   }
   cp->post(hates[agatha][charles] == 1);
   cp->post(hates[agatha][agatha] == 1);
   cp->post(hates[agatha][butler] == 0);
   cp->post(victim == agatha + 1);

   std::vector<var<int>::Ptr> all = {killer, victim};
   for (auto& v : hates.flat()) all.push_back(v);
   for (auto& v : richer.flat()) all.push_back(v);
   DFSearch search(cp, [cp, all]() -> Branches {
      for (const auto& x : all)
         if (!x->isBound()) {
            const int v = x->min();
            return [cp, x, v] { cp->post(x == v); }
                 | [cp, x, v] { cp->post(x != v); };
         }
      return Branches({});
   });
   search.onSolution([&] {
      std::cout << "Solution: Victim: " << name[victim->min() - 1]
                << " Killer: " << name[killer->min() - 1] << std::endl;
   });
   auto stat = search.solve();
   std::cout << stat << std::endl;
   return 0;
}
