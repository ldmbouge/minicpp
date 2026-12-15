/*
 * mini-cp is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License  v3
 * as published by the Free Software Foundation.
 *
 * mini-cp is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY.
 * See the GNU Lesser General Public License  for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with mini-cp. If not, see http://www.gnu.org/licenses/lgpl-3.0.en.html
 *
 * Copyright (c)  2018. by Laurent Michel, Pierre Schaus, Pascal Van Hentenryck
 */

#ifndef __SEARCH_H
#define __SEARCH_H

#include <vector>
#include <initializer_list>
#include <functional>
#include <iostream>
#include <iomanip>
#include <queue>
#include <optional>
#include <memory>
#include <type_traits>

#include "solver.hpp"
#include "constraint.hpp"
#include "util/RuntimeMonitor.hpp"
#include "commandList.hpp"
#include "util/utils.hpp"
#include <cassert>

class Branches {
   std::vector<std::function<void(void)>>         _alts;
   std::function<std::function<void(void)>(void)> _next;   // set only for unbounded Branches
public:
   Branches(const Branches& b) : _alts(std::move(b._alts)), _next(b._next) {}
   Branches(std::vector<std::function<void(void)>> alts) : _alts(alts) {}
   Branches(std::initializer_list<std::function<void(void)>> alts) { _alts.insert(_alts.begin(),alts.begin(),alts.end());}
   ~Branches() {}
   std::vector<std::function<void(void)>>::iterator begin() { return _alts.begin();}
   std::vector<std::function<void(void)>>::iterator end()   { return _alts.end();}
   size_t size() const { return _alts.size();}
   /**
    * Branches whose alternatives are produced on demand: DFS calls next() for
    * each alternative and stops when it returns an empty function (or when the
    * search limit is reached). Used by repeat(...), whose series has no bound.
    */
   // An unbounded Branches holds one placeholder alternative, so that the
   // combinators' "done" test (size() == 0) correctly sees it as non-empty.
   // DFS never runs the placeholder: it pulls alternatives with next() instead.
   static Branches unbounded(std::function<std::function<void(void)>(void)> next) {
      Branches b(std::vector<std::function<void(void)>>{ [] { failNow(); } });
      b._next = std::move(next);
      return b;
   }
   bool isUnbounded() const { return (bool)_next;}
   std::function<void(void)> next() { return _next();}
};

/*
class Chooser {
   std::function<Branches(void)> _sel;
public:
   Chooser(std::function<Branches(void)> sel) : _sel(sel) {}
   Branches operator()() { return _sel();}
};
*/

class SearchStatistics {
protected:
   int nodes;
   int solutions;
   int failures;
   int intVariables;
   int boolVariables;
   int propagators;
   unsigned long long propagations;
   RuntimeMonitor::HRClock _startTime;
   RuntimeMonitor::HRClock _initTime;
   RuntimeMonitor::HRClock _solveTime;
   bool completed;

public:
   SearchStatistics() :
      nodes(0),
      solutions(0),
      failures(0),
      intVariables(0),
      boolVariables(0),
      propagators(0),
      propagations(0),
      completed(true)
   {
      _initTime = _startTime = RuntimeMonitor::now();
   }
   void incrFailures()  noexcept {failures += 1; extern int __nbf; __nbf = failures; }
   void incrNodes()     noexcept {nodes += 1; extern int __nbn; __nbn = nodes;}
   void incrSolutions() noexcept {solutions += 1;}
   void setIntVars(int count) noexcept { intVariables = count;}
   void setBoolVars(int count) noexcept { boolVariables = count;}
   void setPropagators(int count) noexcept {propagators = count;}
   void setInitTime() noexcept { _initTime = RuntimeMonitor::now();}
   void setSolveTime() noexcept { _solveTime = RuntimeMonitor::now();}
   void setPropagations(unsigned long long p) noexcept {propagations = p;}
   void setNotCompleted() noexcept { completed = false;}
   bool getCompleted() noexcept {return completed;}
   int getSolutions() const noexcept {return solutions;}
   int numberOfSolutions() const noexcept {return solutions;}
   int numberOfFailures() const noexcept { return failures;}
   int numberOfNodes() const noexcept { return nodes;}
   // Counters of a scoped limit (leaves the global __nbn/__nbf alone).
   void countScoped(int dNodes, int dFailures, int dSolutions) noexcept {
      nodes += dNodes; failures += dFailures; solutions += dSolutions;
   }
   RuntimeMonitor::HRClock getStartTime() const noexcept {return _startTime;}
   RuntimeMonitor::HRClock startTime() const noexcept {return _startTime;}
   friend std::ostream& operator<<(std::ostream& os,const SearchStatistics& ss) {
      return os
         << std::fixed << std::setprecision(3)
         << "Init Time = " << RuntimeMonitor::elapsedSeconds(ss._startTime, ss._initTime) << std::endl
         << "Solve Time = " << RuntimeMonitor::elapsedSeconds(ss._initTime, ss._solveTime) << std::endl
         << "Solutions = " << ss.solutions << std::endl
         << "Variables = " << ss.intVariables + ss.boolVariables << std::endl
         << "Constraints = " << ss.propagators << std::endl
         << "Propagations = " << ss.propagations << std::endl
         << "Nodes = " << ss.nodes << std::endl
         << "Failures = " << ss.failures << std::endl;
   }
};

typedef std::function<bool(const SearchStatistics&)> Limit;

class DFSearch {
   StateManager::Ptr                      _sm;
   CPSolver::Ptr                          _cp;
   std::function<Branches(void)>   _branching;
   std::vector<std::function<void(void)>>    _solutionListeners;
   std::vector<std::function<void(void)>>    _failureListeners;
   // Objectives whose tighten() is already a solution listener. optimize can be
   // called many times on the same objective (restarts, LNS): the listener must be
   // registered once, not once per call.
   std::vector<Objective::Ptr>               _tightened;
   void tightenOnSolution(Objective::Ptr obj) {
      for(const auto& o : _tightened)
         if (o == obj) return;
      _tightened.push_back(obj);
      onSolution([obj] { obj->tighten();});
   }
   void dfs(SearchStatistics& stats,const Limit& limit);
   void dfsUnbounded(Branches& branches,SearchStatistics& stats,const Limit& limit);
public:
   DFSearch(CPSolver::Ptr cp,std::function<Branches(void)>&& b)
      : _sm(cp->getStateManager()),_cp(cp),_branching(std::move(b)) {
      _sm->enable();
   }
   // DFSearch(StateManager::Ptr sm,std::function<Branches(void)>&& b)
   //    : _sm(sm),_branching(std::move(b)) {
   //    _sm->enable();
   // }
   template <class B> void onSolution(B c) { _solutionListeners.emplace_back(std::move(c));}
   template <class B> void onFailure(B c)  { _failureListeners.emplace_back(std::move(c));}
   void notifySolution() { for_each(_solutionListeners.begin(),_solutionListeners.end(),[](std::function<void(void)>& c) { c();});}
   void notifyFailure()  { for_each(_failureListeners.begin(),_failureListeners.end(),[](std::function<void(void)>& c) { c();});}
   SearchStatistics solve(SearchStatistics& stat,Limit limit);
   SearchStatistics solve(Limit limit);
   SearchStatistics solve();
   SearchStatistics solveSubjectTo(Limit limit,std::function<void(void)> subjectTo);
   SearchStatistics optimize(Objective::Ptr obj,SearchStatistics& stat,Limit limit);
   SearchStatistics optimize(Objective::Ptr obj,SearchStatistics& stat);
   SearchStatistics optimize(Objective::Ptr obj,Limit limit);
   SearchStatistics optimize(Objective::Ptr obj);
   SearchStatistics optimizeSubjectTo(Objective::Ptr obj,Limit limit,std::function<void(void)> subjectTo);
};

class BFSNode {
public:
   std::shared_ptr<Checkpoint> _checkpoint;
   int _objectiveValue;
   int _depth;
   BFSNode() { }
   BFSNode(std::shared_ptr<Checkpoint> checkpoint, int objectiveValue, int depth)
      : _checkpoint(checkpoint), _objectiveValue(objectiveValue), _depth(depth) { }
};

struct BFSNodeCompare
{
   bool _minimize;
   BFSNodeCompare(bool minimize = 0) : _minimize(minimize) {}
   bool operator()(const BFSNode& lhs, const BFSNode& rhs) const {
      return (_minimize ? lhs._objectiveValue > rhs._objectiveValue : lhs._objectiveValue < rhs._objectiveValue) || (lhs._objectiveValue == rhs._objectiveValue && lhs._depth < rhs._depth);
   }
};

class BFSearch {
   Trailer::Ptr                      _sm;
   CPSemSolver::Ptr                          _cp;
   std::function<Branches(void)>   _branching;
   std::vector<std::function<void(void)>>    _solutionListeners;
   std::vector<std::function<void(void)>>    _failureListeners;
   // Objectives whose tighten() is already a solution listener. optimize can be
   // called many times on the same objective (restarts, LNS): the listener must be
   // registered once, not once per call.
   std::vector<Objective::Ptr>               _tightened;
   void tightenOnSolution(Objective::Ptr obj) {
      for(const auto& o : _tightened)
         if (o == obj) return;
      _tightened.push_back(obj);
      onSolution([obj] { obj->tighten();});
   }
   Objective::Ptr _objective;
   void bfs(SearchStatistics& stats,const Limit& limit);
   std::shared_ptr<Checkpoint> _before;
public:
   BFSearch(CPSemSolver::Ptr cp,std::function<Branches(void)>&& b)
      : _sm(cp->getStateManager()),_cp(cp),_branching(std::move(b)) {
      _sm->enable();
   }
   SearchStatistics solve(SearchStatistics& stat,Limit limit);
   SearchStatistics solve(Limit limit);
   SearchStatistics solve();
   template <class B> void onSolution(B c) { _solutionListeners.emplace_back(std::move(c));}
   template <class B> void onFailure(B c)  { _failureListeners.emplace_back(std::move(c));}
   void notifySolution() { for_each(_solutionListeners.begin(),_solutionListeners.end(),[](std::function<void(void)>& c) { c();});}
   void notifyFailure()  { for_each(_failureListeners.begin(),_failureListeners.end(),[](std::function<void(void)>& c) { c();});}
   SearchStatistics optimize(Objective::Ptr obj,SearchStatistics& stat,Limit limit);
   SearchStatistics optimize(Objective::Ptr obj,SearchStatistics& stat);
   SearchStatistics optimize(Objective::Ptr obj,Limit limit);
   SearchStatistics optimize(Objective::Ptr obj);
};

template<class B>
std::function<Branches(void)> land(std::initializer_list<B> allB) {
   std::vector<B> vec(allB);
   return land(vec);
}

template<class B>
std::function<Branches(void)> land(std::vector<B> vec)
{
   return [vec]()
   {
      for(size_t i = 0; i < vec.size(); i += 1)
         {
            auto br = vec[i]();
            if (br.size() != 0)
               return br;
         }
      return Branches({});
   };
}

/**
 * Variadic land: land(b1, b2, ..., bn) for any callables `void -> Branches`
 * (std::function, lambdas, the result of forall(...), ...). Same meaning as
 * land({b1, ..., bn}): at each node, the first b_i that produces branches
 * wins. Unlike the initializer-list form, the arguments need not share a
 * type, so lambdas can be passed directly.
 */
template <class B, class... Bs,
          std::enable_if_t<std::is_invocable_r_v<Branches, B&> &&
                           (std::is_invocable_r_v<Branches, Bs&> && ...), int> = 0>
std::function<Branches(void)> land(B b, Bs... bs)
{
   std::vector<std::function<Branches(void)>> vec {
      std::function<Branches(void)>(std::move(b)),
      std::function<Branches(void)>(std::move(bs))...
   };
   return land(std::move(vec));
}

inline Branches operator|(std::function<void(void)> b0, std::function<void(void)> b1) {
   return Branches({ b0,b1 });
}

namespace detail {
   /**
    * Shared implementation of the scoped limits (limitFailures, limitTime).
    * The scope is the subtree below the first node where the closure runs.
    * Entering it starts the scope's own statistics and registers the limit
    * with the solver, so that repeat(...) sees it. `lim` is an ordinary Limit,
    * evaluated on the scope's statistics: every alternative that body returns
    * is wrapped, so its try and its failure are counted exactly when they
    * happen inside the scope (as objcp's limitFailures counts the failed tries
    * in its scope), and a completed body counts as a solution. Failures
    * elsewhere (after body completed, or in what follows the scope in a land)
    * are never seen. A solution the objective rejects fails in dfs, outside
    * any try, so it does not count either. Once the limit holds, every remaining
    * node of the scope fails and the search resumes outside the scope (the search-wide Limit given to solve/optimize,
    * in contrast, stops the whole search). Once body is done in a subtree, the
    * limit no longer applies there. The scope markers are trailed, so leaving
    * and re-entering the scope (e.g., the next LNS iteration) starts afresh.
    * Named detail::limit because solve/optimize call their Limit parameter
    * `limit`, which would hide a global function of that name.
    */
   template <class Body>
   std::function<Branches(void)> limit(CPSolver::Ptr cp, Limit lim, Body body)
   {
      class State {
         trail<bool>      _entered;    // this subtree is inside the scope
         trail<bool>      _done;       // body completed in this subtree
         SearchStatistics _scoped;     // tries, failures, solutions in the scope; clock from entry
      public:
         State(Trailer::Ptr sm) : _entered(sm, false), _done(sm, false) {}
         bool isEntered() const { return _entered; }
         bool isDone() const { return _done; }
         void enter()        { _entered = true; _scoped = SearchStatistics(); }
         void complete()     { _done = true; _scoped.countScoped(0, 0, 1); }
         void countTry()     { _scoped.countScoped(1, 0, 0); }
         void countFailure() { _scoped.countScoped(0, 1, 0); }
         bool isExceeded(const Limit& lim) const { return !_done && lim(_scoped); }
      };
      auto st = std::make_shared<State>(cp->getStateManager());
      auto isExceeded = [st, lim]() -> bool { return st->isExceeded(lim); };
      // (the scope is not called `st` here: TRYFAIL declares a local of that name)
      auto wrap = [st](std::function<void(void)> alt) -> std::function<void(void)> {
         return [scope = st, alt] {
            scope->countTry();
            TRYFAIL
               alt();
            ONFAIL
               scope->countFailure();
               failNow();                        // still a failure for dfs
            ENDFAIL
         };
      };
      return [cp, st, isExceeded, wrap, body]() -> Branches {
         if (st->isDone())
            return Branches({});
         if (!st->isEntered()) {
            st->enter();
            cp->enterLimit(isExceeded);
         } else if (isExceeded())
            return Branches({ [] { failNow(); } });   // fail inside dfs, not across this call
         Branches b = body();
         if (b.size() == 0) {
            st->complete();
            return b;
         }
         if (b.isUnbounded())                       // e.g. a repeat inside the scope
            return Branches::unbounded([b, wrap]() mutable -> std::function<void(void)> {
               auto alt = b.next();
               return alt ? wrap(alt) : alt;
            });
         std::vector<std::function<void(void)>> alts;
         for (auto& alt : b) alts.push_back(wrap(alt));
         return Branches(alts);
      };
   }
}

/**
 * Objective-CP's `limitFailures: n in: body`: once body's subtree has met n
 * failures, the rest of that subtree is abandoned and the search resumes
 * outside it. Re-entering the scope (e.g., the next repeat iteration) starts a
 * new count.
 */
template <class Body>
std::function<Branches(void)> limitFailures(CPSolver::Ptr cp, int n, Body body)
{
   return detail::limit(cp, [n](const SearchStatistics& s) { return s.numberOfFailures() >= n; },
                        std::move(body));
}

/**
 * Objective-CP's `limitTime: t in: body`, with t in seconds: once body's
 * subtree has run for t seconds, the rest of it is abandoned and the search
 * resumes outside it. To bound a whole search, pass a Limit to solve/optimize.
 */
template <class Body>
std::function<Branches(void)> limitTime(CPSolver::Ptr cp, double seconds, Body body)
{
   return detail::limit(cp, [seconds](const SearchStatistics& s) {
                           return RuntimeMonitor::elapsedSeconds(s.startTime()) >= seconds; },
                        std::move(body));
}

/**
 * Objective-CP's `repeat: body onRepeat: onRepeat until: until`. At the node
 * where it is entered, it offers an unbounded series of alternatives, all
 * starting from the state at that node: the first runs body, and each later
 * one runs onRepeat() and then body. Within an iteration, body runs until it
 * reports done (empty Branches). The series stops once until() holds or an
 * enclosing scoped limit (limitFailures, limitTime) has fired; the Limit given
 * to solve/optimize also stops it. onRepeat may post constraints (e.g., to
 * freeze part of a solution); if that fails, the next iteration starts.
 * Typically body is wrapped in limitFailures, so that each iteration is bounded.
 */
template <class Body, class OnRepeat, class Until>
std::function<Branches(void)> repeat(CPSolver::Ptr cp, Body body, OnRepeat onRepeat, Until until)
{
   class State {
      enum Phase { Fresh = 0, Running = 1, Done = 2 };
      trail<int> _phase;           // Fresh at the repeat node, then Running/Done in an iteration
      int        _iteration = 0;   // not trailed: iterations started so far
   public:
      State(Trailer::Ptr sm) : _phase(sm, Fresh) {}
      bool isFresh() const { return _phase == Fresh; }
      bool isDone() const { return _phase == Done; }
      void run() { _phase = Running; }
      void complete() { _phase = Done; }
      int  nextIteration() { return _iteration++; }
   };
   auto st = std::make_shared<State>(cp->getStateManager());
   return [cp, st, body, onRepeat, until]() -> Branches {
      if (st->isDone())
         return Branches({});
      if (!st->isFresh()) {                 // inside an iteration
         Branches b = body();
         if (b.size() == 0)
            st->complete();
         return b;
      }
      return Branches::unbounded([cp, st, onRepeat, until]() -> std::function<void(void)> {
         if (until() || cp->isAborted())
            return nullptr;
         int const k = st->nextIteration();
         return [st, onRepeat, k] {
            st->run();
            if (k > 0) onRepeat();
         };
      });
   };
}

/** repeat(cp, body, onRepeat) with no `until`: runs until a limit stops it. */
template <class Body, class OnRepeat>
std::function<Branches(void)> repeat(CPSolver::Ptr cp, Body body, OnRepeat onRepeat)
{
   return repeat(cp, std::move(body), std::move(onRepeat), [] { return false; });
}

/**
 * Large neighbourhood search, Objective-CP's LNS template:
 *
 *    repeat: { limit: { search } }
 *    onRepeat: { freeze a fragment of the best solution }
 *
 * Each iteration runs `search` from the state at the lns node, under
 * `iterationLimit` (an ordinary Limit, evaluated on what happens inside the
 * iteration only; e.g. a failure count). Whenever `search` reaches a solution
 * (it reports done with empty Branches), `capture()` is called first, so that
 * it can record the solution; DFS then notifies the solution as usual, which
 * tightens the objective under optimize. From the second iteration on,
 * `freeze()` runs before `search` and may post constraints that fix part of the
 * captured solution; until a first solution has been captured, freeze is
 * skipped and the iteration searches from scratch.
 *
 * lns is meant to be the whole search (its leaves are the solutions), or the
 * first phase of andThen(...). It runs until stopped from outside (the Limit
 * given to optimize, or a scoped limit around it), or, when maxStall > 0, after
 * maxStall consecutive iterations without an improving solution. Under
 * optimize, every solution an iteration reaches improves on the incumbent, so
 * an iteration improves exactly when it finds a solution. Stalls are counted
 * only once there is an incumbent: iterations still looking for a first
 * solution never stop the lns. Without an iteration limit, every iteration is
 * a complete search of its neighbourhood.
 *
 * @param cp             the solver
 * @param capture        `void()`: record the current (complete) solution
 * @param freeze         `void()`: post constraints fixing a fragment of the
 *                       last captured solution; a failure starts the next iteration
 * @param search         the core search, a branching `void -> Branches`
 * @param iterationLimit optional: bounds each iteration
 * @param maxStall       stop after that many consecutive iterations without
 *                       improvement; <= 0 (the default): never
 */
template <class Capture, class Freeze, class Search>
std::function<Branches(void)> lns(CPSolver::Ptr cp, Capture capture, Freeze freeze,
                                  Search search, Limit iterationLimit, int maxStall = 0)
{
   struct Progress {
      bool _hasSolution = false;   // an incumbent exists
      bool _improved    = false;   // the current iteration found a solution
      bool _started     = false;   // an iteration has run
      int  _stalls      = 0;       // consecutive iterations without improvement
   };
   auto p = std::make_shared<Progress>();
   std::function<Branches(void)> body = [search, capture, p]() -> Branches {
      Branches b = search();
      if (b.size() == 0) {          // a leaf: the solution DFS is about to report
         capture();
         p->_hasSolution = p->_improved = true;
      }
      return b;
   };
   if (iterationLimit)
      body = detail::limit(cp, iterationLimit, std::move(body));
   // repeat calls until() once before each iteration, i.e., right after the
   // previous one ended: account for that iteration, then decide.
   auto until = [p, maxStall] {
      if (p->_started && p->_hasSolution)
         p->_stalls = p->_improved ? 0 : p->_stalls + 1;
      p->_started  = true;
      p->_improved = false;
      return maxStall > 0 && p->_stalls >= maxStall;
   };
   return repeat(cp, std::move(body), [freeze, p] {
      if (p->_hasSolution) freeze();
   }, until);
}

/** lns with no iteration limit. */
template <class Capture, class Freeze, class Search>
std::function<Branches(void)> lns(CPSolver::Ptr cp, Capture capture, Freeze freeze, Search search)
{
   return lns(cp, std::move(capture), std::move(freeze), std::move(search), Limit());
}

/**
 * Two search phases from the same node: runs the branching a and, once a's
 * subtree is exhausted (for an lns, when its repeat stops), comes back to the
 * node where andThen was entered and runs the branching b from there.
 * Both phases start from the same state: what a posted is undone, while what
 * is not trailed carries over, in particular the objective's incumbent
 * (Minimize/Maximize re-apply their primal bound at every fixpoint), so under
 * optimize b only looks for solutions better than a's best. A leaf of either
 * phase (empty Branches) is a solution, as for any branching. A search-wide
 * Limit (given to solve/optimize) covers both phases.
 *
 * Typical use: andThen(cp, lns(..., maxStall), proofSearch).
 */
template <class A, class B>
std::function<Branches(void)> andThen(CPSolver::Ptr cp, A a, B b)
{
   enum Phase { Fresh = 0, InA = 1, InB = 2 };
   auto phase = std::make_shared<trail<int>>(cp->getStateManager(), (int)Fresh);
   return [phase, a, b]() mutable -> Branches {
      switch ((int)*phase) {
         case Fresh: return [phase] { *phase = (int)InA; }     // left: phase a
                          | [phase] { *phase = (int)InB; };    // right, once a is done: phase b
         case InA:   return a();
         default:    return b();
      }
   };
}

namespace detail {
   /**
    * Shared implementation of the forall combinators (see forall below).
    * Mirrors ORControl's forall:suchThat:orderedBy:do: loop:
    *  - on entry, elements failing suchThat are dropped for good;
    *  - then, repeatedly: among the elements not done that pass suchThat, take
    *    the one with the smallest order key (ties: earliest in S), and run its
    *    body until it reports done (empty Branches);
    *  - the loop ends, for good, as soon as no element qualifies.
    * The loop's state (entered/finished, current element, elements done) is
    * trailed so that it follows the search tree.
    */
   template <class Set, class Filter, class Order, class Body>
   std::function<Branches(void)> forall(CPSolver::Ptr cp, const Set& S,
                                        Filter suchThat, Order order, Body body)
   {
      using Key = std::decay_t<decltype(order(0))>;
      // The loop's trailed state. _used is filled once and never resized, so
      // the addresses recorded on the trail stay valid.
      class State {
         enum Phase { Fresh = 0, Running = 1, Finished = 2 };
         std::vector<int>         _values;    // elements of S, in iteration order
         std::vector<trail<bool>> _used;      // done with, or dropped on entry
         trail<int>               _current;   // index being processed, -1 if none
         trail<int>               _phase;     // Fresh, Running or Finished
      public:
         State(Trailer::Ptr sm, const Set& S) : _current(sm, -1), _phase(sm, Fresh) {
            for (auto v : S) _values.push_back(v);
            _used.assign(_values.size(), trail<bool>(sm, false));
         }
         bool isFinished() const { return _phase == Finished; }
         // On first entry, drop for good the elements failing suchThat.
         void enter(const Filter& suchThat) {
            if (_phase != Fresh) return;
            for (int k = 0; k < (int)_values.size(); k++)
               if (!suchThat(_values[k])) _used[k] = true;
            _phase = Running;
         }
         bool hasCurrent() const { return _current >= 0; }
         int  currentValue() const { return _values[_current]; }
         // body(currentValue()) is done.
         void completeCurrent() {
            _used[_current] = true;
            _current = -1;
         }
         // Make the qualifying element with the smallest key current (ties:
         // earliest in S). Returns false, and finishes the loop, if none.
         bool selectNext(const Filter& suchThat, const Order& order) {
            int next = -1;
            std::optional<Key> best;
            for (int k = 0; k < (int)_values.size(); k++) {
               if (_used[k] || !suchThat(_values[k])) continue;
               Key key = order(_values[k]);
               if (!best || key < *best) { best = key; next = k; }
            }
            if (next < 0) {
               _phase = Finished;
               return false;
            }
            _current = next;
            return true;
         }
      };
      auto st = std::make_shared<State>(cp->getStateManager(), S);
      return [st, suchThat, order, body]() -> Branches {
         if (st->isFinished())
            return Branches({});
         st->enter(suchThat);
         for (;;) {
            if (st->hasCurrent()) {
               Branches b = body(st->currentValue());
               if (b.size() != 0)
                  return b;
               st->completeCurrent();
            }
            if (!st->selectNext(suchThat, order))
               return Branches({});
         }
      };
   }
}

/**
 * Search combinator equivalent to Objective-CP's `forall: S do: body`
 * (ORControl). It runs body(i) for every i in S, one element at a time and in
 * the iteration order of S: the current element's body keeps producing
 * branches until it reports that it is done (empty Branches), and only then
 * does the next element start.
 *
 * The combinator's state (current element, elements done) is trailed, so it
 * follows the search: backtracking above the point where an element was
 * started or completed restores that state, as re-running the Objective-CP
 * loop would.
 *
 * @param cp   the solver (its state manager trails the combinator's state)
 * @param S    any iterable of int (a std::vector<int>, a range(...), ...)
 * @param body a function `int -> Branches`; empty Branches means "done with i"
 * @return a branching usable with DFSearch, or composable with land(...)
 */
template <class Set, class Body>
std::function<Branches(void)> forall(CPSolver::Ptr cp, const Set& S, Body body)
{
   return detail::forall(cp, S, [](int) { return true; }, [](int) { return 0; }, body);
}

/**
 * Equivalent to Objective-CP's `forall: S orderedBy: order do: body`.
 * Each time an element is done, the next one is the element of S not done yet
 * with the smallest order(i), evaluated in the current state (ties: earliest
 * in S). The key can be of any type with operator< (e.g. a std::pair or
 * std::tuple for `orderedBy: o1 then: o2`).
 */
template <class Set, class Order, class Body>
std::function<Branches(void)> forall(CPSolver::Ptr cp, const Set& S, Order order, Body body)
{
   return detail::forall(cp, S, [](int) { return true; }, order, body);
}

/**
 * Equivalent to Objective-CP's `forall: S suchThat: suchThat orderedBy: order do: body`.
 * Like the ordered forall, but only elements i with suchThat(i) are considered:
 * elements failing it on entry are dropped, later ones are skipped while they
 * fail it, and the loop ends as soon as no remaining element passes it.
 */
template <class Set, class Filter, class Order, class Body>
std::function<Branches(void)> forall(CPSolver::Ptr cp, const Set& S, Filter suchThat, Order order, Body body)
{
   return detail::forall(cp, S, suchThat, order, body);
}


namespace detail {
   /**
    * Value selection of Objective-CP's selectValue:by:then: (CPSolver): the
    * value v in the domain of x with the smallest o1(v), ties broken by the
    * smallest o2(v), remaining ties by the smallest v. Keys can be of any type
    * with operator<.
    */
   template <class Var, class O1, class O2>
   int selectValue(const Var& x, O1& o1, O2& o2)
   {
      using K1 = std::decay_t<decltype(o1(0))>;
      using K2 = std::decay_t<decltype(o2(0))>;
      std::optional<K1> best1;
      std::optional<K2> best2;
      int chosen = x->min();
      for (int v = x->min(); v <= x->max(); v++) {
         if (!x->contains(v)) continue;
         K1 k1 = o1(v);
         if (!best1 || k1 < *best1) {
            best1 = k1;
            best2 = o2(v);
            chosen = v;
         } else if (!(*best1 < k1)) {          // tie on o1
            K2 k2 = o2(v);
            if (k2 < *best2) { best2 = k2; chosen = v; }
         }
      }
      return chosen;
   }
   template <class Var>
   Branches labelWith(CPSolver::Ptr cp, Var x, int v)
   {
      using namespace Factory;
      return [cp, x, v] { cp->post(x == v); }
           | [cp, x, v] { cp->post(x != v); };
   }
}

/**
 * One step of Objective-CP's `label: x`: while x is unbound, try x == min(x),
 * else x != min(x). Returns empty Branches once x is bound, so it composes
 * with forall(...) and land(...).
 */
template <class Var>
Branches label(CPSolver::Ptr cp, Var x)
{
   if (x->isBound()) return Branches({});
   return detail::labelWith(cp, x, x->min());
}

/**
 * One step of Objective-CP's `label: x by: o`: while x is unbound, try the
 * value v with the smallest o(v) (ties: smallest v), else remove it.
 * Returns empty Branches once x is bound.
 */
template <class Var, class O1>
Branches label(CPSolver::Ptr cp, Var x, O1 o1)
{
   if (x->isBound()) return Branches({});
   auto none = [](int) { return 0; };
   return detail::labelWith(cp, x, detail::selectValue(x, o1, none));
}

/**
 * One step of Objective-CP's `label: x by: o1 then: o2`: while x is unbound,
 * try the value v with the smallest o1(v), ties broken by the smallest o2(v),
 * else remove it. Returns empty Branches once x is bound.
 */
template <class Var, class O1, class O2>
Branches label(CPSolver::Ptr cp, Var x, O1 o1, O2 o2)
{
   if (x->isBound()) return Branches({});
   return detail::labelWith(cp, x, detail::selectValue(x, o1, o2));
}

namespace detail {
   // First successor on the path from node 0 that is still unbound, or -1 once
   // the path reaches the sink (node succ.size()).
   template <class Vec>
   int sequenceFrontier(const Vec& succ)
   {
      int const sink = (int)succ.size();
      if (sink == 0) return -1;              // nothing to sequence
      int k = 0;
      for (int steps = 0; steps <= sink; steps++) {
         if (!succ[k]->isBound()) return k;
         k = succ[k]->min();
         if (k >= sink) return -1;
      }
      return -1;   // a cycle: ruled out by the path/circuit constraint
   }
}

/**
 * One step of Objective-CP's `sequence: succ by: o1 then: o2`: on the path
 * 0 -> succ[0] -> succ[succ[0]] -> ... , label the first unbound successor
 * with label(cp, succ[k], o1, o2). Returns empty Branches once the path is
 * complete (every successor on it bound up to the sink, node succ.size()).
 * Nodes are the values of the successor variables, as in TaskSequence.
 */
template <class Vec, class O1, class O2>
Branches sequence(CPSolver::Ptr cp, const Vec& succ, O1 o1, O2 o2)
{
   int const k = detail::sequenceFrontier(succ);
   if (k < 0) return Branches({});
   return label(cp, succ[k], o1, o2);
}

/**
 * One step of Objective-CP's `sequence: succ by: o`: as above with a single
 * value ordering.
 */
template <class Vec, class O1>
Branches sequence(CPSolver::Ptr cp, const Vec& succ, O1 o1)
{
   int const k = detail::sequenceFrontier(succ);
   if (k < 0) return Branches({});
   return label(cp, succ[k], o1);
}

template<class Container,typename Predicate, typename Fun>
typename Container::value_type selectMin(const Container& c,Predicate test, Fun f,
                                         typename Container::value_type def = typename Container::value_type())
{
   auto from = c.begin();
   auto to = c.end();
   auto min = to;
   for(; from != to; from++)
      {
         if (test(*from))
            {
               auto fv = f(*from);
               if (min == to || fv < f(*min))
                  min = from;
            }
      }
   if (min == to)
      return def;
   else 
      return *min;
}

template<class Container,typename Predicate, typename Fun>
typename Container::value_type selectMin3(const Container& c,Predicate test, Fun f) {
   return selectMin(c,test,f,typename Container::value_type());
}

template<class Container,typename Predicate>
typename Container::value_type selectFirst(const Container& c,Predicate test)
{
   auto from = c.begin();
   auto to = c.end();
   for(; from != to; from++) {
      if (test(*from))
         return *from;
   }
   return typename Container::value_type();
}

/**
 * The unbound variable of `c` with the smallest domain (the first one on ties),
 * or a null handle when every variable is bound. The selection of firstFail.
 */
template <class Container>
typename Container::value_type selectFirstFail(const Container& c) {
   return selectMin(c,
                    [](const auto& x) { return x->size() > 1;},
                    [](const auto& x) { return x->size();});
}

/**
 * The largest value among the bound variables of `c`, or `none` (default -1)
 * when no variable is bound. Unbound variables are ignored: their min need not
 * be a value in use.
 */
template <class Container> int maxBoundValue(const Container& c,int none = -1) {
   int maxUsed = none;
   for(const auto& x : c)
      if (x->isBound() && x->min() > maxUsed)
         maxUsed = x->min();
   return maxUsed;
}

template <class Container> std::function<Branches(void)> firstFail(CPSolver::Ptr cp,const Container& c) {
   using namespace Factory;
   return [=]() {
      auto sx = selectMin(c,
                          [](const auto& x) { return x->size() > 1;},
                          [](const auto& x) { return x->size();});
      if (sx) {
         int v = sx->min();
         return [cp,sx,v] { return cp->post(sx == v);}
            |  [cp,sx,v] { return cp->post(sx != v);};
      } else return Branches({});
   };
}

/**
 * The first unbound variable of `c`, in the order of `c`, or a null handle
 * when every variable is bound. The selection of a static variable ordering.
 */
template <class Container>
typename Container::value_type selectFirstUnbound(const Container& c) {
   return selectFirst(c,[](const auto& x) { return !x->isBound();});
}

/**
 * Static variable ordering, increasing values: the first unbound variable x of
 * `c` (in the order of `c`), branching x == min(x) | x != min(x).
 */
template <class Container> std::function<Branches(void)> inputOrderIncreasing(CPSolver::Ptr cp,const Container& c) {
   using namespace Factory;
   return [=]() {
      auto sx = selectFirstUnbound(c);
      if (!sx) return Branches({});
      int v = sx->min();
      return [cp,sx,v] { return cp->post(sx == v);}
         |  [cp,sx,v] { return cp->post(sx != v);};
   };
}

/**
 * Static variable ordering, decreasing values: the first unbound variable x of
 * `c` (in the order of `c`), branching x == max(x) | x != max(x).
 */
template <class Container> std::function<Branches(void)> inputOrderDecreasing(CPSolver::Ptr cp,const Container& c) {
   using namespace Factory;
   return [=]() {
      auto sx = selectFirstUnbound(c);
      if (!sx) return Branches({});
      int v = sx->max();
      return [cp,sx,v] { return cp->post(sx == v);}
         |  [cp,sx,v] { return cp->post(sx != v);};
   };
}

template <class Container> std::function<Branches(void)> smallest(CPSolver::Ptr cp,const Container& c) {
   using namespace Factory;
   return [=]() {
      auto sx = selectMin(c,
                          [](const auto& x) { return x->size() > 1;},
                          [](const auto& x) { return x->min();});
      if (sx) {
         int v = sx->min();
         return [cp,sx,v] { return cp->post(sx == v);}
            |  [cp,sx,v] { return cp->post(sx != v);};
      } else return Branches({});
   };
}

template <class Container,typename Predicate, typename Fun>
typename Container::value_type selectMax(const Container& c,Predicate test, Fun f,
                                         typename Container::value_type def = typename Container::value_type())
{
   auto from = c.begin();
   auto to = c.end();
   auto max = to;
   for(; from != to; from++) {
      if (test(*from)) {
         auto fv = f(*from);
         if (max == to || fv > f(*max))
            max = from;
      }
   }
   if (max == to)
      return def;
   else
      return *max;
}


// Unused: Var cannot be deduced, so callers would have to name it explicitly.
// Superseded by the branchings firstFail(cp, vars) and smallest(cp, vars)
// (largest has no branching counterpart).
/*
template<class Vars, class Var>
Var first_fail(Vars const & vars) {
   return selectMin(
                    vars,
                    [](const auto& x) { return x->size() > 1;},
                    [](const auto& x) { return x->size();}
                    );
}

template<class Vars, class Var>
Var input_order(Vars const & vars) {
   return selectMin(
                    vars,
                    [](const auto& x) { return x->size() > 1;},
                    [&](const auto& x)
                    {
                       auto it = std::find(vars.begin(), vars.end(), x);
                       return std::distance(vars.begin(), it);
                    }
                    );
}

template<class Vars, class Var>
Var smallest(Vars const & vars) {
   return selectMin(
                    vars,
                    [](const auto& x) { return x->size() > 1;},
                    [](const auto& x) { return x->min();}
                    );
}

template<class Vars, class Var>
Var largest(Vars const & vars) {
   return selectMax(
                    vars,
                    [](const auto& x) { return x->size() > 1;},
                    [](const auto& x) { return x->max();}
                    );
}
*/


// Values selections
template<class Var> Branches indomain_min(CPSolver::Ptr cp, Var var) {
   using namespace Factory;
   if (var) {
      auto val = var->min();
      return [cp,var,val] {
         TRACE(std::cout << "Choosing x" << var->getId() << " == "<< val << std::endl;);
         return cp->post(var == val);
      } |
         [cp,var,val] {
            TRACE(std::cout << "Choosing x" << var->getId() << " != "<< val << std::endl;);
            return cp->post(var != val);
         };
   } else
      return Branches({});
}

template <class Var> Branches indomain_max(CPSolver::Ptr cp, Var var) {
   using namespace Factory;

   if (var) {
      auto val = var->max();
      return [cp,var,val] {
         TRACE(std::cout << "Choosing x" << var->getId() << " == "<< val << std::endl;);
         return cp->post(var == val);
      } |
         [cp,var,val] {
            TRACE(std::cout << "Choosing x" << var->getId() << " != "<< val << std::endl;);
            return cp->post(var != val);
         };
   } else
      return Branches({});
}

/**
 * Branches x == lo | x == lo+1 | ... | x == hi, tried left to right.
 * Every value is posted, even one no longer in D(x) (that branch just fails),
 * so the search tree is the same as the one of the equivalent hand-written loop.
 * @return no branches when `var` is null or lo > hi
 */
template <class Var> Branches indomainUpTo(CPSolver::Ptr cp, Var var, int lo, int hi) {
   using namespace Factory;
   std::vector<std::function<void(void)>> alts;
   if (var)
      for(int v = lo; v <= hi; v++)
         alts.push_back([cp,var,v] { return cp->post(var == v);});
   return Branches(alts);
}

/**
 * First-fail for interchangeable values (slabs, bins, colours, ...): select the
 * unbound variable with the smallest domain (first one on ties), let maxUsed be
 * the largest value already bound in `c` (-1 if none), and branch on
 * x == 0 | ... | x == maxUsed + 1. Values above maxUsed + 1 are symmetric to
 * maxUsed + 1, so trying them would only revisit equivalent subtrees.
 * Assumes the values start at 0.
 */
template <class Container> std::function<Branches(void)> firstFailInterchangeable(CPSolver::Ptr cp,const Container& c) {
   return [=]() {
      auto sx = selectFirstFail(c);
      if (!sx) return Branches({});
      return indomainUpTo(cp,sx,0,maxBoundValue(c) + 1);
   };
}

/**
 * A braced list of variables, e.g. inputOrderIncreasing(cp,{x,y,m}) or firstFail(cp,{x,y}):
 * a template cannot deduce its container from {...}, so the overloads below take this
 * initializer_list and copy it into the heuristic's closure.
 */
using VarList = std::initializer_list<var<int>::Ptr>;
/**
 * firstFail over a braced list of variables, e.g. firstFail(cp,{x,y}).
 * @param cp the solver
 * @param c the variables, copied
 * @return the branching of firstFail(cp,std::vector<var<int>::Ptr>(c))
 */
inline std::function<Branches(void)> firstFail(CPSolver::Ptr cp,VarList c) {
   return firstFail(cp,std::vector<var<int>::Ptr>(c));
}
/**
 * inputOrderIncreasing over a braced list of variables, e.g. inputOrderIncreasing(cp,{x,y,m}).
 * @param cp the solver
 * @param c the variables, copied
 * @return the branching of inputOrderIncreasing(cp,std::vector<var<int>::Ptr>(c))
 */
inline std::function<Branches(void)> inputOrderIncreasing(CPSolver::Ptr cp,VarList c) {
   return inputOrderIncreasing(cp,std::vector<var<int>::Ptr>(c));
}
/**
 * inputOrderDecreasing over a braced list of variables, e.g. inputOrderDecreasing(cp,{x,y}).
 * @param cp the solver
 * @param c the variables, copied
 * @return the branching of inputOrderDecreasing(cp,std::vector<var<int>::Ptr>(c))
 */
inline std::function<Branches(void)> inputOrderDecreasing(CPSolver::Ptr cp,VarList c) {
   return inputOrderDecreasing(cp,std::vector<var<int>::Ptr>(c));
}
/**
 * firstFailInterchangeable over a braced list of variables.
 * @param cp the solver
 * @param c the variables, copied
 * @return the branching of firstFailInterchangeable(cp,std::vector<var<int>::Ptr>(c))
 */
inline std::function<Branches(void)> firstFailInterchangeable(CPSolver::Ptr cp,VarList c) {
   return firstFailInterchangeable(cp,std::vector<var<int>::Ptr>(c));
}

template <class Var> Branches indomain_split(CPSolver::Ptr cp, Var var) {
   using namespace Factory;

   if (var) {
      auto val = (var->max() + var->min()) / 2;
      return [cp,var,val] {
         TRACE(std::cout << "Choosing x" << var->getId() << " <= "<< val << std::endl;);
         return cp->post(var <= val);
      } |
         [cp,var,val] {
            TRACE(std::cout << "Choosing x" << var->getId() << " > "<< val << std::endl;);
            return cp->post(var >= val + 1);
         };
   } else
      return Branches({});
}


#endif
