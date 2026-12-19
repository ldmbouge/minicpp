// vmconfig: port of Objective-CP's Clo/VMConfig/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Virtual machine configuration: place 512 software modules on 64 hosts.
// Module i needs (i mod 16 + 1) * 2 units of RAM; the RAM used on host h must
// lie in [c(h) + 16, c(h) + 96] with c(h) = ((h+1)/8 + 1) * 16 (integer
// division), i.e. a minimum use and a capacity that grow with h.
// Model: module[i] in 0..63 is the host of module i, hostRAM[h] its load,
// linked by one bin-packing constraint.
// Search: first solution, labelling the modules in order, smallest host
// first (objcp's labelArray).
//
// Usage:
//   vmconfig

#include <iostream>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int nbMods = 512, nbHosts = 64;
   CPSolver::Ptr cp = makeSolver();
   auto modules = intVarArray(cp, nbMods, 0, nbHosts - 1);
   auto hostRAM = intVarArray(cp, nbHosts, [cp](int h) {
      const int c = (((h + 1) / 8) + 1) * 16;
      return makeIntVar(cp, c + 16, c + 96);
   });
   std::vector<int> modRAM(nbMods);
   for (int i = 0; i < nbMods; i++)
      modRAM[i] = (i % 16 + 1) * 2;
   cp->post(binPacking(hostRAM, modules, modRAM));

   DFSearch search(cp, [cp, modules]() -> Branches {
      for (const auto& m : modules)
         if (!m->isBound()) {
            const int v = m->min();
            return [cp, m, v] { cp->post(m == v); }
                 | [cp, m, v] { cp->post(m != v); };
         }
      return Branches({});
   });
   search.onSolution([&] {
      std::cout << "VM Assignments: [";
      for (int i = 0; i < nbMods; i++)
         std::cout << modules[i]->min() << (i + 1 < nbMods ? ", " : "]\n");
      std::cout << "VM Resource Usage: [";
      for (int h = 0; h < nbHosts; h++)
         std::cout << hostRAM[h]->min() << (h + 1 < nbHosts ? ", " : "]\n");
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
