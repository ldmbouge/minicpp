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

#include <limits>
#include "profile.hpp"
#include <assert.h>
#include <algorithm>

void Profile::build(const Rectangle* ar,std::size_t sz)
{
   const std::size_t np = sz * 2 + 2;
   if (_point.size() < np)   _point.resize(np);     // grow only: no allocation once sized
   if (_profile.size() < np) _profile.resize(np);
   _psz = 0;
   for (auto i = 0u; i < sz; i++) {
      _point[i]      = Point { ar[i]._start,   ar[i]._height };
      _point[i + sz] = Point { ar[i]._end  , - ar[i]._height };
   }
   _point[2 * sz]     = Point { std::numeric_limits<int>::min(), 0 };
   _point[2 * sz + 1] = Point { std::numeric_limits<int>::max(), 0 };
   const auto first = _point.begin(), last = _point.begin() + np;
   std::sort(first, last,
             [](const auto& p1,const auto& p2) { return p1._key < p2._key; });
   int sweepHeight = 0;
   int sweepTime = first->_key;
   for (auto it = first; it != last; ++it) {
      const auto [t,h] = *it;
      if (t != sweepTime) {
         assert(_psz < np);
         _profile[_psz++] = Rectangle(sweepTime, t, sweepHeight);
         sweepTime = t;
      }
      sweepHeight += h;
   }
}
