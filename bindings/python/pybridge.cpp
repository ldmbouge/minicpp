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
 *
 * Contributions by Waldemar Cruz, Rebecca Gentzel, Willem Jan Van Hoeve
 */

#include <pybind11/pybind11.h>
#include <pybind11/operators.h>
#include <pybind11/functional.h>
#include <pybind11/stl.h>
#include <pybind11/stl_bind.h>

#include <sstream>
#include "core/store.hpp"
#include "core/solver.hpp"
#include "core/avar.hpp"
#include "core/intvar.hpp"
#include "core/acstr.hpp"
#include "core/matrix.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"
#include "constraints/table.hpp"
#include "constraints/lex.hpp"
#include "constraints/regular.hpp"

namespace py = pybind11;

PYBIND11_DECLARE_HOLDER_TYPE(T, handle_ptr<T>,true);
PYBIND11_DECLARE_HOLDER_TYPE(T, strict_ptr<T>,true);
PYBIND11_MAKE_OPAQUE(Factory::Veci);
//PYBIND11_MAKE_OPAQUE(std::vector<var<int>::Ptr>);
                     
PYBIND11_MODULE(minicpp,m) {
   m.doc() = "MiniCPP Plugin for Python";

   //py::bind_vector<std::vector<var<int>::Ptr>>(m, "VectorVarInt");

   py::register_exception_translator([](std::exception_ptr p) {
                                        // Only the solver's failure (a thrown Status) becomes "FAIL";
                                        // anything else escapes to pybind11's standard translators
                                        // (std::invalid_argument -> ValueError, ...).
                                        try {
                                           if (p) std::rethrow_exception(p);
                                        } catch (Status) {
                                           PyErr_SetString(PyExc_RuntimeError, "FAIL");
                                        }
                                     });
   
   py::class_<Branches>(m,"Branches")
      .def(py::init<>())
      .def(py::init<std::function<void(void)>,std::function<void(void)>>(),py::keep_alive<1,2>())
      // Branches([f1, ..., fn]): n alternatives, tried left to right.
      .def(py::init<std::vector<std::function<void(void)>>>());
   
   //py::class_<Chooser>(m,"Chooser");
   py::class_<AVar,AVar::Ptr>(m,"AVar");
   py::class_<ConstraintDesc,ConstraintDesc::Ptr>(m,"ConstraintDesc");
      // .def("__repr__",[](const ConstraintDesc& s) {
      //    std::ostringstream str;
      //    s.print(str);
      //    return str.str();         
      // });
   py::class_<Constraint,Constraint::Ptr>(m,"Constraint")
      .def("post",&Constraint::post)
      .def("propagate",&Constraint::propagate)
      .def("setSchedule",&Constraint::setScheduled)
      .def("isScheduled",&Constraint::isScheduled)
      .def("setActive",&Constraint::setActive)
      .def("isActive",&Constraint::isActive)
      .def("__repr__",[](const Constraint& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });

   py::class_<Automaton,Automaton::Ptr>(m,"Automaton")
      .def_property_readonly("start",&Automaton::getStart)
      .def_property_readonly("finals",&Automaton::getFinals);
   py::class_<Objective,Objective::Ptr>(m,"Objective")
      .def("tighten",&Objective::tighten)
      .def("value",&Objective::value);

   py::class_<var<int>,AVar,var<int>::Ptr>(m,"VarInt")
      .def_property_readonly("min",&var<int>::min,"The smallest value in the domain")
      .def_property_readonly("max",&var<int>::max)
      .def_property_readonly("size",&var<int>::size)
      .def_property_readonly("isBound",&var<int>::isBound)
      .def("contains",&var<int>::contains)
      .def("assign",&var<int>::assign)
      .def("remove",&var<int>::remove)
      .def("removeBelow",&var<int>::removeBelow)
      .def("removeAbove",&var<int>::removeAbove)
      .def("updateBounds",&var<int>::updateBounds)
      .def("__neg__",[](const var<int>::Ptr& s)        { return Factory::operator-(s);},py::is_operator())
      .def("__mul__",[](const var<int>::Ptr& s,int a)  { return Factory::operator*(s,a);},py::is_operator())
      .def("__rmul__",[](const var<int>::Ptr& s,int a) { return Factory::operator*(s,a);},py::is_operator())
      .def("__add__",[](const var<int>::Ptr& s,int a)  { return Factory::operator+(s,a);},py::is_operator())
      .def("__radd__",[](const var<int>::Ptr& s,int a) { return Factory::operator+(s,a);},py::is_operator())
      .def("__sub__",[](const var<int>::Ptr& s,int a)  { return Factory::operator-(s,a);},py::is_operator())
      .def("__ne__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::operator!=(a,b);},py::is_operator())
      .def("__eq__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::equal(a,b,0);},py::is_operator())
      .def("__ne__",[](const var<int>::Ptr& a,int b) {
         decltype(Factory::operator!=(a,b)) rv;   // no return inside TRYFAIL: it would skip ONFAIL's restore
         TRYFAIL {
            rv = Factory::operator!=(a,b);
         } ONFAIL {
            //std::cout << "failure in x!=" << b << std::endl;
            throw Failure; // convert longjmp/setjmp back to C++ exception to go through pybind layer
         } ENDFAIL
         return rv;
      },py::is_operator())
      .def("__eq__",[](const var<int>::Ptr& a,int b) {
         decltype(Factory::operator==(a,b)) rv;   // no return inside TRYFAIL: it would skip ONFAIL's restore
         TRYFAIL {
            rv =  Factory::operator==(a,b);
            //std::cout << "Got: ";
            //rv->print(std::cout);
            //std::cout << "\n";
         } ONFAIL {
	    //std::cout << "failure in x==" << b << std::endl;
            throw Failure; // convert longjmp/setjmp back to C++ exception to go through pybind layer
         } ENDFAIL
         return rv;
      },py::is_operator())
      .def("__le__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::operator<=(a,b);},py::is_operator())
      .def("__ge__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::operator>=(a,b);},py::is_operator())
      .def("__le__",[](const var<int>::Ptr& a,int b) { return Factory::operator<=(a,b);},py::is_operator())
      .def("__ge__",[](const var<int>::Ptr& a,int b) { return Factory::operator>=(a,b);},py::is_operator())
      .def("__repr__",[](const var<int>& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });
   py::class_<var<bool>,AVar,var<bool>::Ptr>(m,"VarBool")
      .def(py::init<CPSolver::Ptr&>())
      .def("isTrue",&var<bool>::isTrue)
      .def("isFalse",&var<bool>::isFalse)
      .def("assign",&var<bool>::assign)
      // b == c / b != c with a Boolean constant: constraints to post (no propagation yet).
      .def("__eq__",[](const var<bool>::Ptr& x,bool c) { return Factory::operator==(x,c);},py::is_operator())
      .def("__ne__",[](const var<bool>::Ptr& x,bool c) { return Factory::operator!=(x,c);},py::is_operator())
      // b * a / a * b with an int constant: an integer view equal to a*b (no constraint posted).
      .def("__mul__",[](const var<bool>::Ptr& x,int a) { return Factory::operator*(x,a);},py::is_operator())
      .def("__rmul__",[](const var<bool>::Ptr& x,int a) { return Factory::operator*(x,a);},py::is_operator())
      // x * y on Booleans: a fresh Boolean equal to x && y (Factory::operator*).
      .def("__mul__",[](const var<bool>::Ptr& x,const var<bool>::Ptr& y) {
         var<bool>::Ptr rv;   // no return inside TRYFAIL: it would skip ONFAIL's restore
         TRYFAIL {
            rv = Factory::operator*(x,y);
         } ONFAIL {
            throw Failure;
         } ENDFAIL
         return rv;
      },py::is_operator())
      .def("__repr__",[](const var<bool>& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });

   
   py::class_<CPSolver,CPSolver::Ptr>(m,"CPSolver")
      .def("fixpoint",&CPSolver::fixpoint)
      .def("post",static_cast<void (*)(CPSolver::Ptr,Constraint::Ptr,bool)>([](CPSolver::Ptr cp,Constraint::Ptr c,bool enforceFixPoint) {
         TRYFAIL {            
            cp->post(c,enforceFixPoint);
         } ONFAIL {
	   //std::cout << "failure caught(1) ..." << std::endl;
	   throw Failure; // rethrow C++ style to go across the python boundary
         } ENDFAIL         
              }),
         py::arg("c"),
         py::arg("enforceFixPoint")=true,
         "Post the constraint `c` and runs the fixpoint as required.")
      .def("post",static_cast<void(*)(CPSolver::Ptr,ConstraintDesc::Ptr,bool)>([](CPSolver::Ptr cp,ConstraintDesc::Ptr c,bool enforceFixPoint) {
	//std::cout << "post(ConstraintDesc::Ptr) " << c.get() << "\n";
         TRYFAIL {            
            cp->post(c,enforceFixPoint);
         } ONFAIL {
	    //std::cout << "failure caught(2) ..." << std::endl;
	    throw Failure; // rethrow C++ style
         } ENDFAIL         
              }),
         py::arg("c"),
         py::arg("enforceFixPoint")=true,
         "Post the constraint `c` and runs the fixpoint as required.")
      .def("__repr__",[](const CPSolver& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });

   py::class_<Storage,Storage::Ptr>(m,"Storage");
   py::class_<stl::StackAdapter<var<int>::Ptr,Storage::Ptr>>(m,"Alloci");
   py::class_<EVec<var<int>::Ptr,stl::StackAdapter<var<int>::Ptr,Storage::Ptr>>>(m,"VecIntVar")
      .def("__getitem__",[](const Factory::Veci& s,size_t i) { return s[i];})
      // xs[y] with a variable index: a fresh variable equal to xs[y] (Factory::elementVar).
      .def("__getitem__",[](const Factory::Veci& s,var<int>::Ptr y) {
         var<int>::Ptr rv;   // no return inside TRYFAIL: it would skip ONFAIL's restore
         TRYFAIL {
            rv = Factory::elementVar(s,y);
         } ONFAIL {
            throw Failure;
         } ENDFAIL
         return rv;
      })
      .def("__setitem__",[](Factory::Veci& s,size_t i,var<int>::Ptr e) { s[i] = e;})
      .def("__len__",[](const Factory::Veci& s) { return s.size();})
      .def("__iter__",[](const Factory::Veci& s) { return py::make_iterator(s.begin(),s.end(),pybind11::return_value_policy::reference_internal);},py::keep_alive<0,1>())
      .def("__repr__",[](const Factory::Veci& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });
   py::class_<EVec<var<bool>::Ptr,stl::StackAdapter<var<bool>::Ptr,Storage::Ptr>>>(m,"VecBoolVar")
      .def("__getitem__",[](const Factory::Vecb& s,size_t i) { return s[i];})
      .def("__setitem__",[](Factory::Vecb& s,size_t i,var<bool>::Ptr e) { s[i] = e;})
      .def("__len__",[](const Factory::Vecb& s) { return s.size();})
      .def("__iter__",[](const Factory::Vecb& s) { return py::make_iterator(s.begin(),s.end(), pybind11::return_value_policy::reference_internal);},py::keep_alive<0,1>())
      .def("__repr__",[](const Factory::Vecb& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });

   py::class_<SearchStatistics>(m,"SearchStatistics")
      .def(py::init<>())
      .def("incrFailures",&SearchStatistics::incrFailures)
      .def("incrNodes",&SearchStatistics::incrNodes)
      .def("incrSolutions",&SearchStatistics::incrSolutions)
      .def("setNotCompleted",&SearchStatistics::setNotCompleted)
      .def("numberOfFailures",&SearchStatistics::numberOfFailures)
      .def("numberOfNodes",&SearchStatistics::numberOfNodes)
      .def("numberOfSolutions",&SearchStatistics::numberOfSolutions)
      .def("getCompleted",&SearchStatistics::getCompleted)
      .def("__repr__",[](const SearchStatistics& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });      
      
   py::class_<DFSearch>(m,"DFSearch")
      .def(py::init<CPSolver::Ptr,std::function<Branches(void)>>())
      .def("onSolution",&DFSearch::onSolution<std::function<void(void)>>)
      .def("onFailure",&DFSearch::onFailure<std::function<void(void)>>)
      .def("solve",py::overload_cast<>(&DFSearch::solve))
      .def("solve",py::overload_cast<std::function<bool(const SearchStatistics&)>>(&DFSearch::solve))
      // .def("solve",[](DFSearch& s,std::function<bool(const SearchStatistics&)> lim) {
      //    auto stat = s.solve(lim); // this was for debugging purposes.
      //    return stat;
      // })
      .def("solve",py::overload_cast<SearchStatistics&,std::function<bool(const SearchStatistics&)>>(&DFSearch::solve))
      .def("solveSubjectTo",&DFSearch::solveSubjectTo)
      .def("optimize",py::overload_cast<Objective::Ptr>(&DFSearch::optimize))
      .def("optimize",py::overload_cast<Objective::Ptr,std::function<bool(const SearchStatistics&)>>(&DFSearch::optimize))
      .def("optimizeSubjectTo",&DFSearch::optimizeSubjectTo)
      ;
   
   
   m.def("makeSolver",&Factory::makeSolver,"factory method");
   m.def("makeIntVar",py::overload_cast<CPSolver::Ptr,int,int>(&Factory::makeIntVar),"factory method");
   m.def("makeBoolVar",py::overload_cast<CPSolver::Ptr>(&Factory::makeBoolVar),"factory for boolean variables");
   m.def("intVarArray",(Factory::Veci (*)(CPSolver::Ptr,int,int,int))(&Factory::intVarArray),"factory method var<int>[]");
   m.def("intVarArray",(Factory::Veci (*)(CPSolver::Ptr,int,int))(&Factory::intVarArray),"factory method var<int>[]");
   m.def("intVarArray",(Factory::Veci (*)(CPSolver::Ptr,int))(&Factory::intVarArray),"factory method var<int>[]");
   m.def("boolVarArray",(Factory::Vecb (*)(CPSolver::Ptr,int,bool))(&Factory::boolVarArray),"factory method var<bool>[]");

   m.def("equal",py::overload_cast<var<int>::Ptr,var<int>::Ptr,int>(&Factory::equal));
   m.def("equal",py::overload_cast<var<int>::Ptr,var<int>::Ptr,var<int>::Ptr>(&Factory::equal),
         py::arg("x"),py::arg("y"),py::arg("z"),"Post x == y + z (bounds consistent).");
   m.def("notEqual",&Factory::notEqual);
   m.def("equalAbsDiff",&Factory::equalAbsDiff,py::arg("z"),py::arg("x"),py::arg("y"),
         "Post z == |x - y| (bounds consistent).");
   // inside/outside prune x right away and run the fixpoint, so they can fail here, before
   // anything is posted: convert that failure to a C++ exception to cross the Python boundary.
   // They return no constraint (None); cp.post(None) does nothing, as in C++.
   m.def("inside",[](var<int>::Ptr x,std::set<int> S) {
      TRYFAIL {
         Factory::inside(x,S);
      } ONFAIL {
         throw Failure;
      } ENDFAIL
      return Constraint::Ptr();
   },py::arg("x"),py::arg("S"),"Restrict x to the values in S (applied immediately).");
   m.def("outside",[](var<int>::Ptr x,std::set<int> S) {
      TRYFAIL {
         Factory::outside(x,S);
      } ONFAIL {
         throw Failure;
      } ENDFAIL
      return Constraint::Ptr();
   },py::arg("x"),py::arg("S"),"Remove the values in S from x (applied immediately).");
   m.def("isEqual",static_cast<var<bool>::Ptr (*)(var<int>::Ptr,var<int>::Ptr)>(&Factory::isEqual));
   m.def("isEqual",static_cast<var<bool>::Ptr (*)(var<int>::Ptr,const int)>(&Factory::isEqual));
   m.def("isLarger",&Factory::isLarger);
   m.def("isLess",&Factory::isLess);
   m.def("isLessOrEqual",static_cast<var<bool>::Ptr (*)(var<int>::Ptr,var<int>::Ptr)>(&Factory::isLessOrEqual));
   m.def("isLessOrEqual",static_cast<var<bool>::Ptr (*)(var<int>::Ptr,const int)>(&Factory::isLessOrEqual));
   m.def("isLargerOrEqual",&Factory::isLargerOrEqual);
   // implies(a, b): a fresh Boolean equal to a => b. It posts constraints, hence TRYFAIL.
   m.def("implies",[](var<bool>::Ptr a,var<bool>::Ptr b) {
      var<bool>::Ptr rv;
      TRYFAIL {
         rv = Factory::implies(a,b);
      } ONFAIL {
         throw Failure;
      } ENDFAIL
      return rv;
   },py::arg("a"),py::arg("b"));
   
   m.def("sum",static_cast<Constraint::Ptr (*)(const Factory::Veci&,int)>(&Factory::sum));
   m.def("sum",static_cast<Constraint::Ptr (*)(const Factory::Veci&,var<int>::Ptr)>(&Factory::sum));
   m.def("sum",static_cast<Constraint::Ptr (*)(const Factory::Veci&,int)>(&Factory::sum));
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<int>::Ptr>&,var<int>::Ptr)>(&Factory::sum));
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<bool>::Ptr>&,var<int>::Ptr)>(&Factory::sum));
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<int>::Ptr>&,int)>(&Factory::sum));
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<bool>::Ptr>&,int)>(&Factory::sum));
   m.def("sum",static_cast<var<int>::Ptr (*)(Factory::Veci&)>(&Factory::sum<Factory::Veci>));
   m.def("sum",static_cast<var<int>::Ptr (*)(std::vector<var<int>::Ptr>&)>(&Factory::sum<std::vector<var<int>::Ptr>>));
   // sum(bs) over Booleans: a fresh variable equal to the number of true entries.
   // It posts a Sum, hence TRYFAIL.
   auto boolSum = [](auto& bs) {
      if (bs.size() == 0) throw std::invalid_argument("sum(bs): bs must not be empty");
      var<int>::Ptr rv;
      TRYFAIL {
         rv = Factory::sum(bs);
      } ONFAIL {
         throw Failure;
      } ENDFAIL
      return rv;
   };
   m.def("sum",[boolSum](Factory::Vecb& bs) { return boolSum(bs);});
   m.def("sum",[boolSum](std::vector<var<bool>::Ptr>& bs) { return boolSum(bs);});
   // isClause(b, xs): b <=> (xs[0] or ... or xs[n-1]).
   m.def("isClause",&Factory::isClause<std::vector<var<bool>::Ptr>>,py::arg("b"),py::arg("xs"));
   // Weighted sum: a fresh variable equal to sum_i xs[i] * coefs[i]. Same model as the C++
   // Factory::sum(xs,{c0,c1,...}), whose std::initializer_list pybind11 cannot bind.
   auto weightedSum = [](const auto& xs,const std::vector<int>& coefs) {
      if (xs.size() != coefs.size())
         throw std::invalid_argument("sum(xs,coefs): xs and coefs must have the same length");
      if (xs.size() == 0)
         throw std::invalid_argument("sum(xs,coefs): xs must not be empty");
      Factory::Veci vec(xs.size(),Factory::alloci(xs[0]->getStore()));
      for(auto i = 0u; i < xs.size(); i++)
         vec[i] = Factory::operator*(xs[i],coefs[i]);
      return Factory::sum(vec);
   };
   m.def("sum",[weightedSum](const Factory::Veci& xs,const std::vector<int>& coefs) { return weightedSum(xs,coefs);},
         py::arg("xs"),py::arg("coefs"),"A fresh variable equal to the sum of xs[i] * coefs[i].");
   m.def("sum",[weightedSum](const std::vector<var<int>::Ptr>& xs,const std::vector<int>& coefs) { return weightedSum(xs,coefs);},
         py::arg("xs"),py::arg("coefs"),"A fresh variable equal to the sum of xs[i] * coefs[i].");
   m.def("allDifferent",(Constraint::Ptr (*)(const Factory::Veci&))&Factory::allDifferent<Factory::Veci>);
   m.def("allDifferent", &Factory::allDifferent<std::vector<var<int>::Ptr>>);
   m.def("allDifferentAC",&Factory::allDifferentAC<std::vector<var<int>::Ptr>>);

   m.def("circuit",(Constraint::Ptr (*)(const Factory::Veci&))&Factory::circuit<Factory::Veci>);
   m.def("circuit",&Factory::circuit<std::vector<var<int>::Ptr>>);
   // table(x, rows): x must equal one of the rows (Compact-Table); negTable: none of them.
   using Rows = std::vector<std::vector<int>>;
   m.def("table",&Factory::table<Factory::Veci,Rows>,py::arg("x"),py::arg("rows"));
   m.def("table",&Factory::table<std::vector<var<int>::Ptr>,Rows>,py::arg("x"),py::arg("rows"));
   m.def("negTable",&Factory::negTable<Factory::Veci,Rows>,py::arg("x"),py::arg("rows"));
   m.def("negTable",&Factory::negTable<std::vector<var<int>::Ptr>,Rows>,py::arg("x"),py::arg("rows"));
   // automaton(cp, firstSymbol, lastSymbol, firstState, lastState, start, finals, transitions):
   // a finite automaton for regular. Each transition is a (from, symbol, to) triple.
   m.def("automaton",[](CPSolver::Ptr cp,int f,int l,int fs,int ls,int start,std::set<int> finals,
                        const std::vector<std::array<int,3>>& tf) {
      if (f > l)   throw std::invalid_argument("automaton: firstSymbol > lastSymbol");
      if (fs > ls) throw std::invalid_argument("automaton: firstState > lastState");
      auto isState = [fs,ls](int s) { return fs <= s && s <= ls;};
      if (!isState(start)) throw std::invalid_argument("automaton: start is not a state");
      for(int s : finals)
         if (!isState(s)) throw std::invalid_argument("automaton: a final is not a state");
      std::vector<Transition> t;
      for(const auto& e : tf) {
         if (!isState(e[0]) || !isState(e[2]) || e[1] < f || e[1] > l)
            throw std::invalid_argument("automaton: transition out of the state or symbol range");
         t.push_back({e[0],e[1],e[2]});
      }
      return Factory::automaton(cp,f,l,fs,ls,start,finals,t);
   },py::arg("cp"),py::arg("firstSymbol"),py::arg("lastSymbol"),py::arg("firstState"),py::arg("lastState"),
     py::arg("start"),py::arg("finals"),py::arg("transitions"));
   // regular(x, A): the sequence x is a word accepted by A.
   m.def("regular",&Factory::regular<Factory::Veci>,py::arg("x"),py::arg("A"));
   m.def("regular",&Factory::regular<std::vector<var<int>::Ptr>>,py::arg("x"),py::arg("A"));
   // lexLeq(x, y): x is lexicographically <= y. Factory::lexLeq aborts on a size
   // mismatch, so the check is done here and raised as ValueError instead.
   auto lexLeq = [](const auto& x,const auto& y) {
      if (x.size() != y.size()) throw std::invalid_argument("lexLeq(x,y): x and y must have the same length");
      if (x.size() == 0) throw std::invalid_argument("lexLeq(x,y): x and y must not be empty");
      return Factory::lexLeq(x,y);
   };
   m.def("lexLeq",[lexLeq](const Factory::Veci& x,const Factory::Veci& y) { return lexLeq(x,y);},py::arg("x"),py::arg("y"));
   m.def("lexLeq",[lexLeq](const std::vector<var<int>::Ptr>& x,const std::vector<var<int>::Ptr>& y) { return lexLeq(x,y);},py::arg("x"),py::arg("y"));
   m.def("lexLeq",[lexLeq](const std::vector<var<bool>::Ptr>& x,const std::vector<var<bool>::Ptr>& y) { return lexLeq(x,y);},py::arg("x"),py::arg("y"));
   m.def("clause",&Factory::clause<std::vector<var<bool>::Ptr>>);
   m.def("element",py::overload_cast<const std::vector<int>&,var<int>::Ptr,var<int>::Ptr>(&Factory::element<std::vector<int>>));
   m.def("elementBC",&Factory::elementBC<std::vector<int>>);
   // element(array, y): a fresh variable equal to array[y] (domain consistent). It posts, hence TRYFAIL.
   m.def("element",[](const std::vector<int>& array,var<int>::Ptr y) {
      if (array.size() == 0) throw std::invalid_argument("element(array,y): array must not be empty");
      var<int>::Ptr rv;
      TRYFAIL {
         rv = Factory::element(array,y);
      } ONFAIL {
         throw Failure;
      } ENDFAIL
      return rv;
   },py::arg("array"),py::arg("y"));
   // elementVar(xs, y, z): z == xs[y] over variables (domain consistent).
   m.def("elementVar",static_cast<Constraint::Ptr (*)(const Factory::Veci&,var<int>::Ptr,var<int>::Ptr)>(&Factory::elementVar<Factory::Veci>),
         py::arg("xs"),py::arg("y"),py::arg("z"));
   m.def("elementVar",static_cast<Constraint::Ptr (*)(const std::vector<var<int>::Ptr>&,var<int>::Ptr,var<int>::Ptr)>(&Factory::elementVar<std::vector<var<int>::Ptr>>),
         py::arg("xs"),py::arg("y"),py::arg("z"));
   m.def("element",[](const std::vector<std::vector<int>>& mat,var<int>::Ptr x,var<int>::Ptr y) {
                      Matrix<int,2> d({(int) mat.size(),(int) mat.front().size()});
                      for(auto i = 0u ; i < mat.size();i++)
                         for(auto j = 0u; j < mat[i].size();j++)
                            d[i][j] = mat[i][j];
                      return Factory::element(d,x,y);
                   });
   m.def("minimize",&Factory::minimize);
   m.def("maximize",&Factory::maximize);
   
   m.def("firstFail",&firstFail<Factory::Veci>);
   m.def("firstFail",&firstFail<std::vector<var<int>::Ptr>>);
   m.def("firstFail",&firstFail<std::vector<var<bool>::Ptr>>);
   // inputOrderIncreasing / inputOrderDecreasing(cp, xs): static order (first unbound
   // variable of xs), trying min (resp. max) first, else removing it.
   m.def("inputOrderIncreasing",&inputOrderIncreasing<Factory::Veci>);
   m.def("inputOrderIncreasing",&inputOrderIncreasing<std::vector<var<int>::Ptr>>);
   m.def("inputOrderDecreasing",&inputOrderDecreasing<Factory::Veci>);
   m.def("inputOrderDecreasing",&inputOrderDecreasing<std::vector<var<int>::Ptr>>);
   // firstFailInterchangeable(cp, xs): first-fail, trying only the values 0..maxUsed+1.
   m.def("firstFailInterchangeable",&firstFailInterchangeable<Factory::Veci>);
   m.def("firstFailInterchangeable",&firstFailInterchangeable<std::vector<var<int>::Ptr>>);
   // land([b1, ..., bn]): at each node, the branches of the first b_i that has any.
   m.def("land",[](const std::vector<std::function<Branches(void)>>& bs) { return land(bs);});
   // Restarts and LNS (see search.hpp). Callbacks may be Python functions; a failure
   // raised in one (e.g. by cp.post in freeze) is a failure for the search, as dfs
   // treats any exception thrown by an alternative as a failure.
   using Body = std::function<Branches(void)>;
   using VFun = std::function<void(void)>;
   // limitFailures(cp, n, body): abandon body's subtree once it has met n failures.
   m.def("limitFailures",[](CPSolver::Ptr cp,int n,Body body) { return limitFailures(cp,n,std::move(body));},
         py::arg("cp"),py::arg("n"),py::arg("body"));
   // limitTime(cp, seconds, body): abandon body's subtree once it has run for that long.
   m.def("limitTime",[](CPSolver::Ptr cp,double seconds,Body body) { return limitTime(cp,seconds,std::move(body));},
         py::arg("cp"),py::arg("seconds"),py::arg("body"));
   // repeat(cp, body, onRepeat, until=None): an unbounded series of iterations of body
   // from the same node; onRepeat() runs before every iteration but the first.
   m.def("repeat",[](CPSolver::Ptr cp,Body body,VFun onRepeat,std::function<bool(void)> until) {
      if (until)
         return repeat(cp,std::move(body),std::move(onRepeat),std::move(until));
      return repeat(cp,std::move(body),std::move(onRepeat));
   },py::arg("cp"),py::arg("body"),py::arg("onRepeat"),py::arg("until") = py::none());
   // lns(cp, capture, freeze, search, iterationLimit=None, maxStall=0): large neighbourhood
   // search. capture() records each solution; freeze() fixes a fragment of the last one
   // (skipped until there is one); each iteration runs search under iterationLimit.
   m.def("lns",[](CPSolver::Ptr cp,VFun capture,VFun freeze,Body search,Limit iterationLimit,int maxStall) {
      return lns(cp,std::move(capture),std::move(freeze),std::move(search),std::move(iterationLimit),maxStall);
   },py::arg("cp"),py::arg("capture"),py::arg("freeze"),py::arg("search"),
     py::arg("iterationLimit") = py::none(),py::arg("maxStall") = 0);
   m.def("DFFFail",[](CPSolver::Ptr cp,const Factory::Veci& vars) {
                      DFSearch search(cp,firstFail(cp,vars));
                      return search;
                   });
   using FVInt2Bool = std::function<bool(var<int>::Ptr)>;
   using FVInt2Int  = std::function<int(var<int>::Ptr)>;
   m.def("selectMin",static_cast<var<int>::Ptr (*)(const Factory::Veci&,FVInt2Bool,FVInt2Int)>(&selectMin3));
   // The first variable passing the test, or None.
   m.def("selectFirst",static_cast<var<int>::Ptr (*)(const Factory::Veci&,FVInt2Bool)>(&selectFirst));
   m.def("selectFirst",static_cast<var<int>::Ptr (*)(const std::vector<var<int>::Ptr>&,FVInt2Bool)>(&selectFirst));
   m.def("indomain_min",static_cast<Branches (*)(CPSolver::Ptr,var<int>::Ptr)>(&indomain_min));
   m.def("indomain_max",static_cast<Branches (*)(CPSolver::Ptr,var<int>::Ptr)>(&indomain_max));
   // selectFirstUnbound(xs): the first unbound variable of xs (in order), or None.
   m.def("selectFirstUnbound",&selectFirstUnbound<Factory::Veci>);
   m.def("selectFirstUnbound",&selectFirstUnbound<std::vector<var<int>::Ptr>>);
   // selectFirstFail(xs): the unbound variable with the smallest domain (first on ties), or None.
   m.def("selectFirstFail",&selectFirstFail<Factory::Veci>);
   m.def("selectFirstFail",&selectFirstFail<std::vector<var<int>::Ptr>>);
   // maxBoundValue(xs, none=-1): the largest value among the bound variables, or `none`.
   m.def("maxBoundValue",&maxBoundValue<Factory::Veci>,py::arg("xs"),py::arg("none") = -1);
   m.def("maxBoundValue",&maxBoundValue<std::vector<var<int>::Ptr>>,py::arg("xs"),py::arg("none") = -1);
   m.def("indomainUpTo",&indomainUpTo<var<int>::Ptr>,py::arg("cp"),py::arg("x"),py::arg("lo"),py::arg("hi"),
         "Branches x == lo | ... | x == hi.");
}
