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

#ifndef __TABLE_H
#define __TABLE_H

#include <set>
#include <array>
#include <map>
#include <algorithm>
#include <iomanip>
#include <stdint.h>
#include "core/matrix.hpp"
#include "core/intvar.hpp"
#include "core/acstr.hpp"
#include "util/bitset.hpp"

/**
 * @brief Positive table: the tuple of variables equals one of the rows (Compact-Table).
 * @gccat{in_relation}
 * @par Reference
 * J. Demeulenaere, R. Hartert, C. Lecoutre, G. Perez, L. Perron, J.-C. Régin, P. Schaus.
 * Compact-Table: Efficiently Filtering Table Constraints with Reversible Sparse Bit-Sets.
 * CP 2016, LNCS 9892, pp. 207-223. @doi{10.1007/978-3-319-44953-1_14}
 */
class TableCT : public Constraint {
   class Entry {
      const int _index;
      const int _min;
      const int _max;
   public:
      Entry(int index, int min, int max) :
         _index(index),
         _min(min),
         _max(max)
      {}
      int getIndex() const noexcept  { return _index;}
      int getMin() const noexcept    { return _min;}
      int getMax() const noexcept    { return _max;}
   };
   std::map<int, Entry>                                _entries;
   std::vector<std::vector<StaticBitSet<>>>            _supports;
   std::vector<std::vector<int>>                       _table;
   std::vector<std::vector<int>>                       _residues;
   SparseBitSet<>                                      _currTable;
   std::vector<var<int>::Ptr>                          _vars;
   std::vector<var<int>::Ptr>                          _Sval;
   std::vector<var<int>::Ptr>                          _Ssup;
   std::vector<trail<int>>                             _lastSizes;
   void                                                filterDomains();
   void                                                updateTable();
public:
   template <class Vec> TableCT(const Vec& x, const std::vector<std::vector<int>>& table)
      : Constraint(x[0]->getSolver()),
        _table(table),
        _currTable(x[0]->getSolver()->getStateManager(), x[0]->getStore(), table.size())  // build SparseBitSet for vectors in table
   {
      for (const auto& vp : x) 
         _vars.push_back(vp);
   }
   ~TableCT() {}
   void post() override;
   void propagate() override;
};

/**
 * @brief Negative table: the tuple of variables equals none of the rows (Compact-Table for negative tables).
 * @par Reference
 * H. Verhaeghe, C. Lecoutre, P. Schaus. Extending Compact-Table to Negative and Short Tables.
 * AAAI 2017, pp. 3951-3957. @doi{10.1609/aaai.v31i1.11127}
 */
class NegTableCT : public Constraint { // no row of table may equal (x0,...,xk)
   std::vector<var<int>::Ptr>                          _vars;
   std::vector<std::vector<int>>                       _table;     // forbidden tuples, duplicates removed
   std::vector<int>                                    _mins;      // initial min of each variable
   std::vector<std::vector<StaticBitSet<>>>            _conflicts; // _conflicts[i][v - _mins[i]] = tuples with x_i = v
   // Working memory of propagate(), sized in post(): failNow() longjmps out of
   // propagate(), so locals owning memory would leak.
   StaticBitSet<>                                      _menacing;   ///< tuples whose every value is still in its domain
   StaticBitSet<>                                      _conflictsi; ///< tuples compatible with D(x_i) (scratch for _menacing)
   std::vector<long long>                              _sizes;      ///< domain sizes, read once per propagation
public:
   template <class Vec> NegTableCT(const Vec& x, const std::vector<std::vector<int>>& table)
      : Constraint(x[0]->getSolver()),
        _table(table)
   {
      for (const auto& vp : x)
         _vars.push_back(vp);
   }
   ~NegTableCT() {}
   void post() override;
   void propagate() override;
};

namespace Factory {
   template <class Vec, class T> Constraint::Ptr table(const Vec& x, const T& table) {
      return new (x[0]->getSolver()) TableCT(x, table);
   }
   template <class Vec, class T> Constraint::Ptr negTable(const Vec& x, const T& table) {
      return new (x[0]->getSolver()) NegTableCT(x, table);
   }
};

#endif
