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

#include "search.hpp"
#include <cassert>
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/tracer.hpp"

class StopException {};

SearchStatistics DFSearch::solve(SearchStatistics& stats,Limit limit)
{
    stats.setIntVars(_cp->getNbVars());
    stats.setPropagators(_cp->getNbProp());
    auto const prevStats = _cp->searchStatistics();   // restored below: searches may nest
    _cp->setSearchStatistics(&stats);
    try {
       _sm->withNewState(Action([this,&stats,&limit]() {
                                  try {
                                     // The branching may fail at the root: the search then
                                     // fails there, with nothing to explore.
                                     if (runFailable([&] { dfs(stats,limit); }))
                                        stats.incrFailures();
                                  } catch(StopException& sx) {
                                     stats.setNotCompleted();
                                  }
                               }));
    } catch(...) {
       // An error (not a failure) left the search: withNewState has put the state
       // back at the root, and the solver is usable again.
       _cp->setSearchStatistics(prevStats);
       throw;
    }
    _cp->setSearchStatistics(prevStats);
    stats.setSolveTime();
    stats.setPropagations(_cp->getPropagations());
    return stats;
}

SearchStatistics DFSearch::solve(Limit limit)
{
    SearchStatistics stats;
    solve(stats,limit);
    return stats;
}

SearchStatistics DFSearch::solve()
{
    SearchStatistics stats;
    solve(stats,[](const SearchStatistics& ss) { return false;});
    return stats;
}

SearchStatistics DFSearch::solveSubjectTo(Limit limit,Action subjectTo)
{
    SearchStatistics stats;
    auto const prevStats = _cp->searchStatistics();
    _cp->setSearchStatistics(&stats);
    try {
       _sm->withNewState(Action([this,&stats,&limit,&subjectTo]() {
                                  try {
                                     // subjectTo may fail at the root (e.g. an LNS fragment that is
                                     // infeasible): there is then nothing to search. Without this
                                     // guard, failNow() would jump through a null jmp_buf.
                                     bool const feasible = !runFailable([&] { subjectTo(); });
                                     if (feasible)
                                        dfs(stats,limit);
                                     else
                                        stats.incrFailures();
                                  } catch(StopException& sx) {}
                               }));
    } catch(...) {
       _cp->setSearchStatistics(prevStats);
       throw;
    }
    _cp->setSearchStatistics(prevStats);
    return stats;
}

SearchStatistics DFSearch::optimize(Objective::Ptr obj,SearchStatistics& stats,Limit limit)
{
   tightenOnSolution(obj);
   return solve(stats,limit);
}

SearchStatistics DFSearch::optimize(Objective::Ptr obj,SearchStatistics& stats)
{
   tightenOnSolution(obj);
   return solve(stats,[](const SearchStatistics& ss) { return false;});
}

SearchStatistics DFSearch::optimize(Objective::Ptr obj,Limit limit)
{
   SearchStatistics stats;
   tightenOnSolution(obj);
   return solve(stats,limit);
}

SearchStatistics DFSearch::optimize(Objective::Ptr obj)
{
   return optimize(obj,[](const SearchStatistics& ss) { return false;});
}

SearchStatistics DFSearch::optimizeSubjectTo(Objective::Ptr obj,Limit limit,Action subjectTo)
{
   SearchStatistics stats;
   _sm->withNewState(Action([this,&stats,obj,&limit,&subjectTo]() {
                              try {
                                 // subjectTo may fail at the root (e.g. an LNS fragment that is
                                 // infeasible): there is then nothing to search. Without this
                                 // guard, failNow() would jump through a null jmp_buf.
                                 bool const feasible = !runFailable([&] { subjectTo(); });
                                 if (feasible)
                                    stats = optimize(obj,limit);
                                 else
                                    stats.incrFailures();
                              } catch(StopException& sx) {}
                           }));
   return stats;
}

void DFSearch::dfs(SearchStatistics& stats,const Limit& limit)
{
   static int nS = 0;
    Branches branches = _branching();
    //std::cout << "RECUR\n"; 
    if (branches.isUnbounded())
       dfsUnbounded(branches, stats, limit);
    else if (branches.size() == 0) {
       nS++;
       //std::cout<< "DFSFail -> sol " << nS << std::endl;
       stats.incrSolutions();
       notifySolution();
    }
    else {
      //std::cout << "DFSSearch :: got branches:" << branches.size() << "\n";
       // if (branches.size() > 1)
       //    stats.incrNodes();
       auto last = std::prev(branches.end()); // for proper counting of choices.
       for(auto cur = branches.begin(); cur != branches.end() and !limit(stats); cur++)
       {
	  //std::cout << "IN DFS branch iter:" << std::distance(branches.begin(),cur) << "\n";             
          const auto& alt = *cur;
          _sm->saveState();
          bool failed;
          try {
             // A failure is failNow(), or a failure exception thrown by Python code
             // (an alternative, a branching, a solution listener): see runFailable.
             failed = runFailable([&] {
                if (cur != last)
                   stats.incrNodes();
                alt();
                dfs(stats, limit);
             });
          } catch(StopException& sx) {
             // The limit fired below: the search unwinds level by level, and each
             // level counts the interrupted alternative as a failure.
             failed = true;
          } catch(...) {
             // An error, not a failure: it leaves the search (solve then puts the
             // state back at the root).
             _sm->restoreState();
             throw;
          }
          if (failed) {
             stats.incrFailures();
             notifyFailure();
          }
          _sm->restoreState();
       }
       if (limit(stats)) {
          throw StopException();
       }
    }
}

// Explores an unbounded Branches (see repeat in search.hpp): alternatives are
// pulled one at a time until the generator is exhausted or the limit is hit.
void DFSearch::dfsUnbounded(Branches& branches,SearchStatistics& stats,const Limit& limit)
{
   while (!limit(stats)) {
      auto alt = branches.next();
      if (!alt) break;                     // no more alternatives
      stats.incrNodes();
      _sm->saveState();
      bool failed;
      try {
         failed = runFailable([&] {
            alt();
            dfs(stats, limit);
         });
      } catch(StopException& sx) {   // as in dfs: the search unwinds level by level
         failed = true;
      } catch(...) {                 // as in dfs: an error leaves the search
         _sm->restoreState();
         throw;
      }
      if (failed) {
         stats.incrFailures();
         notifyFailure();
      }
      _sm->restoreState();
   }
   if (limit(stats))
      throw StopException();
}

SearchStatistics BFSearch::solve(SearchStatistics& stats,Limit limit)
{
    stats.setIntVars(_cp->getNbVars());
    stats.setPropagators(_cp->getNbProp());
    _cp->startSearch();
    Trailer::Ptr trail = _sm;
    trail->withNewState(Action([this,&stats,&limit]() {
                               try {
                                  bfs(stats,limit);
                               } catch(StopException& sx) {
                                  stats.setNotCompleted();
                               }
                            }));
    stats.setSolveTime();
    stats.setPropagations(_cp->getPropagations());
    return stats;
}

SearchStatistics BFSearch::solve(Limit limit)
{
    SearchStatistics stats;
    solve(stats,limit);
    return stats;
}

SearchStatistics BFSearch::solve()
{
    SearchStatistics stats;
    solve(stats,[](const SearchStatistics& ss) { return false;});
    return stats;
}

SearchStatistics BFSearch::optimize(Objective::Ptr obj,SearchStatistics& stats,Limit limit)
{
   _objective = obj;
   tightenOnSolution(obj);
   return solve(stats,limit);
}

SearchStatistics BFSearch::optimize(Objective::Ptr obj,SearchStatistics& stats)
{
   _objective = obj;
   tightenOnSolution(obj);
   return solve(stats,[](const SearchStatistics& ss) { return false;});
}

SearchStatistics BFSearch::optimize(Objective::Ptr obj,Limit limit)
{
   _objective = obj;
   SearchStatistics stats;
   tightenOnSolution(obj);
   return solve(stats,limit);
}

SearchStatistics BFSearch::optimize(Objective::Ptr obj)
{
   _objective = obj;
   return optimize(obj,[](const SearchStatistics& ss) { return false;});
}

void BFSearch::bfs(SearchStatistics& stats,const Limit& limit)
{
   std::priority_queue<BFSNode, std::vector<BFSNode>, BFSNodeCompare> _frontier(BFSNodeCompare(_objective && _objective->isMin()));
   Tracer* tracer = _cp->tracer();
   while (true) {
      Branches branches = _branching();
      assert(!branches.isUnbounded() && "BFSearch does not support unbounded branchings (repeat)");
      if (branches.size() == 0) {
         //nS++;
         //std::cout<< "BFSFail -> sol " << nS << std::endl;
         stats.incrSolutions();
         // A failure here (tightening the objective) is ignored; an error propagates.
         runFailable([&] { notifySolution(); });
      } else {
         _cp->startBranching();
         // if (branches.size() > 1)
         //    stats.incrNodes();
         auto last = std::prev(branches.end()); // for proper counting of choices.
         for(auto cur = branches.begin(); cur != branches.end() and !limit(stats); cur++)
         {
            const auto& alt = *cur;
            _before = tracer->captureCheckpoint();
            bool failed;
            try {
               failed = runFailable([&] {
                  if (cur != last)
                     stats.incrNodes();
                  alt();
                  _frontier.push(BFSNode(tracer->captureCheckpoint(), _objective ? _objective->value() : 0, tracer->level()));
               });
            } catch(...) {   // an error, not a failure: it leaves the search
               tracer->restoreCheckpoint(_before,_cp);
               _cp->endBranching();
               throw;
            }
            if (failed) {
               stats.incrFailures();
               notifyFailure();
            }
            tracer->restoreCheckpoint(_before,_cp);
         }
         _cp->endBranching();
      }
      BFSNode node;
      if (limit(stats)) {
         if (_objective)
            _objective->setDual(_frontier.top()._objectiveValue);
         throw StopException();
      }
      bool feasibleNodeFound;
      bool successfulRestore = false;
      while (!successfulRestore) {
         feasibleNodeFound = false;
         while (!_frontier.empty()) {
            node = _frontier.top();
            _frontier.pop();
            if (!_objective || _objective->betterThanPrimal(node._objectiveValue)) {
               feasibleNodeFound = true;
               break;
            }
         }
         if (feasibleNodeFound) {
            bool restored = false;
            bool const failed = runFailable([&] {
               restored = tracer->restoreCheckpoint(node._checkpoint,_cp);
            });
            if (failed) {
               stats.incrFailures();
               notifyFailure();
            }
            successfulRestore = !failed && restored;
         } else {
            if (_objective)
               _objective->setDual(_objective->primal());
            return;
         }
      }
   }
}
