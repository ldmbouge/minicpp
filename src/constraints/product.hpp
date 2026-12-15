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

// Non-linear arithmetic constraints: z == x * y and z == x^2.
// Factory functions (mul, square, div and operator*) are in constraint.hpp.

#pragma once

#include "core/intvar.hpp"
#include "core/acstr.hpp"

/**
 * @brief Bounds consistent product \f$z = x \cdot y\f$ over integer variables of any sign.
 *
 * The bounds of each variable are narrowed from the interval product (for z) or
 * the interval quotient (for x and y, splitting the divisor around 0) of the
 * other two, until a fixpoint. Products are computed on 64 bits.
 * Use Square when x and y are the same variable: it is stronger.
 */
class Product : public Constraint { // z == x * y
   var<int>::Ptr _x,_y,_z;
public:
   Product(var<int>::Ptr x,var<int>::Ptr y,var<int>::Ptr z)
      : Constraint(x->getSolver()),_x(x),_y(y),_z(z) {}
   void post() override;
   void propagate() override;
};

/**
 * @brief Square \f$z = x^2\f$.
 *
 * Domain consistent on x (a value of x is kept only if its square is in z).
 * On z it removes the values that are not squares of a value of x when z's
 * domain is small (at most 4096 values); otherwise it narrows z's bounds only.
 */
class Square : public Constraint { // z == x^2
   var<int>::Ptr _x,_z;
public:
   Square(var<int>::Ptr x,var<int>::Ptr z)
      : Constraint(x->getSolver()),_x(x),_z(z) {}
   void post() override;
   void propagate() override;
};
