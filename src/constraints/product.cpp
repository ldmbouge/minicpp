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

#include <algorithm>
#include <climits>
#include <cmath>
#include "core/constraint.hpp"

namespace {
   using ll = long long;

   ll floorDiv(ll a,ll b) { ll q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }
   ll ceilDiv(ll a,ll b)  { ll q = a / b; return (a % b != 0 && ((a < 0) == (b < 0))) ? q + 1 : q; }
   int clip(ll v) { return (int)std::clamp(v,(ll)INT_MIN,(ll)INT_MAX); }

   // Hull of {x : x * y in [zl,zu] for some y in [yl,yu]}, where 0 is not in [yl,yu].
   // The quotient of two intervals is the hull of the four corner quotients;
   // rounding each corner inwards (ceil for the low end, floor for the high
   // end) keeps the integers only.
   void quotient(ll zl,ll zu,ll yl,ll yu,ll& lo,ll& hi)
   {
      lo = std::min({ceilDiv(zl,yl),ceilDiv(zl,yu),ceilDiv(zu,yl),ceilDiv(zu,yu)});
      hi = std::max({floorDiv(zl,yl),floorDiv(zl,yu),floorDiv(zu,yl),floorDiv(zu,yu)});
   }

   // Narrow x so that x * y in z. Returns without pruning when x is not
   // constrained (0 in z and 0 in y: x * 0 = 0 fits whatever x is).
   void narrowFactor(var<int>::Ptr x,var<int>::Ptr y,var<int>::Ptr z)
   {
      const ll zl = z->min(),zu = z->max();
      const ll yl = y->min(),yu = y->max();
      const bool zHasZero = zl <= 0 && 0 <= zu;
      if (zHasZero && y->contains(0))
         return;
      ll lo = LLONG_MAX,hi = LLONG_MIN;
      if (yl < 0) {                  // negative part of y: [yl, min(yu,-1)]
         ll l,h;
         quotient(zl,zu,yl,std::min(yu,-1LL),l,h);
         lo = std::min(lo,l);hi = std::max(hi,h);
      }
      if (yu > 0) {                  // positive part of y: [max(yl,1), yu]
         ll l,h;
         quotient(zl,zu,std::max(yl,1LL),yu,l,h);
         lo = std::min(lo,l);hi = std::max(hi,h);
      }
      if (lo > hi)                   // y == 0 only, and 0 not in z
         failNow();
      x->updateBounds(clip(lo),clip(hi));
      if (!zHasZero)                 // z != 0 forces x != 0
         x->remove(0);
   }
}

void Product::post()
{
   _x->propagateOnBoundChange(this);
   _y->propagateOnBoundChange(this);
   _z->propagateOnBoundChange(this);
   propagate();
}

void Product::propagate()
{
   // Bounds only move inwards, so this loop terminates.
   while (true) {
      const int sx = _x->size(),sy = _y->size(),sz = _z->size();
      const ll xl = _x->min(),xu = _x->max(),yl = _y->min(),yu = _y->max();
      const ll c[4] = {xl * yl,xl * yu,xu * yl,xu * yu};
      _z->updateBounds(clip(*std::min_element(c,c + 4)),clip(*std::max_element(c,c + 4)));
      narrowFactor(_x,_y,_z);
      narrowFactor(_y,_x,_z);
      if (_x->size() == sx && _y->size() == sy && _z->size() == sz)
         break;
   }
   if (_x->isBound() && _y->isBound())
      setActive(false);
}

void Square::post()
{
   _z->removeBelow(0);
   _x->propagateOnDomainChange(this);
   _z->propagateOnDomainChange(this);
   propagate();
}

void Square::propagate()
{
   while (true) {
      const int sx = _x->size(),sz = _z->size();
      // x: |x| <= floor(sqrt(zmax)), and x^2 in D(z).
      const ll zu = _z->max();
      ll r = (ll)std::sqrt((double)zu);
      while (r * r > zu) r--;
      while ((r + 1) * (r + 1) <= zu) r++;
      _x->updateBounds(clip(-r),clip(r));
      for (int v = _x->min(); v <= _x->max(); v++)
         if (_x->contains(v) && !_z->contains(clip((ll)v * v)))
            _x->remove(v);
      // z: bounds from x, then the values that are not a square of some x.
      const ll xl = _x->min(),xu = _x->max();
      const ll lo = (xl <= 0 && 0 <= xu) ? 0 : std::min(xl * xl,xu * xu);
      const ll hi = std::max(xl * xl,xu * xu);
      _z->updateBounds(clip(lo),clip(hi));
      if (_z->size() <= 4096) {
         for (int w = _z->min(); w <= _z->max(); w++) {
            if (!_z->contains(w)) continue;
            ll s = (ll)std::sqrt((double)w);
            while (s * s > w) s--;
            while ((s + 1) * (s + 1) <= w) s++;
            const bool ok = s * s == w && (_x->contains(clip(s)) || _x->contains(clip(-s)));
            if (!ok)
               _z->remove(w);
         }
      }
      if (_x->size() == sx && _z->size() == sz)
         break;
   }
   if (_x->isBound())
      setActive(false);
}
