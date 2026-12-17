// CumulativeMetal must compute exactly the bounds of Cumulative, or fail when it does: on the
// GPU (threshold 0) as well as on the CPU. Random activities, some of them fixed, some without
// demand or duration, with all or only a few of them changed since the last choice point.

#undef NDEBUG   // keep asserts in Release builds

#include <cassert>
#include <climits>
#include <iostream>
#include <random>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "constraints/cumulative.hpp"

#if ENABLE_METAL
#include "constraints/cumulative_metal.hpp"

static int uniform(std::mt19937& rng, int low, int high)
{
   return std::uniform_int_distribution<int>(low, high)(rng);
}

// Returns whether the propagation fails.
static bool propagateFails(Constraint::Ptr c)
{
   volatile bool failed = false;
   TRYFAIL
      c->propagate();
   ONFAIL
      failed = true;
   ENDFAIL
   return failed;
}

// Tightens the activity i in the same way in all the copies of the variables.
static void tighten(std::mt19937& rng, std::vector<std::vector<var<int>::Ptr>>& copies, int i)
{
   int const low = copies[0][i]->min();
   int const high = copies[0][i]->max();
   int const newLow = uniform(rng, low, high);
   int const newHigh = uniform(rng, 0, 3) == 0 ? newLow : uniform(rng, newLow, high);
   for (auto& x : copies)
      x[i]->updateBounds(newLow, newHigh);
}

struct Outcome {
   int failed = 0;
   int filtered = 0;
   int unchanged = 0;
};

static void compare(std::mt19937& rng, Outcome& outcome)
{
   CPSolver::Ptr cp = Factory::makeSolver();
   int const n = uniform(rng, 2, 130);
   int const c = uniform(rng, 1, 30);
   int const horizon = uniform(rng, 10, 12 * n);
   std::vector<int> p(n);
   std::vector<int> h(n);
   for (int i = 0; i < n; i += 1) {
      p[i] = uniform(rng, 0, 5) == 0 ? 0 : uniform(rng, 1, 10);
      h[i] = uniform(rng, 0, 3) == 0 ? 0 : uniform(rng, 1, std::min(c, 10));
   }
   // x[0] for Cumulative, x[1] for the GPU, x[2] for the CPU path of CumulativeMetal
   std::vector<std::vector<var<int>::Ptr>> x(3);
   for (auto& copy : x) {
      for (int i = 0; i < n; i += 1)
         copy.push_back(Factory::makeIntVar(cp, 0, horizon));
   }
   Constraint::Ptr const reference = new (cp) Cumulative(x[0], p, h, c);
   Constraint::Ptr const onGPU = new (cp) CumulativeMetal(x[1], p, h, c);
   Constraint::Ptr const onCPU = new (cp) CumulativeMetal(x[2], p, h, c);
   auto sm = cp->getStateManager();
   sm->saveState();
   for (int level = 0; level < 12; level += 1) {
      int const nbTightened = uniform(rng, 0, 2) == 0 ? n : uniform(rng, 1, 3);
      for (int t = 0; t < nbTightened; t += 1)
         tighten(rng, x, nbTightened == n ? t : uniform(rng, 0, n - 1));
      std::vector<std::pair<int,int>> before;
      for (auto const& v : x[0])
         before.emplace_back(v->min(), v->max());

      bool const failed = propagateFails(reference);
      CumulativeMetal::setCpuThreshold(0);
      bool const failedGPU = propagateFails(onGPU);
      CumulativeMetal::setCpuThreshold(LONG_MAX);
      bool const failedCPU = propagateFails(onCPU);
      assert(failedGPU == failed);
      assert(failedCPU == failed);
      if (failed) {
         outcome.failed += 1;
         break;
      }
      bool filtered = false;
      for (int i = 0; i < n; i += 1) {
         assert(x[1][i]->min() == x[0][i]->min() and x[1][i]->max() == x[0][i]->max());
         assert(x[2][i]->min() == x[0][i]->min() and x[2][i]->max() == x[0][i]->max());
         filtered = filtered or before[i] != std::make_pair(x[0][i]->min(), x[0][i]->max());
      }
      outcome.filtered += filtered;
      outcome.unchanged += not filtered;
      sm->saveState();
   }
   cp.dealloc();
}

int main()
{
   if (not CumulativeMetal::available()) {
      std::cout << "No Metal GPU: nothing to test" << std::endl;
      return 0;
   }
   std::mt19937 rng(42);
   Outcome outcome;
   for (int round = 0; round < 1500; round += 1)
      compare(rng, outcome);
   std::cout << "failures = " << outcome.failed << ", filtered = " << outcome.filtered
             << ", unchanged = " << outcome.unchanged << std::endl;
   // All three outcomes must have been exercised.
   assert(outcome.failed > 100);
   assert(outcome.filtered > 100);
   assert(outcome.unchanged > 100);
   return 0;
}
#else
int main()
{
   std::cout << "Not a Metal build: nothing to test" << std::endl;
   return 0;
}
#endif
