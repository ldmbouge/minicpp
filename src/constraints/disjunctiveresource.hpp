#pragma once

#include <vector>
#include "core/intvar.hpp"
#include "core/acstr.hpp"

// A unary (disjunctive) resource, modelled after Objective-CP's
// ORTaskDisjunctive: tasks are first associated with the resource through
// add(), then posting the resource imposes the disjunctive requirements on
// exactly those tasks:
//   - a Disjunctive constraint (no two tasks overlap), and
//   - a TaskSequence over fresh successor variables (see successors()).
//
//   auto machines = Factory::disjunctiveArray(cp, nbMachines);
//   machines[m]->add(start, duration);   // for every task on machine m
//   for (auto& d : machines) cp->post(d);
//
// The resource also offers the slack measures of Objective-CP's
// CPTaskDisjunctive, used to order resources during search.
/**
 * @brief Disjunctive resource: the tasks do not overlap in time.
 * @gccat{disjunctive}
 */
class DisjunctiveResource : public Constraint {
   CPSolver::Ptr              _cp;
   std::vector<var<int>::Ptr> _start;
   std::vector<int>           _dur;
   std::vector<var<int>::Ptr> _succ;   // empty until posted
   bool                       _posted;
   // Working memory of localSlack(), called by search heuristics at every node:
   // sized on first use, never reallocated after (the task set is fixed once posted).
   mutable std::vector<int>   _e;       ///< est of each task (working memory of localSlack)
   mutable std::vector<int>   _l;       ///< lct of each task (working memory of localSlack)
   mutable std::vector<int>   _byEst;   ///< tasks by increasing est (working memory of localSlack)
   mutable std::vector<int>   _byLct;   ///< tasks by increasing lct (working memory of localSlack)
public:
   typedef handle_ptr<DisjunctiveResource> Ptr;
   DisjunctiveResource(CPSolver::Ptr cp)
      : Constraint(cp), _cp(cp), _posted(false) {}

   // Associates a task with this resource. Only allowed before posting.
   void add(var<int>::Ptr start, int duration);
   // Creates the successor variables and posts Disjunctive + TaskSequence.
   void post() override;
   void propagate() override {}

   int  size() const                                    { return (int)_start.size(); }
   var<int>::Ptr start(int k) const                     { return _start[k]; }
   int  duration(int k) const                           { return _dur[k]; }
   int  est(int k) const                                { return _start[k]->min(); }
   int  ect(int k) const                                { return _start[k]->min() + _dur[k]; }
   int  lst(int k) const                                { return _start[k]->max(); }
   int  lct(int k) const                                { return _start[k]->max() + _dur[k]; }
   std::vector<var<int>::Ptr> const& starts() const     { return _start; }
   std::vector<int> const&           durations() const  { return _dur; }

   // Successor model (valid once posted): nodes 0 (source), 1..size() (task
   // k-1 is node k) and size()+1 (sink); successors()[k] is the node after k.
   std::vector<var<int>::Ptr> const& successors() const { return _succ; }
   // True when the successor path from the source reaches the sink.
   bool isSequenced() const;
   // First node on the path from the source whose successor is unbound,
   // or -1 when the resource is sequenced.
   int  frontier() const;

   // Slack measures from CPTaskDisjunctive (getGlobalSlack / getLocalSlack).
   // Tasks with zero duration are ignored; only unfixed tasks bound the windows.
   /**
    * The global slack (objcp's getGlobalSlack): lctMax - estMin - len, where [estMin, lctMax)
    * is the smallest window holding every unfixed task and len is the total duration of
    * all the tasks.
    * @return the global slack, or INT_MAX when no task is unfixed (objcp computes
    *         MININT - MAXINT - len there, a signed overflow)
    */
   int globalSlack() const;
   /**
    * The local slack (objcp's getLocalSlack): for each unfixed task i, scan the tasks j by
    * increasing lct with est(i) < lct(j); len accumulates the durations of those with
    * est(j) >= est(i), and each unfixed j gives lct(j) - len. The result is the smallest
    * such value. As in objcp, est(i) is not subtracted (it is commented out there), so
    * this is not the width of the window [est(i), lct(j)) minus len.
    * Called by the jobshop heuristics at every node: it reuses member working memory and
    * allocates nothing after its first call.
    * @return the smallest value, or INT_MAX when no task is unfixed
    */
   int localSlack() const;
};

namespace Factory {
   inline DisjunctiveResource::Ptr disjunctiveResource(CPSolver::Ptr cp) {
      return new (cp) DisjunctiveResource(cp);
   }
   inline std::vector<DisjunctiveResource::Ptr> disjunctiveArray(CPSolver::Ptr cp, int n) {
      std::vector<DisjunctiveResource::Ptr> a;
      for (int i = 0; i < n; i++) a.push_back(disjunctiveResource(cp));
      return a;
   }
}
