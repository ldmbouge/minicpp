// sport: port of Objective-CP's Clo/sport/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0). Clo/sportModel is the
// same model, and Clo/CardinalityTest is too, without the symmetry breaking
// on the dummy week.
//
// Sports league scheduling (CSPLib prob026): n teams (n even) play a round
// robin over n-1 weeks; each week is split into n/2 periods with one game
// each. Every pair of teams meets exactly once, every team plays once a week,
// and no team plays more than twice in the same period.
// Model: team[p][w][h] in 1..n (home h = 0, away h = 1) for p in periods and
// w in 1..n, where week n is a dummy week that makes every team play exactly
// twice per period; game[p][w] in 0..n^2 for the n-1 real weeks;
//  - table: (team[p][w][0], team[p][w][1], game[p][w]) is (i, j, (i-1)n+j-1)
//    for i < j, so the home team has the smaller number and the game id
//    identifies the pair;
//  - alldifferent (domain consistent) on all games (each pair meets once);
//  - alldifferent (domain consistent) on the teams of each week;
//  - cardinality (domain consistent): each team exactly twice per period,
//    dummy week included;
//  - team[p][n][0] < team[p][n][1] (symmetry breaking on the dummy week).
// Search: first solution; label the games, smallest domain first, then the
// teams, smallest domain first (objcp's labelArray orderedBy domsize).
//
// Usage:
//   sport [n (14)]

#include <iostream>
#include <iomanip>
#include <cstdlib>
#include <map>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"
#include "constraints/table.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   using V = std::vector<var<int>::Ptr>;
   const int n = argc > 1 ? atoi(argv[1]) : 14;
   if (n < 4 || n % 2 != 0) {
      std::cerr << "usage: " << argv[0] << " [n even, >= 4]\n";
      return 2;
   }
   const int P = n / 2;
   CPSolver::Ptr cp = makeSolver();
   // team[p][w][h], 0-based p and w (w = n-1 is the dummy week)
   std::vector<std::vector<V>> team(P, std::vector<V>(n, V(2)));
   std::vector<V> game(P, V(n - 1));
   V allteams, allgames;
   for (int p = 0; p < P; p++)
      for (int w = 0; w < n; w++)
         for (int h = 0; h < 2; h++)
            allteams.push_back(team[p][w][h] = makeIntVar(cp, 1, n));
   for (int p = 0; p < P; p++)
      for (int w = 0; w < n - 1; w++)
         allgames.push_back(game[p][w] = makeIntVar(cp, 0, n * n));

   std::vector<std::vector<int>> pairs;
   for (int i = 1; i <= n; i++)
      for (int j = i + 1; j <= n; j++)
         pairs.push_back({i, j, (i - 1) * n + j - 1});
   for (int w = 0; w < n - 1; w++)
      for (int p = 0; p < P; p++)
         cp->post(table(V{team[p][w][0], team[p][w][1], game[p][w]}, pairs));
   cp->post(allDifferentAC(allgames));
   for (int w = 0; w < n; w++) {
      V wk;
      for (int p = 0; p < P; p++)
         for (int h = 0; h < 2; h++)
            wk.push_back(team[p][w][h]);
      cp->post(allDifferentAC(wk));
   }
   std::map<int, int> twice;
   for (int t = 1; t <= n; t++)
      twice[t] = 2;
   for (int p = 0; p < P; p++) {
      V per;
      for (int w = 0; w < n; w++)
         for (int h = 0; h < 2; h++)
            per.push_back(team[p][w][h]);
      cp->post(cardinalityDC(per, twice, twice));
   }
   for (int p = 0; p < P; p++)
      cp->post(team[p][n - 1][0] < team[p][n - 1][1]);

   // Games first, then teams; smallest domain first, smallest value first.
   DFSearch search(cp, [cp, allgames, allteams]() -> Branches {
      for (const V* xs : {&allgames, &allteams}) {
         auto x = selectMin(*xs,
                            [](const auto& v) { return v->size() > 1; },
                            [](const auto& v) { return v->size(); });
         if (x) {
            const int v = x->min();
            return [cp, x, v] { cp->post(x == v); }
                 | [cp, x, v] { cp->post(x != v); };
         }
      }
      return Branches({});
   });
   search.onSolution([&] {
      std::cout << "Solution" << std::endl;
      for (int p = 0; p < P; p++) {
         for (int w = 0; w < n - 1; w++)
            std::cout << std::setw(2) << team[p][w][0]->min() << "-" << std::setw(2)
                      << team[p][w][1]->min() << " [" << std::setw(3) << game[p][w]->min() << "]  ";
         std::cout << "\n";
      }
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
