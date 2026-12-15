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
 * @par Reference
 * M. A. Trick. A Dynamic Programming Approach for Consistency and Propagation for
 * Knapsack Constraints. Annals of Operations Research 118, pp. 73-84, 2003.
 * @doi{10.1023/A:1021801522545}
 */
class Knapsack : public Constraint {
   std::vector<var<int>::Ptr> _x;      ///< the items' 0/1 variables
   std::vector<int>           _w;      ///< the items' weights
   var<int>::Ptr              _c;      ///< the total weight
   // All working memory is allocated in post(): failNow() longjmps out of
   // propagate(), so locals with destructors would leak.
   int                     _nbWords;   ///< 64-bit words per layer, for sums 0..max(c) at post
   std::vector<uint64_t>   _fwd;       ///< layer i (sums of items 0..i-1) at [i * _nbWords]
   std::vector<uint64_t>   _bwd;       ///< backward layer being built (working memory)
   std::vector<uint64_t>   _tmp;       ///< scratch layer (working memory)
   std::vector<char>       _keep0;     ///< per item: value 0 supported (working memory)
   std::vector<char>       _keep1;     ///< per item: value 1 supported (working memory)
public:
   /**
    * @param x the items' 0/1 variables
    * @param w the items' weights, one per variable, non-negative
    * @param c the total weight
    * @throws std::invalid_argument if `w` and `x` differ in size or a weight is negative
    */
   Knapsack(const std::vector<var<int>::Ptr>& x,const std::vector<int>& w,var<int>::Ptr c);
   /** Restricts every x[i] to {0,1} and c to [0, sum(w)], sizes the working memory, then propagates. */
   void post() override;
   /** Rebuilds the forward and backward layers and removes the unsupported values of the x[i] and c. */
   void propagate() override;
};

/**
 * @brief Dantzig bound linking one knapsack row to a profit objective, for 0/1 variables.
 *
 * The bound:
 *    obj = sum_j p_j x_j  (stated elsewhere)  and  sum_j w_j x_j <= b
 *    ==>  obj <= LP(x) = the optimum of the LP relaxation of the row, given the fixed x_j.
 * LP(x) is the greedy fill of the remaining capacity with the free items in decreasing
 * p_j / w_j order, the last item taken fractionally (rounded down). Propagation:
 *  - bound:  obj <= LP(x);
 *  - shaving on the LP: each free x_j is probed with both values, and v is removed when
 *    LP(x | x_j = v) < min(obj). The probe is this bound alone, not a full propagation
 *    (an exact form of reduced-cost fixing).
 * Profits and weights must be non-negative. propagate() allocates nothing.
 * @par Reference
 * G. B. Dantzig. Discrete-Variable Extremum Problems. Operations Research 5(2),
 * pp. 266-288, 1957. @doi{10.1287/opre.5.2.266}
 */
class KnapsackLPBound : public Constraint {
   std::vector<var<int>::Ptr> _x;       ///< the items' 0/1 variables
   std::vector<int>           _p;       ///< the items' profits
   std::vector<int>           _w;       ///< the items' weights in this row
   int                        _b;       ///< the row's capacity
   var<int>::Ptr              _obj;     ///< the profit, equal to sum_j p_j x_j
   std::vector<int>           _order;   ///< items by decreasing p_j / w_j, ties by index (set in the constructor)
   /**
    * The LP bound of the free items: fp plus the greedy fill of cap with the unbound
    * items other than `skip`, in _order, the last one taken fractionally (rounded down).
    * @param fp the profit already counted (the packed items, and any item forced in)
    * @param cap the capacity left for the free items
    * @param skip an item to leave out, or -1 for none
    * @return an upper bound on the profit of any completion
    */
   long long lp(long long fp,long long cap,int skip) const;
public:
   /**
    * @param x the items' 0/1 variables
    * @param p the items' profits, one per variable, non-negative
    * @param w the items' weights in this row, one per variable, non-negative
    * @param b the row's capacity
    * @param obj a variable equal to sum_j p_j x_j (stated elsewhere)
    * @throws std::invalid_argument if `p`, `w` and `x` differ in size or an entry of `p` or `w` is negative
    */
   KnapsackLPBound(const std::vector<var<int>::Ptr>& x,const std::vector<int>& p,
                   const std::vector<int>& w,int b,var<int>::Ptr obj);
   /** Restricts every x[j] to {0,1}, subscribes to the bounds of the x[j] and obj, then propagates. */
   void post() override;
   /**
    * Bounds obj by LP(x), then shaves each free x[j] on that bound: O(n) for the bound,
    * O(n^2) for the shaving. Allocates nothing.
    */
   void propagate() override;
};
