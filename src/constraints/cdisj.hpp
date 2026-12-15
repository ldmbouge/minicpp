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
 * @brief Constructive disjunction C_0 \/ C_1 \/ ... \/ C_{n-1} (a port of objcp's CPCDisjunction).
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
 * @par Reference
 * P. Van Hentenryck, H. Simonis, M. Dincbas. Constraint Satisfaction Using Constraint
 * Logic Programming. Artificial Intelligence 58, pp. 113-159, 1992.
 * @doi{10.1016/0004-3702(92)90006-J}
 */
class CDisjunction : public Constraint {
public:
   typedef handle_ptr<CDisjunction> Ptr;
   /**
    * @brief One clause of a CDisjunction, as seen by the body that states it.
    *
    * Gives the clause's clones of the original variables and posts constraints over
    * them in the sub-solver. Only valid inside the body passed to CDisjunction::clause.
    */
   class Clause {
      CDisjunction* _cd;   ///< the disjunction
      int           _k;    ///< the clause's index in it
   public:
      /**
       * @param cd the disjunction
       * @param k the clause's index in `cd`
       */
      Clause(CDisjunction* cd,int k) : _cd(cd),_k(k) {}
      /**
       * This clause's clone of `x`, created on first use with D(x)'s current domain
       * (holes included); later uses return the same clone.
       * @param x an original variable, of the main solver
       * @return the clone, a variable of the sub-solver
       */
      var<int>::Ptr operator[](const var<int>::Ptr& x);
      /** @return the sub-solver, which owns the clones and the clauses' constraints */
      CPSolver::Ptr getSolver() const { return _cd->_sub;}
      /**
       * Posts `c` in the sub-solver. A failure kills the clause (see CDisjunction::clause).
       * @param c a constraint over clones of this clause only
       */
      void post(Constraint::Ptr c)     { _cd->_sub->post(c);}
      /**
       * Posts `c` in the sub-solver. A failure kills the clause (see CDisjunction::clause).
       * @param c a constraint description over clones of this clause only
       */
      void post(ConstraintDesc::Ptr c) { _cd->_sub->post(c);}
   };
   /**
    * An empty disjunction: add its clauses with clause(), then post it with cp->post.
    * Prefer Factory::cdisj.
    * @param cp the main solver (the originals' solver)
    */
   CDisjunction(CPSolver::Ptr cp);
   /**
    * Add a clause: body(Clause&) states its constraints. A clause that fails while being
    * stated is dead from the start. Add every clause before posting the disjunction.
    * @param body a callable taking a `CDisjunction::Clause&`, which states the clause's
    *        constraints over `c[v]`, the clause's clones of the original variables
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
   /** @return the number of clauses, dead or alive */
   int nbClauses() const { return (int)_clones.size();}
   /** @return the number of clauses not dead on the current path */
   int nbAlive() const;
   /** Subscribes to every domain change of the originals, then propagates. */
   void post() override;
   /**
    * Narrows each live clause's clones to the originals and runs its fixpoint (a failure
    * kills the clause); fails if no clause is left, else restricts each original to the
    * union of its live clauses' clones (when every live clause mentions it). Allocates nothing.
    */
   void propagate() override;
   /**
    * Prints the number of clauses, how many are alive, and the ids of the originals.
    * @param os the output stream
    */
   void print(std::ostream& os) const override;
private:
   /** @return the index of a new clause, alive and with no clones yet */
   int newClause();
   /**
    * @param x an original variable
    * @return its index in _orig, appended (with no clone in any clause) if new
    */
   int originalIndex(const var<int>::Ptr& x);
   CPSolver::Ptr                           _cp;     ///< the main solver
   CPSolver::Ptr                           _sub;    ///< the clones' solver (shares _cp's trail)
   std::vector<var<int>::Ptr>              _orig;   ///< the originals, in order of first mention
   std::vector<std::vector<var<int>::Ptr>> _clones; ///< _clones[k][i]: clone of _orig[i] in clause k (null if unused)
   std::vector<trail<bool>>                _dead;   ///< _dead[k]: clause k failed on this path
};

namespace Factory {
   /**
    * Factory function that returns a new, empty constructive disjunction.
    * Add its clauses with CDisjunction::clause, then post it.
    * @param cp the solver of the variables the clauses mention
    * @return the disjunction
    * @see CDisjunction
    */
   inline CDisjunction::Ptr cdisj(CPSolver::Ptr cp) { return new (cp) CDisjunction(cp);}
}

#endif
