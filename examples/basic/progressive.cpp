// progressive: port of Objective-CP's Clo/progressive/main.m (Copyright (c)
// 2015 NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// The progressive party problem (CSPLib prob013): at a yacht club party, 13
// of the 42 boats are hosts and the crews of the other 29 boats visit them
// over several periods. A guest crew never visits the same host twice, two
// guest crews meet at most once, and each host boat holds at most its
// capacity minus its own crew.
// Data: data/progressive/progressive.txt lists the 42 boats (id, capacity,
// crew size). One of six host configurations (objcp's config[1..6]) picks
// the 13 hosts.
// Model: boat[g][p] in 0..12 is the host of guest g in period p (1..13 in
// objcp);
//  - alldifferent (domain consistent) over the periods of each guest;
//  - for each pair of guests, sum_p (boat[g1][p] == boat[g2][p]) <= 1, with
//    isEqual(x, y) reifications;
//  - per period, bin packing of the crew sizes into the host capacities
//    (load[h][p] in 0..cap[h]), and objcp's redundant per-host form
//    sum_g crew[g] * (boat[g][p] == h) <= cap[h].
// Search: first solution, as objcp: period by period, guests in index order,
// each trying hosts in increasing order.
//
// Usage:
//   progressive [config 1..6 (1)] [periods (6)] [instance]

#include <iostream>
#include <iomanip>
#include <fstream>
#include <sstream>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   using V = std::vector<var<int>::Ptr>;
   const int choice = argc > 1 ? atoi(argv[1]) : 1;
   const int nbPeriods = argc > 2 ? atoi(argv[2]) : 6;
   const char* path = argc > 3 ? argv[3] : "data/progressive/progressive.txt";
   if (choice < 1 || choice > 6 || nbPeriods < 1) {
      std::cerr << "usage: " << argv[0] << " [config 1..6] [periods >= 1] [instance]\n";
      return 2;
   }
   // objcp's host configurations (boat ids)
   auto range = [](int a, int b) { std::set<int> s; for (int i = a; i <= b; i++) s.insert(i); return s; };
   std::vector<std::set<int>> config(7);
   config[1] = range(1, 12);  config[1].insert(16);
   config[2] = range(1, 13);
   config[3] = range(3, 13);  config[3].insert({1, 19});
   config[4] = range(3, 13);  config[4].insert({25, 26});
   config[5] = range(1, 11);  config[5].insert({19, 21});
   config[6] = range(1, 9);   config[6].insert({16, 17, 18, 19});

   std::ifstream in(path);
   if (!in) {
      std::cerr << "cannot open " << path << std::endl;
      return 2;
   }
   std::vector<int> cap, crew;     // host capacities (minus own crew), guest crew sizes
   for (std::string line; std::getline(in, line);) {
      if (line.empty() || line[0] == '#') continue;
      std::istringstream ls(line);
      int id, bcap, sz;
      if (!(ls >> id >> bcap >> sz)) continue;
      if (config[choice].count(id)) cap.push_back(bcap - sz);
      else crew.push_back(sz);
   }
   const int nbHosts = (int)cap.size(), nbGuests = (int)crew.size();
   std::cout << "hosts=" << nbHosts << " guests=" << nbGuests << " periods=" << nbPeriods << std::endl;

   CPSolver::Ptr cp = makeSolver();
   std::vector<V> boat(nbGuests, V(nbPeriods));
   for (int g = 0; g < nbGuests; g++)
      for (int p = 0; p < nbPeriods; p++)
         boat[g][p] = makeIntVar(cp, 0, nbHosts - 1);
   for (int g = 0; g < nbGuests; g++)
      cp->post(allDifferentAC(boat[g]));
   for (int g1 = 0; g1 < nbGuests; g1++)
      for (int g2 = g1 + 1; g2 < nbGuests; g2++) {
         std::vector<var<bool>::Ptr> meet;
         for (int p = 0; p < nbPeriods; p++)
            meet.push_back(isEqual(boat[g1][p], boat[g2][p]));
         cp->post(sum(meet) <= 1);
      }
   for (int p = 0; p < nbPeriods; p++) {
      V guests, load;
      for (int g = 0; g < nbGuests; g++)
         guests.push_back(boat[g][p]);
      for (int h = 0; h < nbHosts; h++)
         load.push_back(makeIntVar(cp, 0, cap[h]));
      cp->post(binPacking(load, guests, crew));
      for (int h = 0; h < nbHosts; h++) {
         V terms;
         for (int g = 0; g < nbGuests; g++)
            terms.push_back(isEqual(boat[g][p], h) * crew[g]);
         cp->post(sum(terms) <= cap[h]);
      }
   }

   DFSearch search(cp, [=]() -> Branches {
      for (int p = 0; p < nbPeriods; p++)
         for (int g = 0; g < nbGuests; g++) {
            auto x = boat[g][p];
            if (x->isBound()) continue;
            std::vector<std::function<void(void)>> alts;
            for (int h = 0; h < nbHosts; h++)
               if (x->contains(h))
                  alts.push_back([cp, x, h] { cp->post(x == h); });
            return Branches(alts);
         }
      return Branches({});
   });
   search.onSolution([&] {
      for (int p = 0; p < nbPeriods; p++) {
         std::cout << "p=" << std::setw(2) << p + 1 << " : ";
         for (int g = 0; g < nbGuests; g++)
            std::cout << std::setw(2) << boat[g][p]->min() + 1 << " ";
         std::cout << "\n";
      }
      // objcp's checks: capacities, no host twice, guests meet at most once
      for (int p = 0; p < nbPeriods; p++) {
         std::vector<int> use(nbHosts, 0);
         for (int g = 0; g < nbGuests; g++)
            use[boat[g][p]->min()] += crew[g];
         for (int h = 0; h < nbHosts; h++)
            if (use[h] > cap[h]) { std::cerr << "bad capacity\n"; std::exit(1); }
      }
      for (int g1 = 0; g1 < nbGuests; g1++) {
         for (int p1 = 0; p1 < nbPeriods; p1++)
            for (int p2 = p1 + 1; p2 < nbPeriods; p2++)
               if (boat[g1][p1]->min() == boat[g1][p2]->min()) { std::cerr << "host visited twice\n"; std::exit(1); }
         for (int g2 = g1 + 1; g2 < nbGuests; g2++) {
            int s = 0;
            for (int p = 0; p < nbPeriods; p++)
               s += boat[g1][p]->min() == boat[g2][p]->min();
            if (s > 1) { std::cerr << "guests meet twice\n"; std::exit(1); }
         }
      }
      std::cout << "all checks passed" << std::endl;
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
