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

#include "constraints/knapsack.hpp"
#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace {
   // dst = src << s (bit b of src moves to bit b + s), over nb words.
   inline void shiftUp(const uint64_t* src,uint64_t* dst,int s,int nb) {
      const int ws = s / 64,bs = s % 64;
      for (int k = nb - 1;k >= 0;k--) {
         const int from = k - ws;
         uint64_t v = 0;
         if (from >= 0) {
            v = src[from] << bs;
            if (bs && from >= 1) v |= src[from - 1] >> (64 - bs);
         }
         dst[k] = v;
      }
   }
   // dst = src >> s (bit b of src moves to bit b - s), over nb words.
   inline void shiftDown(const uint64_t* src,uint64_t* dst,int s,int nb) {
      const int ws = s / 64,bs = s % 64;
      for (int k = 0;k < nb;k++) {
         const int from = k + ws;
         uint64_t v = 0;
         if (from < nb) {
            v = src[from] >> bs;
            if (bs && from + 1 < nb) v |= src[from + 1] << (64 - bs);
         }
         dst[k] = v;
      }
   }
   inline bool intersects(const uint64_t* a,const uint64_t* b,int nb) {
      for (int k = 0;k < nb;k++)
         if (a[k] & b[k]) return true;
      return false;
   }
   inline bool test(const uint64_t* a,int v) { return (a[v / 64] >> (v % 64)) & 1; }
}

Knapsack::Knapsack(const std::vector<var<int>::Ptr>& x,const std::vector<int>& w,var<int>::Ptr c)
   : Constraint(c->getSolver()),_x(x),_w(w),_c(c),_nbWords(0)
{
   if (_x.size() != _w.size())
      throw std::invalid_argument("knapsack: as many weights as variables are needed");
   for (int wi : _w)
      if (wi < 0)
         throw std::invalid_argument("knapsack: weights must be non-negative");
}

void Knapsack::post()
{
   for (auto& xi : _x)
      xi->updateBounds(0,1);
   const long total = std::accumulate(_w.begin(),_w.end(),0L);
   _c->updateBounds(0,(int)std::min<long>(total,_c->max()));
   _nbWords = _c->max() / 64 + 1;
   const int n = (int)_x.size();
   _fwd.assign((size_t)(n + 1) * _nbWords,0);
   _bwd.assign(_nbWords,0);
   _tmp.assign(_nbWords,0);
   _keep0.assign(n,0);
   _keep1.assign(n,0);
   for (auto& xi : _x)
      xi->propagateOnDomainChange(this);
   _c->propagateOnDomainChange(this);
   propagate();
}

void Knapsack::propagate()
{
   const int n = (int)_x.size();
   const int U = _c->max();          // only sums 0..U matter
   const int nb = U / 64 + 1;        // words in use (<= _nbWords)
   const uint64_t lastMask = (U % 64 == 63) ? ~0ULL : ((1ULL << (U % 64 + 1)) - 1);

   // Forward: layer i+1 = sums reachable with items 0..i, capped at U.
   uint64_t* F = _fwd.data();
   std::fill(F,F + nb,0);
   F[0] = 1;
   for (int i = 0;i < n;i++) {
      const uint64_t* src = F + (size_t)i * _nbWords;
      uint64_t* dst = F + (size_t)(i + 1) * _nbWords;
      const bool has0 = _x[i]->contains(0),has1 = _x[i]->contains(1);
      if (has1) shiftUp(src,dst,_w[i],nb);
      else std::fill(dst,dst + nb,0);
      if (has0)
         for (int k = 0;k < nb;k++) dst[k] |= src[k];
      dst[nb - 1] &= lastMask;
   }

   // The sums of all items that are in D(c).
   uint64_t* B = _bwd.data();
   const uint64_t* Fn = F + (size_t)n * _nbWords;
   std::fill(B,B + nb,0);
   bool any = false;
   for (int v = _c->min();v <= U;v++)
      if (test(Fn,v) && _c->contains(v)) {
         B[v / 64] |= 1ULL << (v % 64);
         any = true;
      }
   if (!any) failNow();
   for (int v = _c->min();v <= U;v++)   // values of c with no packing
      if (_c->contains(v) && !test(B,v))
         _c->remove(v);

   // Backward: B = sums of items 0..i that can be completed into D(c).
   // x[i] = 0 is supported if F[i] meets B; x[i] = 1 if F[i] meets B >> w[i].
   char* keep0 = _keep0.data();
   char* keep1 = _keep1.data();
   uint64_t* T = _tmp.data();
   for (int i = n - 1;i >= 0;i--) {
      const uint64_t* Fi = F + (size_t)i * _nbWords;
      const bool has0 = _x[i]->contains(0),has1 = _x[i]->contains(1);
      keep0[i] = has0 && intersects(Fi,B,nb);
      if (has1) {
         shiftDown(B,T,_w[i],nb);
         keep1[i] = intersects(Fi,T,nb);
      } else {
         for (int k = 0;k < nb;k++)   // not std::fill: gcc 14 cannot tell nb > 0 and warns of a huge memset
            T[k] = 0;
         keep1[i] = false;
      }
      for (int k = 0;k < nb;k++)
         B[k] = ((has0 ? B[k] : 0) | T[k]) & Fi[k];
   }
   for (int i = 0;i < n;i++) {
      if (!keep0[i] && !keep1[i]) failNow();
      if (!keep0[i] && _x[i]->contains(0)) _x[i]->remove(0);
      if (!keep1[i] && _x[i]->contains(1)) _x[i]->remove(1);
   }
}

KnapsackLPBound::KnapsackLPBound(const std::vector<var<int>::Ptr>& x,const std::vector<int>& p,
                                 const std::vector<int>& w,int b,var<int>::Ptr obj)
   : Constraint(obj->getSolver()),_x(x),_p(p),_w(w),_b(b),_obj(obj),_order(x.size())
{
   if (p.size() != x.size() || w.size() != x.size())
      throw std::invalid_argument("knapsackLPBound: x, p and w must have the same size");
   for (auto j = 0u; j < x.size(); j++)
      if (p[j] < 0 || w[j] < 0)
         throw std::invalid_argument("knapsackLPBound: profits and weights must be non-negative");
   std::iota(_order.begin(),_order.end(),0);
   // decreasing p/w (cross-multiplied, exact; w == 0 first), ties by index
   std::sort(_order.begin(), _order.end(), [&](int a, int b) {
       const auto l = (long long)_p[a] * _w[b];
       const auto r = (long long)_p[b] * _w[a];
       return l > r || (l == r && a < b);
   });
}

long long KnapsackLPBound::lp(long long fp,long long cap,int skip) const
{
   long long ub = fp;
   for (const int j : _order) {
      if (j == skip || _x[j]->isBound()) continue;
      if (_w[j] <= cap) {
          ub  += _p[j];
          cap -= _w[j];
      } else {
          ub += (long long)_p[j] * cap / _w[j];
          break;
      }   // fractional item, rounded down
   }
   return ub;
}

void KnapsackLPBound::post()
{
   for (auto& xj : _x) {
      xj->updateBounds(0,1);
      xj->propagateOnBoundChange(this);
   }
   _obj->propagateOnBoundChange(this);
   propagate();
}

void KnapsackLPBound::propagate()
{
   // fp: profit of the items already packed (x_j bound to 1);
   // cap: capacity of the row left after packing them.
   long long fp = 0, cap = _b;
   for (auto j = 0u; j < _x.size(); j++)
      if (_x[j]->isBound() && _x[j]->min() == 1) {
         fp += _p[j];
         cap -= _w[j];
      }
   if (cap < 0)                                // the packed items already overflow the row
      failNow();

   // 1. Bound. ub = fp + the best (fractional) fill of cap with the free items: no
   //    solution below this node earns more, so the profit obj is at most ub.
   const long long ub = lp(fp,cap,-1);
   if (ub < _obj->max())
      _obj->removeAbove((int)ub);

   // 2. Shaving on the LP. Branch and bound keeps min(obj) above the incumbent, so every
   //    solution still wanted earns at least `target`. As in shaving, each free x_j is
   //    probed with both of its values, and a value whose probe fails is removed. The
   //    probe is not a full propagation, only this row's LP bound recomputed with x_j
   //    forced: it fails when that bound drops below target. Nothing is posted or
   //    trailed, so a probe costs O(n) and a pass O(n^2). This is reduced-cost fixing
   //    done exactly: the usual O(1) test, ub - |p_j - lambda w_j| < target, is weaker.
   const long long target = _obj->min();
   if (ub < target)                            // nothing below this node is good enough
      failNow();
   for (auto j = 0u; j < _x.size(); j++) {
      if (_x[j]->isBound()) continue;
      // Probe x_j = 0: the bound without item j. If it fails, j must be packed.
      if (lp(fp,cap,(int)j) < target) {
         _x[j]->assign(1);
         // j is now bound to 1, and lp() skips bound items, so its profit and weight
         // must go into fp and cap for the tests on the next items.
         fp += _p[j];
         cap -= _w[j];
         if (cap < 0) failNow();
         continue;
      }
      // Probe x_j = 1: pack j first, then bound the rest. If j does not fit, or the
      // probe fails, j must be left out.
      if (_w[j] > cap || lp(fp + _p[j],cap - _w[j],(int)j) < target)
         _x[j]->remove(1);
   }
   // One pass, not a shaving fixpoint: an item probed before a later fixing is not
   // probed again here. But each fixing changes an x_j, which schedules this constraint
   // again (fixpoint() clears its scheduled flag before calling propagate()), so the
   // solver repeats the pass until nothing changes.
}
