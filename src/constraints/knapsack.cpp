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
         std::fill(T,T + nb,0);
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
