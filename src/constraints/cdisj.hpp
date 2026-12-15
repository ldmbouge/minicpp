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

#ifndef __CDISJ_H
#define __CDISJ_H

#include <vector>
#include "core/intvar.hpp"
#include "core/acstr.hpp"
#include "core/solver.hpp"

/**
 * Constructive disjunction C_0 \/ C_1 \/ ... \/ C_{n-1} (a port of objcp's CPCDisjunction).
 *
 * Each clause is a conjunction of constraints stated over *clones* of the variables it
 * mentions (the originals). The clones live in a sub-solver that shares the main solver's
 * trail (so they backtrack with the search) but has its own propagation queue. On every
 * change of an original, each clause still alive
 *   1. narrows its clones to the originals' current domains, and
 *   2. runs the sub-solver's fixpoint on its own constraints only;
 * a failure kills the clause (until backtracking). If every clause is dead the disjunction
 * fails. Otherwise each original keeps only the values that some live clause allows:
 * D(x) <- D(x) /\ (U_k D(clone_k(x))), with D(clone_k(x)) = D(x) for a clause k that does
 * not mention x (so x is pruned only when every live clause mentions it).
 *
 * Usage:
 *    auto cd = Factory::cdisj(cp);
 *    cd->clause([&](CDisjunction::Clause& c) { c.post(Factory::equal(c[m],c[x],0)); });
 *    cd->clause([&](CDisjunction::Clause& c) { c.post(Factory::equal(c[m],c[y],0)); });
 *    cp->post(cd);
 * Inside a clause, state constraints over c[v] (the clause's clone of v), never over v.
 */
class CDisjunction : public Constraint {
public:
   typedef handle_ptr<CDisjunction> Ptr;
   class Clause {
      CDisjunction* _cd;
      int           _k;
   public:
      Clause(CDisjunction* cd,int k) : _cd(cd),_k(k) {}
      var<int>::Ptr operator[](const var<int>::Ptr& x);  // this clause's clone of x
      CPSolver::Ptr getSolver() const { return _cd->_sub;} // the solver of the clones
      void post(Constraint::Ptr c)     { _cd->_sub->post(c);}
      void post(ConstraintDesc::Ptr c) { _cd->_sub->post(c);}
   };
   CDisjunction(CPSolver::Ptr cp);
   /**
    * Add a clause: body(Clause&) states its constraints. A clause that fails while being
    * stated is dead from the start. Add every clause before posting the disjunction.
    */
   template <class F> void clause(F body) {
      const int k = newClause();
      Clause c(this,k);
      TRYFAIL
         body(c);
         _sub->fixpoint();
      ONFAIL
         _sub->clearQueue();
         _dead[k] = true;
      ENDFAIL
   }
   int nbClauses() const { return (int)_clones.size();}
   int nbAlive() const;
   void post() override;
   void propagate() override;
   void print(std::ostream& os) const override;
private:
   int newClause();
   int originalIndex(const var<int>::Ptr& x);   // index in _orig, added if new
   CPSolver::Ptr                           _cp;
   CPSolver::Ptr                           _sub;    // the clones' solver (shares _cp's trail)
   std::vector<var<int>::Ptr>              _orig;   // the originals, in order of first mention
   std::vector<std::vector<var<int>::Ptr>> _clones; // _clones[k][i]: clone of _orig[i] in clause k (null if unused)
   std::vector<trail<bool>>                _dead;   // _dead[k]: clause k failed on this path
};

namespace Factory {
   inline CDisjunction::Ptr cdisj(CPSolver::Ptr cp) { return new (cp) CDisjunction(cp);}
}

#endif
