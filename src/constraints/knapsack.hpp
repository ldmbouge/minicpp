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

// Knapsack constraint: sum_i w[i] * x[i] == c with x[i] in {0,1}.
// The factory function (knapsack) is in constraint.hpp.

#pragma once

#include <cstdint>
#include <vector>
#include "core/intvar.hpp"
#include "core/acstr.hpp"

/**
 * @brief Domain consistent knapsack \f$\sum_i w_i x_i = c\f$, \f$x_i \in \{0,1\}\f$, \f$w_i \ge 0\f$.
 *
 * Trick's dynamic program (Objective-CP's CPKnapsack): the reachable partial sums of
 * the first i items form layer i of a graph; a value of x[i] or c is kept only if it
 * lies on a path from 0 to a value of D(c). Each propagation rebuilds the layers as
 * bitsets in O(n * max(c) / 64) instead of maintaining the graph incrementally.
 * Weights must be non-negative; c is restricted to [0, sum(w)].
 */
class Knapsack : public Constraint {
   std::vector<var<int>::Ptr> _x;
   std::vector<int>           _w;
   var<int>::Ptr              _c;
   int                     _nbWords;   // 64-bit words per layer, for sums 0..max(c) at post
   std::vector<uint64_t>   _fwd;       // layer i (sums of items 0..i-1) at [i * _nbWords]
   std::vector<uint64_t>   _bwd,_tmp;  // backward layer being built, and scratch
   std::vector<char>       _keep0,_keep1; // per item: value 0 / 1 supported
   // All working memory is allocated in post(): failNow() longjmps out of
   // propagate(), so locals with destructors would leak.
public:
   Knapsack(const std::vector<var<int>::Ptr>& x,const std::vector<int>& w,var<int>::Ptr c);
   void post() override;
   void propagate() override;
};
