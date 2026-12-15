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

#include "constraints/cdisj.hpp"

CDisjunction::CDisjunction(CPSolver::Ptr cp)
   : Constraint(cp),
     _cp(cp),
     _sub(new (cp) CPSolver(cp.get()))
{}

int CDisjunction::newClause()
{
   _clones.emplace_back(_orig.size());
   _dead.emplace_back(_cp->getStateManager(),false);
   return (int)_clones.size() - 1;
}

int CDisjunction::originalIndex(const var<int>::Ptr& x)
{
   for(auto i = 0u; i < _orig.size(); i++)
      if (_orig[i].get() == x.get())
         return i;
   _orig.push_back(x);
   return (int)_orig.size() - 1;
}

var<int>::Ptr CDisjunction::Clause::operator[](const var<int>::Ptr& x)
{
   const auto i = (std::size_t)_cd->originalIndex(x);
   auto& row = _cd->_clones[_k];
   if (i >= row.size())
      row.resize(i + 1);
   if (!row[i]) {                     // first mention of x in this clause: clone D(x)
      auto cx = Factory::makeIntVar(_cd->_sub,x->min(),x->max());
      for(int v = x->min() + 1; v < x->max(); v++)
         if (!x->contains(v))
            cx->remove(v);
      row[i] = cx;
   }
   return row[i];
}

int CDisjunction::nbAlive() const
{
   int n = 0;
   for(const auto& d : _dead)
      n += !d.value();
   return n;
}

void CDisjunction::post()
{
   for(auto& x : _orig)
      x->propagateOnDomainChange(this);
   propagate();
}

// Nothing below allocates: failNow() longjmps out of propagate().
void CDisjunction::propagate()
{
   const int nbC = (int)_clones.size();
   const int nbO = (int)_orig.size();
   int alive = 0;
   for(int k = 0; k < nbC; k++) {
      if (_dead[k].value())
         continue;
      const auto& row = _clones[k];
      const unsigned long long before = _sub->getPropagations();
      TRYFAIL
         // 1. clones <- clones /\ originals (each change schedules the clause's constraints)
         for(auto i = 0u; i < row.size(); i++) {
            if (!row[i]) continue;
            const auto& x  = _orig[i];
            const auto& cx = row[i];
            cx->updateBounds(x->min(),x->max());
            for(int v = cx->min() + 1; v < cx->max(); v++)
               if (cx->contains(v) && !x->contains(v))
                  cx->remove(v);
         }
         // 2. the clause's own fixpoint, on the clones only
         _sub->fixpoint();
         alive++;
      ONFAIL
         _sub->clearQueue();
         _dead[k] = true;
      ENDFAIL
      _cp->addPropagations(_sub->getPropagations() - before);
   }
   if (alive == 0)
      failNow();
   // 3. originals <- originals /\ union of the live clauses' clones
   for(int i = 0; i < nbO; i++) {
      const auto& x = _orig[i];
      bool everyLiveClauseMentionsX = true;
      int lo = INT32_MAX, hi = INT32_MIN;
      for(int k = 0; k < nbC && everyLiveClauseMentionsX; k++) {
         if (_dead[k].value()) continue;
         const auto& row = _clones[k];
         if (i >= (int)row.size() || !row[i]) {
            everyLiveClauseMentionsX = false;
            break;
         }
         lo = std::min(lo,row[i]->min());
         hi = std::max(hi,row[i]->max());
      }
      if (!everyLiveClauseMentionsX)
         continue;                    // some live clause leaves x unconstrained
      x->updateBounds(lo,hi);
      for(int v = x->min() + 1; v < x->max(); v++) {
         if (!x->contains(v)) continue;
         bool supported = false;
         for(int k = 0; k < nbC && !supported; k++)
            supported = !_dead[k].value() && _clones[k][i]->contains(v);
         if (!supported)
            x->remove(v);
      }
   }
}

void CDisjunction::print(std::ostream& os) const
{
   os << "cdisj(" << _clones.size() << " clauses, " << nbAlive() << " alive, over";
   for(const auto& x : _orig)
      os << " x" << x->getId();
   os << ")";
}
