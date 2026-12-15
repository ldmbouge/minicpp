// bacp: port of Objective-CP's Clo/bacp/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Balanced Academic Curriculum Problem (CSPLib prob030), instance bacp8:
// assign 66 courses to 12 periods so that every prerequisite comes in an
// earlier period, every period has 5 or 6 courses, and the heaviest period
// load (in credits) is as small as possible.
// Model: x[c] in 0..11 is the period of course c (periods 1..12 in objcp);
// l[p] in 0..total credits is the load of period p;
//  - bin packing: l[p] == sum of credits[c] over the courses with x[c] == p;
//  - x[a] < x[b] for every prerequisite pair (a, b);
//  - cardinality (domain consistent): 5..6 courses per period;
//  - minimize max_p l[p].
// Search: as objcp. Pick the unbound course of smallest domain, ties broken
// by largest credits; try its periods ordered by (min load << 16) - (number
// of courses already placed there), i.e. the lightest period first, and the
// fuller one among equal loads.
//
// Usage:
//   bacp
// The optimum for bacp8 is 17.

#include <iostream>
#include <algorithm>
#include <functional>
#include <map>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int nbCourses = 66, nbPeriods = 12, nbPre = 65;
   const int prerequisites[2 * nbPre] = {
      7,1,8,2,8,6,10,5,11,5,11,6,12,7,13,8,13,11,14,3,16,9,17,10,17,11,18,10,18,11,
      19,8,19,11,20,9,21,10,23,17,23,18,24,13,24,19,26,13,26,23,30,9,32,9,33,27,
      34,17,35,9,35,17,35,18,37,20,37,30,37,35,38,33,39,35,41,9,41,17,41,18,43,20,
      44,16,45,38,46,37,47,42,48,34,48,35,49,30,49,32,50,43,51,33,53,47,54,50,55,43,
      55,38,56,51,57,39,57,34,58,28,59,55,61,48,61,55,62,31,63,48,65,59};
   const int minCard = 5, maxCard = 6;
   const std::vector<int> credits = {
      1,3,1,2,4,4,1,5,3,4,4,1,4,1,1,4,4,4,4,4,3,3,4,4,1,3,3,3,3,3,4,4,3,4,4,3,4,3,3,3,4,2,
      4,3,3,4,2,4,4,4,3,3,2,4,4,3,3,3,2,2,3,4,3,3,2,2};
   int totCredit = 0;
   for (int c : credits) totCredit += c;

   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, nbCourses, 0, nbPeriods - 1);
   auto l = intVarArray(cp, nbPeriods, 0, totCredit);
   auto obj = maximum(l);
   cp->post(binPacking(l, x, credits));
   // objcp's array lists (a, b) pairs and posts x[a] < x[b].
   for (int i = 0; i < nbPre; i++)
      cp->post(x[prerequisites[2 * i]] < x[prerequisites[2 * i + 1]]);
   std::map<int, int> low, up;
   for (int p = 0; p < nbPeriods; p++) {
      low[p] = minCard;
      up[p] = maxCard;
   }
   cp->post(cardinalityDC(x, low, up));

   DFSearch search(cp, [=]() -> Branches {
      int best = -1;
      for (int c = 0; c < nbCourses; c++) {
         if (x[c]->isBound()) continue;
         if (best < 0 || x[c]->size() < x[best]->size() ||
             (x[c]->size() == x[best]->size() && credits[c] > credits[best]))
            best = c;
      }
      if (best < 0)
         return Branches({});
      std::vector<int> cnt(nbPeriods, 0);
      for (int c = 0; c < nbCourses; c++)
         if (x[c]->isBound()) cnt[x[c]->min()]++;
      std::vector<int> periods;
      for (int p = 0; p < nbPeriods; p++)
         if (x[best]->contains(p)) periods.push_back(p);
      auto key = [&](int p) { return ((long long)l[p]->min() << 16) - cnt[p]; };
      std::stable_sort(periods.begin(), periods.end(), [&](int a, int b) { return key(a) < key(b); });
      auto xi = x[best];
      std::vector<std::function<void(void)>> alts;
      for (int p : periods)
         alts.push_back([cp, xi, p] { cp->post(xi == p); });
      return Branches(alts);
   });
   search.onSolution([&] {
      std::cout << "x = [";
      for (int c = 0; c < nbCourses; c++)
         std::cout << x[c]->min() + 1 << (c + 1 < nbCourses ? ',' : ']');
      std::cout << "\nl = [";
      for (int p = 0; p < nbPeriods; p++)
         std::cout << l[p]->min() << (p + 1 < nbPeriods ? ',' : ']');
      std::cout << "\tObjective: " << obj->min() << std::endl;
   });
   auto stat = search.optimize(minimize(obj));
   std::cout << stat << std::endl;
   return 0;
}
