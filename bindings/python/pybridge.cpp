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
#include <pybind11/native_enum.h>

#include <sstream>
#include "core/store.hpp"
#include "core/solver.hpp"
#include "core/avar.hpp"
#include "core/intvar.hpp"
#include "core/acstr.hpp"
#include "core/matrix.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"
#include "constraints/table.hpp"
#include "constraints/lex.hpp"
#include "constraints/regular.hpp"
#include "constraints/cdisj.hpp"
#include "scheduling/scheduling.hpp"

namespace py = pybind11;

PYBIND11_DECLARE_HOLDER_TYPE(T, handle_ptr<T>,true);

// Run a solver call that may fail. failNow() longjmps (unless CPPFAIL), and a longjmp
// must never cross Python or pybind11 frames: catch it here and rethrow it as a C++
// Failure, which the translator turns into minicpp.Failure. Every binding whose C++
// code can reach failNow() (pruning a domain, posting, running the fixpoint) goes
// through this.
template <class F> static auto guard(F&& body) -> decltype(body())
{
   using R = decltype(body());
   if constexpr (std::is_void_v<R>) {
      TRYFAIL {
         body();
      } ONFAIL {
         throw Failure;
      } ENDFAIL
   } else {
      R rv{};   // no return inside TRYFAIL: it would skip ONFAIL's restore
      TRYFAIL {
         rv = body();
      } ONFAIL {
         throw Failure;
      } ENDFAIL
      return rv;
   }
}

// minicpp.Failure, the Python exception for a solver failure (a RuntimeError with
// message "FAIL"). Created once, when the module is imported.
PYBIND11_CONSTINIT static py::gil_safe_call_once_and_store<py::object> failureType;

// Tells the search (see setFailureTest in fail.hpp) which exceptions are failures. A
// solver failure inside Python code (an alternative, a branching, a solution listener,
// LNS's freeze) reaches the search as minicpp.Failure, wrapped by pybind11 in
// py::error_already_set; any other Python exception is an error, which leaves the
// search and reaches the caller of solve/optimize. The search runs on the Python
// thread, which holds the GIL: matches() may look at the Python exception.
static bool isPythonFailure(const std::exception_ptr& p)
{
   try {
      std::rethrow_exception(p);
   } catch (py::error_already_set& e) {
      return e.matches(failureType.get_stored());
   } catch (...) {
      return false;
   }
}

// The position of the Python index i in an array of n entries. Negative indexes count
// from the end, as for lists; an index out of range raises IndexError.
static size_t position(py::ssize_t i,size_t n)
{
   py::ssize_t const size = (py::ssize_t)n;
   py::ssize_t const k = i < 0 ? i + size : i;
   if (k < 0 || k >= size)
      throw py::index_error("index " + std::to_string(i) + " out of range for an array of " + std::to_string(n));
   return (size_t)k;
}
PYBIND11_DECLARE_HOLDER_TYPE(T, strict_ptr<T>,true);
PYBIND11_MAKE_OPAQUE(Factory::Veci);
//PYBIND11_MAKE_OPAQUE(std::vector<var<int>::Ptr>);
                     
PYBIND11_MODULE(minicpp,m) {
   m.doc() = R"doc(MiniCPP: a constraint programming solver, from Python.

A model is a solver, variables, and constraints posted on the solver; a search
explores it::

    import minicpp
    cp = minicpp.makeSolver()
    x = minicpp.intVarArray(cp, 8, 0, 7)          # 8 variables in 0..7
    cp.post(minicpp.allDifferent(x))
    search = minicpp.DFSearch(cp, minicpp.firstFail(cp, x))
    search.onSolution(lambda: print(x))
    stats = search.solve()

Conventions:

- Failure. When propagation proves that the model has no solution, the call that
  triggered it (cp.post, x.assign, x <= 3, sum(xs), ...) raises
  minicpp.Failure, a RuntimeError whose message is "FAIL". While modeling (at the
  root), this means the model has no solution, and the domains are left as
  propagation found them. Inside a search (a branching, an alternative, a callback
  such as LNS's freeze), the node fails and the search backtracks, restoring the
  domains. Any other exception raised in a callback is an error: it stops the
  search, which puts the domains back as they were before it, and reaches the caller
  of solve/optimize. Bad arguments raise ValueError.
- Constraints vs. immediate effects. Functions named after a constraint
  (allDifferent, table, knapsack, ...) and the comparisons between variables
  (x == y, x <= y) return a constraint to pass to cp.post. Unary comparisons with a
  constant behave differently: x <= c and x >= c prune x at once (and return None),
  while x == c and x != c return a description to post.
- Expressions. x + c, x * c, -x and b * c are views (no constraint posted). Functions
  that return a fresh variable (sum(xs), element(array, y), isEqual(x, c), ...) post
  the constraint defining it right away, so they can raise Failure.
- Search. A branching is a function of no arguments returning Branches, the
  alternatives to try at the current node; empty Branches means a solution. Prefer
  the built-in branchings (firstFail, forall, label, ...): they run in C++, while a
  branching written in Python calls back into Python at every node.
- Arrays. Wherever a function takes variables, a Python list of variables works as
  well as the VecIntVar returned by intVarArray.

The C++ documentation (doxygen) describes the algorithms behind each constraint.)doc";

   failureType.call_once_and_store_result([&]() -> py::object {
      return py::exception<Status>(m,"Failure",PyExc_RuntimeError);
   });
   m.attr("Failure").attr("__doc__") = "A solver failure: propagation proved that there is no "
      "solution below the current node (message: FAIL). A RuntimeError. Inside a search, "
      "the node fails and the search backtracks; any other exception stops the search.";
   setFailureTest(isPythonFailure);
   py::register_exception_translator([](std::exception_ptr p) {
                                        // Only the solver's failure (a thrown Status) becomes Failure;
                                        // anything else escapes to pybind11's standard translators
                                        // (std::invalid_argument -> ValueError, ...).
                                        try {
                                           if (p)
                                              std::rethrow_exception(p);
                                        } catch (Status) {
                                           py::set_error(failureType.get_stored(), "FAIL");
                                        }
                                     });

   py::class_<Branches>(m,"Branches",R"doc(The alternatives of a search node, tried left to right.

Each alternative is a function of no arguments, typically posting one constraint
(``lambda: cp.post(x == 3)``). Empty Branches tells the search that the branching
has no decision left: the node is a solution.)doc")
      .def(py::init<>(),"No alternative: the node is a solution (or the branching is done).")
      .def(py::init<Action,Action>(),py::keep_alive<1,2>(),
           py::arg("left"),py::arg("right"),
           "Two alternatives: left() first, then right() (e.g. x == v, then x != v).")
      .def(py::init<std::vector<Action>>(),py::arg("alternatives"),
           "Any number of alternatives, tried in the order of the list.");

   py::class_<AVar,AVar::Ptr>(m,"AVar","Base class of the solver's variables (VarInt, VarBool).");
   py::class_<ConstraintDesc,ConstraintDesc::Ptr>(m,"ConstraintDesc",
      "A constraint not created yet (e.g. from x == 3 or b == True): pass it to CPSolver.post.");
   py::class_<Constraint,Constraint::Ptr>(m,"Constraint",
      "A constraint, as returned by the constraint functions (allDifferent, table, x == y, ...): pass it to CPSolver.post.")
      .def("post",[](Constraint& c) { guard([&] { c.post(); });},
           "Initialize the constraint and propagate it. Called by CPSolver.post; rarely called directly.")
      .def("propagate",[](Constraint& c) { guard([&] { c.propagate(); });},
           "Run the constraint's propagator once. May raise Failure.")
      .def("setSchedule",&Constraint::setScheduled,py::arg("scheduled"),
           "Mark the constraint as being (or not) in the propagation queue. Internal to the solver.")
      .def("isScheduled",&Constraint::isScheduled,"True when the constraint is in the propagation queue.")
      .def("setActive",&Constraint::setActive,py::arg("active"),
           "Activate or deactivate the constraint: an inactive constraint is never propagated.")
      .def("isActive",&Constraint::isActive,"True unless the constraint was deactivated (e.g. found entailed).")
      .def("__repr__",[](const Constraint& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });

   py::class_<Automaton,Automaton::Ptr>(m,"Automaton","A deterministic finite automaton for regular (built by automaton).")
      .def_property_readonly("start",&Automaton::getStart,"The initial state.")
      .def_property_readonly("finals",&Automaton::getFinals,"The set of accepting states.");
   py::class_<Objective,Objective::Ptr>(m,"Objective","What to optimize, from minimize(x) or maximize(x); pass it to DFSearch.optimize.")
      .def("tighten",[](Objective& o) { guard([&] { o.tighten(); });},
           "Record the current value as the incumbent, then fail so that the search looks for a better one. "
           "Called by the search at each solution; it always raises Failure.")
      .def("value",&Objective::value,"The objective variable's min when minimizing, its max when maximizing.");

   py::class_<var<int>,AVar,var<int>::Ptr>(m,"VarInt",R"doc(An integer variable (from makeIntVar, intVarArray, or an expression).

Its domain is a finite set of integers. Comparisons build constraints:
x == y, x != y, x <= y, x >= y (another variable) give a Constraint to post;
x == c, x != c (a constant) give a ConstraintDesc to post; x <= c and x >= c prune
at once and return None, which cp.post accepts (cp.post(x >= 1) reads like the rest). Arithmetic with a constant (x + c, x - c, x * c, -x) gives a view.)doc")
      .def_property_readonly("min",&var<int>::min,"The smallest value in the domain.")
      .def_property_readonly("max",&var<int>::max,"The largest value in the domain.")
      .def_property_readonly("size",&var<int>::size,"The number of values in the domain.")
      .def_property_readonly("isBound",&var<int>::isBound,"True when the domain has a single value.")
      .def("contains",&var<int>::contains,py::arg("v"),"True when v is in the domain.")
      .def("assign",[](var<int>& x,int v)          { guard([&] { x.assign(v); });},py::arg("v"),
           "Reduce the domain to {v} and propagate. Raises Failure if v is not in it.")
      .def("remove",[](var<int>& x,int v)          { guard([&] { x.remove(v); });},py::arg("v"),
           "Remove v from the domain and propagate. Raises Failure if the domain empties.")
      .def("removeBelow",[](var<int>& x,int v)     { guard([&] { x.removeBelow(v); });},py::arg("v"),
           "Remove every value below v and propagate. Raises Failure if the domain empties.")
      .def("removeAbove",[](var<int>& x,int v)     { guard([&] { x.removeAbove(v); });},py::arg("v"),
           "Remove every value above v and propagate. Raises Failure if the domain empties.")
      .def("updateBounds",[](var<int>& x,int l,int u) { guard([&] { x.updateBounds(l,u); });},py::arg("lo"),py::arg("hi"),
           "Restrict the domain to lo..hi and propagate. Raises Failure if the domain empties.")
      .def("__neg__",[](const var<int>::Ptr& s)        { return Factory::operator-(s);},py::is_operator())
      .def("__mul__",[](const var<int>::Ptr& s,int a)  { return Factory::operator*(s,a);},py::arg("a"),py::is_operator())
      .def("__rmul__",[](const var<int>::Ptr& s,int a) { return Factory::operator*(s,a);},py::arg("a"),py::is_operator())
      .def("__add__",[](const var<int>::Ptr& s,int a)  { return Factory::operator+(s,a);},py::arg("a"),py::is_operator())
      .def("__radd__",[](const var<int>::Ptr& s,int a) { return Factory::operator+(s,a);},py::arg("a"),py::is_operator())
      .def("__sub__",[](const var<int>::Ptr& s,int a)  { return Factory::operator-(s,a);},py::arg("a"),py::is_operator())
      .def("__ne__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::operator!=(a,b);},py::arg("y"),py::is_operator())
      .def("__eq__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::equal(a,b,0);},py::arg("y"),py::is_operator())
      .def("__ne__",[](const var<int>::Ptr& a,int b) {
         return guard([&] { return Factory::operator!=(a,b); });
      },py::arg("c"),py::is_operator())
      .def("__eq__",[](const var<int>::Ptr& a,int b) {
         return guard([&] { return Factory::operator==(a,b); });
      },py::arg("c"),py::is_operator())
      .def("__le__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::operator<=(a,b);},py::arg("y"),py::is_operator())
      .def("__ge__",[](const var<int>::Ptr& a,const var<int>::Ptr& b) { return Factory::operator>=(a,b);},py::arg("y"),py::is_operator())
      // x <= c / x >= c prune x right away (and run the fixpoint): they can fail here.
      .def("__le__",[](const var<int>::Ptr& a,int b) { return guard([&] { return Factory::operator<=(a,b);});},py::arg("c"),py::is_operator())
      .def("__ge__",[](const var<int>::Ptr& a,int b) { return guard([&] { return Factory::operator>=(a,b);});},py::arg("c"),py::is_operator())
      .def("__repr__",[](const var<int>& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });
   py::class_<var<bool>,AVar,var<bool>::Ptr>(m,"VarBool",R"doc(A Boolean variable (from makeBoolVar, boolVarArray, or a reification such as isEqual).

b == True / b != False give a ConstraintDesc to post; b * c (an int) is an integer
view equal to c when b is true, 0 otherwise; b1 * b2 is a fresh Boolean, b1 and b2.)doc")
      .def(py::init<CPSolver::Ptr&>(),py::arg("cp"),"A fresh Boolean variable of cp (same as makeBoolVar(cp)).")
      .def("isTrue",&var<bool>::isTrue,"True when the variable is bound to true.")
      .def("isFalse",&var<bool>::isFalse,"True when the variable is bound to false.")
      .def("assign",[](var<bool>& b,bool v) { guard([&] { b.assign(v); });},py::arg("v"),
           "Bind the variable to v and propagate. Raises Failure if v is not possible.")
      // b == c / b != c with a Boolean constant: constraints to post (no propagation yet).
      .def("__eq__",[](const var<bool>::Ptr& x,bool c) { return Factory::operator==(x,c);},py::arg("c"),py::is_operator())
      .def("__ne__",[](const var<bool>::Ptr& x,bool c) { return Factory::operator!=(x,c);},py::arg("c"),py::is_operator())
      // b * a / a * b with an int constant: an integer view equal to a*b (no constraint posted).
      .def("__mul__",[](const var<bool>::Ptr& x,int a) { return Factory::operator*(x,a);},py::arg("a"),py::is_operator())
      .def("__rmul__",[](const var<bool>::Ptr& x,int a) { return Factory::operator*(x,a);},py::arg("a"),py::is_operator())
      // x * y on Booleans: a fresh Boolean equal to x && y (Factory::operator*).
      .def("__mul__",[](const var<bool>::Ptr& x,const var<bool>::Ptr& y) {
         return guard([&] { return Factory::operator*(x,y); });
      },py::arg("y"),py::is_operator())
      .def("__repr__",[](const var<bool>& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });

   // After VarInt: pybind11 names the types of a signature when the method is bound.
   py::class_<CDisjunction::Clause>(m,"CDisjClause",R"doc(One clause of a constructive disjunction, inside the function given to CDisjunction.clause.

``c[v]`` is the clause's own copy (clone) of the variable ``v``; state the clause's
constraints over clones only: ``cd.clause(lambda c: c.post(c[m] == c[x]))``. Only
valid during that call.)doc")
      .def("__getitem__",&CDisjunction::Clause::operator[],py::arg("x"),
           "The clause's clone of x, created on first use with x's current domain.")
      .def("post",[](CDisjunction::Clause& c,Constraint::Ptr k) { guard([&] { c.post(k); });},py::arg("c").none(true),
           "Post a constraint over this clause's clones. A failure kills the clause (it does not raise).")
      .def("post",[](CDisjunction::Clause& c,ConstraintDesc::Ptr k) { guard([&] { c.post(k); });},py::arg("c").none(true),
           "Post a constraint description over this clause's clones. A failure kills the clause.")
      .def_property_readonly("solver",&CDisjunction::Clause::getSolver,
           "The sub-solver that owns the clones (to create extra variables for the clause).");
   py::class_<CDisjunction,Constraint,CDisjunction::Ptr>(m,"CDisjunction",R"doc(Constructive disjunction C_0 or C_1 or ... (see cdisj).

Each clause is propagated on its own copies of the variables it mentions; a clause
that fails is dead until backtracking. Each variable then keeps only the values some
live clause allows (when every live clause mentions it); with no live clause the
disjunction fails. Example, m = max(x, y)::

    cd = minicpp.cdisj(cp)
    cd.clause(lambda c: c.post(c[m] == c[x]))
    cd.clause(lambda c: c.post(c[m] == c[y]))
    cp.post(cd))doc")
      // clause(body): body(Clause) states the clause's constraints. The clause runs inside
      // CDisjunction::clause's TRYFAIL, which no C++ exception may cross (with longjmp it
      // would leave the failure handler pointing at a dead frame). So any exception from
      // body becomes failNow() again, once out of the catch: the clause is dead from the
      // start (a half-stated clause never takes part). A solver failure (Failure) ends
      // there; any other Python error is then rethrown after clause().
      .def("clause",[](CDisjunction& cd,std::function<void(CDisjunction::Clause&)> body) {
         std::exception_ptr error;
         cd.clause([&](CDisjunction::Clause& c) {
            bool failed = false;
            try {
               body(c);
            } catch (py::error_already_set& e) {
               failed = true;
               if (!e.matches(failureType.get_stored()))
                  error = std::current_exception();
            } catch (...) {
               failed = true;
               error = std::current_exception();
            }
            if (failed)
               failNow();
         });
         if (error)
            std::rethrow_exception(error);
      },py::arg("body"),R"doc(Add a clause: body(c) states its constraints, with c a CDisjClause.

A clause that fails while being stated is dead from the start. If body raises any
other error, the clause is dropped and the error propagates. Add every clause
before posting the disjunction.)doc")
      .def_property_readonly("nbClauses",&CDisjunction::nbClauses,"The number of clauses, dead or alive.")
      .def_property_readonly("nbAlive",&CDisjunction::nbAlive,"The number of clauses alive on the current search path.")
      .def("__repr__",[](const CDisjunction& s) {
                         std::ostringstream str;
                         s.print(str);
                         return str.str();
                      });

   py::class_<CPSolver,CPSolver::Ptr>(m,"CPSolver","A solver: it owns the variables and constraints of a model (create it with makeSolver).")
      .def("fixpoint",[](CPSolver& cp) { guard([&] { cp.fixpoint(); });},
           "Propagate every scheduled constraint until nothing changes. Raises Failure on failure.")
      .def("post",static_cast<void (*)(CPSolver::Ptr,Constraint::Ptr,bool)>([](CPSolver::Ptr cp,Constraint::Ptr c,bool enforceFixPoint) {
         guard([&] { cp->post(c,enforceFixPoint); });
              }),
         py::arg("c"),
         py::arg("enforceFixPoint")=true,
         "Post the constraint c and, unless enforceFixPoint is False, propagate. Raises Failure on failure. Posting None does nothing.")
      .def("post",static_cast<void(*)(CPSolver::Ptr,ConstraintDesc::Ptr,bool)>([](CPSolver::Ptr cp,ConstraintDesc::Ptr c,bool enforceFixPoint) {
         guard([&] { cp->post(c,enforceFixPoint); });
              }),
         py::arg("c"),
         py::arg("enforceFixPoint")=true,
         "Post the constraint description c (e.g. x == 3) and, unless enforceFixPoint is False, propagate. Raises Failure on failure.")
      .def("__repr__",[](const CPSolver& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });

   py::class_<Storage,Storage::Ptr>(m,"Storage","Internal: the memory store of a solver.");
   py::class_<stl::StackAdapter<var<int>::Ptr,Storage::Ptr>>(m,"Alloci","Internal: the allocator of VecIntVar.");
   py::class_<EVec<var<int>::Ptr,stl::StackAdapter<var<int>::Ptr,Storage::Ptr>>>(m,"VecIntVar",R"doc(An array of integer variables (from intVarArray).

It supports len, iteration, xs[i] and xs[i] = v, with negative indexes counting from the
end; an index out of range raises IndexError. Indexing with a variable, xs[y], gives a
fresh variable equal to the y-th entry (an element constraint, posted at once).
list(xs) gives a Python list of the same variables, and intVarArray(cp, list) a
VecIntVar again.)doc")
      .def("__getitem__",[](const Factory::Veci& s,py::ssize_t i) { return s[position(i,s.size())];},py::arg("i"))
      // xs[y] with a variable index: a fresh variable equal to xs[y] (Factory::elementVar).
      .def("__getitem__",[](const Factory::Veci& s,var<int>::Ptr y) {
         return guard([&] { return Factory::elementVar(s,y); });
      },py::arg("y"))
      .def("__setitem__",[](Factory::Veci& s,py::ssize_t i,var<int>::Ptr e) { s[position(i,s.size())] = e;},py::arg("i"),py::arg("x"))
      .def("__len__",[](const Factory::Veci& s) { return s.size();})
      .def("__iter__",[](const Factory::Veci& s) { return py::make_iterator(s.begin(),s.end(),pybind11::return_value_policy::reference_internal);},py::keep_alive<0,1>())
      .def("__repr__",[](const Factory::Veci& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });
   py::class_<EVec<var<bool>::Ptr,stl::StackAdapter<var<bool>::Ptr,Storage::Ptr>>>(m,"VecBoolVar",
      "An array of Boolean variables (from boolVarArray). It supports len, iteration, bs[i] and bs[i] = b, "
      "with negative indexes counting from the end; an index out of range raises IndexError. "
      "list(bs) gives a Python list of the same variables, and boolVarArray(cp, list) a VecBoolVar again.")
      .def("__getitem__",[](const Factory::Vecb& s,py::ssize_t i) { return s[position(i,s.size())];},py::arg("i"))
      .def("__setitem__",[](Factory::Vecb& s,py::ssize_t i,var<bool>::Ptr e) { s[position(i,s.size())] = e;},py::arg("i"),py::arg("b"))
      .def("__len__",[](const Factory::Vecb& s) { return s.size();})
      .def("__iter__",[](const Factory::Vecb& s) { return py::make_iterator(s.begin(),s.end(), pybind11::return_value_policy::reference_internal);},py::keep_alive<0,1>())
      .def("__repr__",[](const Factory::Vecb& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });

   py::class_<SearchStatistics>(m,"SearchStatistics",
      "The counters of a search: returned by solve and optimize, and passed to search limits.")
      .def(py::init<>(),"Zeroed counters (e.g. to pass to DFSearch.solve(stats, limit)).")
      .def("incrFailures",&SearchStatistics::incrFailures,"Count one more failure. Used by the search.")
      .def("incrNodes",&SearchStatistics::incrNodes,"Count one more node. Used by the search.")
      .def("incrSolutions",&SearchStatistics::incrSolutions,"Count one more solution. Used by the search.")
      .def("setNotCompleted",&SearchStatistics::setNotCompleted,"Record that a limit stopped the search. Used by the search.")
      .def("numberOfFailures",&SearchStatistics::numberOfFailures,"The number of failures so far.")
      .def("numberOfNodes",&SearchStatistics::numberOfNodes,"The number of nodes (branching decisions) so far.")
      .def("numberOfSolutions",&SearchStatistics::numberOfSolutions,"The number of solutions so far.")
      .def("getCompleted",&SearchStatistics::getCompleted,"True when the search explored its whole tree (no limit stopped it).")
      .def("__repr__",[](const SearchStatistics& s) {
                         std::ostringstream str;
                         str << s;
                         return str.str();
                      });

   py::class_<DFSearch>(m,"DFSearch",R"doc(Depth-first search over a solver, driven by a branching.

A limit, where accepted, is a function limit(stats) -> bool, called with the
search's SearchStatistics: the search stops once it returns True.)doc")
      .def(py::init<CPSolver::Ptr,std::function<Branches(void)>>(),py::arg("cp"),py::arg("branching"),
           "A search of cp: at each node, branching() gives the alternatives (empty Branches: a solution).")
      .def("onSolution",&DFSearch::onSolution<Action>,py::arg("callback"),
           "Call callback() at every solution (the variables are bound then). Several callbacks may be added.")
      .def("onFailure",&DFSearch::onFailure<Action>,py::arg("callback"),
           "Call callback() at every failure.")
      .def("solve",py::overload_cast<>(&DFSearch::solve),"Explore the whole tree; return the SearchStatistics.")
      .def("solve",py::overload_cast<std::function<bool(const SearchStatistics&)>>(&DFSearch::solve),py::arg("limit"),
           "Explore the tree until limit(stats) returns True; return the SearchStatistics.")
      .def("solve",py::overload_cast<SearchStatistics&,std::function<bool(const SearchStatistics&)>>(&DFSearch::solve),
           py::arg("stats"),py::arg("limit"),
           "Explore the tree until limit(stats) returns True, counting into stats (updated in place); return them.")
      .def("solveSubjectTo",&DFSearch::solveSubjectTo,py::arg("limit"),py::arg("subjectTo"),
           "Run subjectTo() (e.g. extra cp.post calls), then search under limit; the solver is restored afterwards.")
      .def("optimize",py::overload_cast<Objective::Ptr>(&DFSearch::optimize),py::arg("obj"),
           "Branch and bound on obj: each solution must improve on the previous one. Return the SearchStatistics.")
      .def("optimize",py::overload_cast<Objective::Ptr,std::function<bool(const SearchStatistics&)>>(&DFSearch::optimize),
           py::arg("obj"),py::arg("limit"),
           "Branch and bound on obj until limit(stats) returns True. Return the SearchStatistics.")
      .def("optimizeSubjectTo",&DFSearch::optimizeSubjectTo,py::arg("obj"),py::arg("limit"),py::arg("subjectTo"),
           "Run subjectTo(), then branch and bound on obj under limit; the solver is restored afterwards.")
      ;

   m.def("makeSolver",&Factory::makeSolver,"A new, empty solver.");
   m.def("makeIntVar",py::overload_cast<CPSolver::Ptr,int,int>(&Factory::makeIntVar),py::arg("cp"),py::arg("min"),py::arg("max"),
         "A fresh integer variable of cp with domain min..max.");
   m.def("makeBoolVar",py::overload_cast<CPSolver::Ptr>(&Factory::makeBoolVar),py::arg("cp"),"A fresh Boolean variable of cp.");
   m.def("intVarArray",(Factory::Veci (*)(CPSolver::Ptr,int,int,int))(&Factory::intVarArray),
         py::arg("cp"),py::arg("n"),py::arg("min"),py::arg("max"),
         "A VecIntVar of n fresh variables, each with domain min..max.");
   m.def("intVarArray",(Factory::Veci (*)(CPSolver::Ptr,int,int))(&Factory::intVarArray),py::arg("cp"),py::arg("n"),py::arg("size"),
         "A VecIntVar of n fresh variables, each with domain 0..size-1.");
   m.def("intVarArray",(Factory::Veci (*)(CPSolver::Ptr,int))(&Factory::intVarArray),py::arg("cp"),py::arg("n"),
         "A VecIntVar of n empty slots, to fill with xs[i] = variable.");
   m.def("intVarArray",[](CPSolver::Ptr cp,const std::vector<var<int>::Ptr>& xs) {
            auto v = Factory::intVarArray(cp,(int)xs.size());
            for (size_t i = 0; i < xs.size(); i++)
               v[i] = xs[i];
            return v;
         },py::arg("cp"),py::arg("xs"),
         "A VecIntVar holding the variables of the list xs, in order (no new variable).");
   m.def("boolVarArray",(Factory::Vecb (*)(CPSolver::Ptr,int,bool))(&Factory::boolVarArray),py::arg("cp"),py::arg("n"),py::arg("createVar"),
         "A VecBoolVar of n fresh Boolean variables (createVar True) or of n empty slots (False).");
   m.def("boolVarArray",[](CPSolver::Ptr cp,const std::vector<var<bool>::Ptr>& bs) {
            auto v = Factory::boolVarArray(cp,(int)bs.size(),false);
            for (size_t i = 0; i < bs.size(); i++)
               v[i] = bs[i];
            return v;
         },py::arg("cp"),py::arg("bs"),
         "A VecBoolVar holding the Boolean variables of the list bs, in order (no new variable).");

   m.def("equal",py::overload_cast<var<int>::Ptr,var<int>::Ptr,int>(&Factory::equal),py::arg("x"),py::arg("y"),py::arg("c"),
         "The constraint x == y + c (bounds consistent).");
   m.def("equal",py::overload_cast<var<int>::Ptr,var<int>::Ptr,var<int>::Ptr>(&Factory::equal),
         py::arg("x"),py::arg("y"),py::arg("z"),"The constraint x == y + z (bounds consistent).");
   m.def("notEqual",&Factory::notEqual,py::arg("x"),py::arg("y"),py::arg("c"),"The constraint x != y + c.");
   m.def("equalAbsDiff",&Factory::equalAbsDiff,py::arg("z"),py::arg("x"),py::arg("y"),
         "The constraint z == |x - y| (bounds consistent).");
   // inside/outside prune x right away and run the fixpoint, so they can fail here, before
   // anything is posted: convert that failure to a C++ exception to cross the Python boundary.
   // They return no constraint (None); cp.post(None) does nothing, as in C++.
   m.def("inside",[](var<int>::Ptr x,std::set<int> S) {
      guard([&] { Factory::inside(x,S); });
      return Constraint::Ptr();
   },py::arg("x"),py::arg("S"),"Restrict x to the values in S, at once (returns None). May raise Failure.");
   m.def("outside",[](var<int>::Ptr x,std::set<int> S) {
      guard([&] { Factory::outside(x,S); });
      return Constraint::Ptr();
   },py::arg("x"),py::arg("S"),"Remove the values in S from x, at once (returns None). May raise Failure.");
   // The reifications post their constraint at once, hence guard.
   m.def("isEqual",[](var<int>::Ptr x,var<int>::Ptr y) { return guard([&] { return Factory::isEqual(x,y);});},py::arg("x"),py::arg("y"),
         "A fresh Boolean b with b <=> (x == y); its constraint is posted at once.");
   m.def("isEqual",[](var<int>::Ptr x,int c)           { return guard([&] { return Factory::isEqual(x,c);});},py::arg("x"),py::arg("c"),
         "A fresh Boolean b with b <=> (x == c); its constraint is posted at once.");
   m.def("isLarger",[](var<int>::Ptr x,int c)          { return guard([&] { return Factory::isLarger(x,c);});},py::arg("x"),py::arg("c"),
         "A fresh Boolean b with b <=> (x > c); its constraint is posted at once.");
   m.def("isLess",[](var<int>::Ptr x,int c)            { return guard([&] { return Factory::isLess(x,c);});},py::arg("x"),py::arg("c"),
         "A fresh Boolean b with b <=> (x < c); its constraint is posted at once.");
   m.def("isLessOrEqual",[](var<int>::Ptr x,var<int>::Ptr y) { return guard([&] { return Factory::isLessOrEqual(x,y);});},py::arg("x"),py::arg("y"),
         "A fresh Boolean b with b <=> (x <= y); its constraint is posted at once.");
   m.def("isLessOrEqual",[](var<int>::Ptr x,int c)     { return guard([&] { return Factory::isLessOrEqual(x,c);});},py::arg("x"),py::arg("c"),
         "A fresh Boolean b with b <=> (x <= c); its constraint is posted at once.");
   m.def("isLargerOrEqual",[](var<int>::Ptr x,int c)   { return guard([&] { return Factory::isLargerOrEqual(x,c);});},py::arg("x"),py::arg("c"),
         "A fresh Boolean b with b <=> (x >= c); its constraint is posted at once.");
   // implies(a, b): a fresh Boolean equal to a => b. It posts constraints, hence guard.
   m.def("implies",[](var<bool>::Ptr a,var<bool>::Ptr b) {
      return guard([&] { return Factory::implies(a,b); });
   },py::arg("a"),py::arg("b"),"A fresh Boolean equal to (a => b); its constraints are posted at once.");

   m.def("sum",static_cast<Constraint::Ptr (*)(const Factory::Veci&,int)>(&Factory::sum),py::arg("xs"),py::arg("s"),
         "The constraint sum(xs) == s, s a constant.");
   m.def("sum",static_cast<Constraint::Ptr (*)(const Factory::Veci&,var<int>::Ptr)>(&Factory::sum),py::arg("xs"),py::arg("s"),
         "The constraint sum(xs) == s, s a variable.");
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<int>::Ptr>&,var<int>::Ptr)>(&Factory::sum),py::arg("xs"),py::arg("s"),
         "The constraint sum(xs) == s, s a variable.");
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<bool>::Ptr>&,var<int>::Ptr)>(&Factory::sum),py::arg("bs"),py::arg("s"),
         "The constraint (number of true entries of bs) == s, s a variable.");
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<int>::Ptr>&,int)>(&Factory::sum),py::arg("xs"),py::arg("s"),
         "The constraint sum(xs) == s, s a constant.");
   m.def("sum",static_cast<Constraint::Ptr (*)(const std::vector<var<bool>::Ptr>&,int)>(&Factory::sum),py::arg("bs"),py::arg("s"),
         "The constraint (number of true entries of bs) == s, s a constant.");
   // sum(xs): a fresh variable equal to the sum. It posts a Sum, hence guard.
   m.def("sum",[](Factory::Veci& xs)               { return guard([&] { return Factory::sum(xs);});},py::arg("xs"),
         "A fresh variable equal to sum(xs); its constraint is posted at once.");
   m.def("sum",[](std::vector<var<int>::Ptr>& xs)  { return guard([&] { return Factory::sum(xs);});},py::arg("xs"),
         "A fresh variable equal to sum(xs); its constraint is posted at once.");
   // sum(bs) over Booleans: a fresh variable equal to the number of true entries.
   // It posts a Sum, hence guard.
   auto boolSum = [](auto& bs) {
      if (bs.size() == 0) throw std::invalid_argument("sum(bs): bs must not be empty");
      return guard([&] { return Factory::sum(bs); });
   };
   m.def("sum",[boolSum](Factory::Vecb& bs) { return boolSum(bs);},py::arg("bs"),
         "A fresh variable equal to the number of true entries of bs (not empty); posted at once.");
   m.def("sum",[boolSum](std::vector<var<bool>::Ptr>& bs) { return boolSum(bs);},py::arg("bs"),
         "A fresh variable equal to the number of true entries of bs (not empty); posted at once.");
   m.def("isClause",&Factory::isClause<std::vector<var<bool>::Ptr>>,py::arg("b"),py::arg("xs"),
         "The constraint b <=> (xs[0] or ... or xs[n-1]).");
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
         py::arg("xs"),py::arg("coefs"),"A fresh variable equal to the sum of xs[i] * coefs[i]; posted at once.");
   m.def("sum",[weightedSum](const std::vector<var<int>::Ptr>& xs,const std::vector<int>& coefs) { return weightedSum(xs,coefs);},
         py::arg("xs"),py::arg("coefs"),"A fresh variable equal to the sum of xs[i] * coefs[i]; posted at once.");
   m.def("allDifferent",(Constraint::Ptr (*)(const Factory::Veci&))&Factory::allDifferent<Factory::Veci>,py::arg("xs"),
         "The constraint: the variables of xs take pairwise different values (as pairwise x != y)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Calldifferent.html");
   m.def("allDifferent", &Factory::allDifferent<std::vector<var<int>::Ptr>>,py::arg("xs"),
         "The constraint: the variables of xs take pairwise different values (as pairwise x != y)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Calldifferent.html");
   m.def("allDifferentAC",&Factory::allDifferentAC<std::vector<var<int>::Ptr>>,py::arg("xs"),
         "allDifferent with domain consistency (matching based): prunes more than allDifferent, costs more."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Calldifferent.html");

   m.def("circuit",(Constraint::Ptr (*)(const Factory::Veci&))&Factory::circuit<Factory::Veci>,py::arg("succ"),
         "The constraint: succ[i] is the node after i, and the successors form a single circuit through every node."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Ccircuit.html");
   m.def("circuit",&Factory::circuit<std::vector<var<int>::Ptr>>,py::arg("succ"),
         "The constraint: succ[i] is the node after i, and the successors form a single circuit through every node."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Ccircuit.html");
   using Rows = std::vector<std::vector<int>>;
   m.def("table",&Factory::table<Factory::Veci,Rows>,py::arg("x"),py::arg("rows"),
         "The constraint: the tuple x equals one of the rows (Compact-Table)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Cin_relation.html\nReference: Demeulenaere et al., Compact-Table: Efficiently Filtering Table Constraints with Reversible Sparse Bit-Sets, CP 2016.\n"
         "https://doi.org/10.1007/978-3-319-44953-1_14");
   m.def("table",&Factory::table<std::vector<var<int>::Ptr>,Rows>,py::arg("x"),py::arg("rows"),
         "The constraint: the tuple x equals one of the rows (Compact-Table)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Cin_relation.html\nReference: Demeulenaere et al., Compact-Table: Efficiently Filtering Table Constraints with Reversible Sparse Bit-Sets, CP 2016.\n"
         "https://doi.org/10.1007/978-3-319-44953-1_14");
   m.def("negTable",&Factory::negTable<Factory::Veci,Rows>,py::arg("x"),py::arg("rows"),
         "The constraint: the tuple x equals none of the rows."
         "\n\nReference: Verhaeghe, Lecoutre, Schaus, Extending Compact-Table to Negative and Short Tables, AAAI 2017.\n"
         "https://doi.org/10.1609/aaai.v31i1.11127");
   m.def("negTable",&Factory::negTable<std::vector<var<int>::Ptr>,Rows>,py::arg("x"),py::arg("rows"),
         "The constraint: the tuple x equals none of the rows."
         "\n\nReference: Verhaeghe, Lecoutre, Schaus, Extending Compact-Table to Negative and Short Tables, AAAI 2017.\n"
         "https://doi.org/10.1609/aaai.v31i1.11127");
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
     py::arg("start"),py::arg("finals"),py::arg("transitions"),
     R"doc(A deterministic finite automaton, for regular.

Symbols are firstSymbol..lastSymbol and states firstState..lastState; start is the
initial state, finals the accepting ones, and each transition a (from, symbol, to)
triple. Raises ValueError for a state or symbol out of range.)doc");
   m.def("regular",&Factory::regular<Factory::Veci>,py::arg("x"),py::arg("A"),
         "The constraint: the sequence x is a word accepted by the automaton A."
         "\n\nReference: G. Pesant, A Regular Language Membership Constraint for Finite Sequences of Variables, CP 2004.\n"
         "https://doi.org/10.1007/978-3-540-30201-8_36");
   m.def("regular",&Factory::regular<std::vector<var<int>::Ptr>>,py::arg("x"),py::arg("A"),
         "The constraint: the sequence x is a word accepted by the automaton A."
         "\n\nReference: G. Pesant, A Regular Language Membership Constraint for Finite Sequences of Variables, CP 2004.\n"
         "https://doi.org/10.1007/978-3-540-30201-8_36");
   // lexLeq(x, y): x is lexicographically <= y. Factory::lexLeq aborts on a size
   // mismatch, so the check is done here and raised as ValueError instead.
   auto lexLeq = [](const auto& x,const auto& y) {
      if (x.size() != y.size()) throw std::invalid_argument("lexLeq(x,y): x and y must have the same length");
      if (x.size() == 0) throw std::invalid_argument("lexLeq(x,y): x and y must not be empty");
      return Factory::lexLeq(x,y);
   };
   m.def("knapsack",&Factory::knapsack<Factory::Veci>,py::arg("x"),py::arg("w"),py::arg("c"),
         R"doc(The knapsack constraint sum(w[j] * x[j]) == c, the x[j] 0/1 (domain consistent).

w holds non-negative weights, one per variable; a capacity is stated by the bounds
of c, e.g. c = makeIntVar(cp, 0, capacity). Raises ValueError for a size mismatch or
a negative weight.

Reference: M. A. Trick, A Dynamic Programming Approach for Consistency and Propagation for Knapsack Constraints, Annals of OR 118, 2003.
https://doi.org/10.1023/A:1021801522545)doc");
   m.def("knapsack",&Factory::knapsack<std::vector<var<int>::Ptr>>,py::arg("x"),py::arg("w"),py::arg("c"),
         "The knapsack constraint sum(w[j] * x[j]) == c, the x[j] 0/1 (domain consistent)."
         "\n\nReference: M. A. Trick, A Dynamic Programming Approach for Consistency and Propagation for Knapsack Constraints, Annals of OR 118, 2003.\n"
         "https://doi.org/10.1023/A:1021801522545");
   m.def("knapsackLPBound",&Factory::knapsackLPBound<Factory::Veci>,
         py::arg("x"),py::arg("p"),py::arg("w"),py::arg("b"),py::arg("obj"),
         R"doc(The Dantzig (LP relaxation) bound of one knapsack row on a profit.

With obj == sum(p[j] * x[j]) (e.g. obj = sum(x, p)) and the row sum(w[j] * x[j]) <= b,
it bounds obj by the row's LP relaxation and fixes the x[j] that cannot reach
obj.min. It is redundant: post it next to the row (e.g. knapsack(x, w, c)), one per
row, to prune when maximizing obj. p and w are non-negative; raises ValueError
otherwise or for a size mismatch.

Reference: G. B. Dantzig, Discrete-Variable Extremum Problems, Operations Research 5(2), 1957.
https://doi.org/10.1287/opre.5.2.266)doc");
   m.def("knapsackLPBound",&Factory::knapsackLPBound<std::vector<var<int>::Ptr>>,
         py::arg("x"),py::arg("p"),py::arg("w"),py::arg("b"),py::arg("obj"),
         "The Dantzig (LP relaxation) bound of the row sum(w[j] * x[j]) <= b on obj == sum(p[j] * x[j])."
         "\n\nReference: G. B. Dantzig, Discrete-Variable Extremum Problems, Operations Research 5(2), 1957.\n"
         "https://doi.org/10.1287/opre.5.2.266");
   m.def("cdisj",&Factory::cdisj,py::arg("cp"),
         "A new, empty constructive disjunction of cp (a CDisjunction): add clauses, then post it."
         "\n\nReference: P. Van Hentenryck, H. Simonis, M. Dincbas, Constraint Satisfaction Using Constraint Logic Programming, Artificial Intelligence 58, 1992.\n"
         "https://doi.org/10.1016/0004-3702(92)90006-J");
   m.def("lexLeq",[lexLeq](const Factory::Veci& x,const Factory::Veci& y) { return lexLeq(x,y);},py::arg("x"),py::arg("y"),
         "The constraint: x is lexicographically <= y (same length, not empty)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Clex_lesseq.html");
   m.def("lexLeq",[lexLeq](const std::vector<var<int>::Ptr>& x,const std::vector<var<int>::Ptr>& y) { return lexLeq(x,y);},py::arg("x"),py::arg("y"),
         "The constraint: x is lexicographically <= y (same length, not empty)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Clex_lesseq.html");
   m.def("lexLeq",[lexLeq](const std::vector<var<bool>::Ptr>& x,const std::vector<var<bool>::Ptr>& y) { return lexLeq(x,y);},py::arg("x"),py::arg("y"),
         "The constraint: the Boolean sequence x is lexicographically <= y (same length, not empty)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Clex_lesseq.html");
   m.def("clause",&Factory::clause<std::vector<var<bool>::Ptr>>,py::arg("bs"),
         "The constraint: at least one Boolean of bs is true."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Cclause_or.html");
   m.def("element",py::overload_cast<const std::vector<int>&,var<int>::Ptr,var<int>::Ptr>(&Factory::element<std::vector<int>>),
         py::arg("array"),py::arg("y"),py::arg("z"),"The constraint z == array[y], array a list of ints (domain consistent)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Celement.html");
   m.def("elementBC",&Factory::elementBC<std::vector<int>>,py::arg("array"),py::arg("y"),py::arg("z"),
         "The constraint z == array[y], bounds consistent on z: cheaper than element when holes in z do not prune."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Celement.html");
   // element(array, y): a fresh variable equal to array[y] (domain consistent). It posts, hence guard.
   m.def("element",[](const std::vector<int>& array,var<int>::Ptr y) {
      if (array.size() == 0) throw std::invalid_argument("element(array,y): array must not be empty");
      return guard([&] { return Factory::element(array,y); });
   },py::arg("array"),py::arg("y"),"A fresh variable equal to array[y], array a non-empty list of ints; posted at once."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Celement.html");
   m.def("elementVar",static_cast<Constraint::Ptr (*)(const Factory::Veci&,var<int>::Ptr,var<int>::Ptr)>(&Factory::elementVar<Factory::Veci>),
         py::arg("xs"),py::arg("y"),py::arg("z"),"The constraint z == xs[y], xs a list of variables (domain consistent)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Celement.html");
   m.def("elementVar",static_cast<Constraint::Ptr (*)(const std::vector<var<int>::Ptr>&,var<int>::Ptr,var<int>::Ptr)>(&Factory::elementVar<std::vector<var<int>::Ptr>>),
         py::arg("xs"),py::arg("y"),py::arg("z"),"The constraint z == xs[y], xs a list of variables (domain consistent)."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Celement.html");
   m.def("element",[](const std::vector<std::vector<int>>& mat,var<int>::Ptr x,var<int>::Ptr y) {
                      Matrix<int,2> d({(int) mat.size(),(int) mat.front().size()});
                      for(auto i = 0u ; i < mat.size();i++)
                         for(auto j = 0u; j < mat[i].size();j++)
                            d[i][j] = mat[i][j];
                      return guard([&] { return Factory::element(d,x,y);});  // posts; d is freed by the throw
                   },py::arg("matrix"),py::arg("x"),py::arg("y"),
         "A fresh variable equal to matrix[x][y], matrix a list of equal-length rows of ints; posted at once."
         "\n\nGlobal Constraint Catalog: https://sofdem.github.io/gccat/gccat/Celement_matrix.html");
   // Scheduling. CDevice is registered before the functions that take it (pybind11
   // computes their signatures at .def time).
   py::native_enum<Factory::CDevice>(m,"CDevice","enum.IntEnum",R"doc(Where a cumulative constraint propagates.

CPU runs on the processor. GPU runs on the GPU backend of the build: Metal on macOS,
CUDA elsewhere (when built with ENABLE_GPU). GPU2 is the single-kernel CUDA version;
with Metal it is the same as GPU. Without a GPU backend, GPU and GPU2 fall back on
the CPU with a warning.)doc")
      .value("CPU",Factory::CPU,"On the processor.")
      .value("GPU",Factory::GPU,"On the GPU backend of the build (Metal or CUDA).")
      .value("GPU2",Factory::GPU2,"The single-kernel CUDA version (the same as GPU with Metal).")
      .finalize();
   // The factories take a VecIntVar; a Python list of variables is copied into one.
   auto asVeci = [](const std::vector<var<int>::Ptr>& xs) {
      if (xs.empty())
         throw std::invalid_argument("the list of start variables must not be empty");
      auto v = Factory::intVarArray(xs.front()->getSolver(),(int)xs.size());
      for(auto i = 0u;i < xs.size();i++)
         v[i] = xs[i];
      return v;
   };
   auto checkTasks = [](size_t n,const std::vector<int>& p,const std::vector<int>& h) {
      if (p.size() != n || h.size() != n)
         throw std::invalid_argument("s, p and h must have one entry per task");
   };
   const char* erDoc = R"doc(A cumulative resource, filtered by energetic reasoning (not posted).

Task i starts at s[i], lasts p[i] and uses h[i] units of a resource of capacity c:
at any time, the tasks in progress use at most c. device chooses where the
propagation runs (CDevice.CPU, GPU or GPU2); the pruning is the same. Post it with
cp.post(...). Raises ValueError if s, p and h differ in size.

Global Constraint Catalog: https://sofdem.github.io/gccat/gccat/Ccumulative.html
Reference: A. Tesch, A New Characterization of Relevant Intervals for Energetic Reasoning, CP 2014.
https://doi.org/10.1007/978-3-319-10428-7_22)doc";
   m.def("cumulativeER",[checkTasks](Factory::Veci& s,const std::vector<int>& p,const std::vector<int>& h,int c,Factory::CDevice device) {
      checkTasks(s.size(),p,h);
      return Factory::cumulativeER(s,p,h,c,device);
   },py::arg("s"),py::arg("p"),py::arg("h"),py::arg("c"),py::arg_v("device",Factory::CPU,"CDevice.CPU"),erDoc);
   m.def("cumulativeER",[asVeci,checkTasks](const std::vector<var<int>::Ptr>& s,const std::vector<int>& p,const std::vector<int>& h,int c,Factory::CDevice device) {
      checkTasks(s.size(),p,h);
      auto v = asVeci(s);
      return Factory::cumulativeER(v,p,h,c,device);
   },py::arg("s"),py::arg("p"),py::arg("h"),py::arg("c"),py::arg_v("device",Factory::CPU,"CDevice.CPU"),erDoc);
   const char* ttDoc = R"doc(A cumulative resource, filtered by time-tabling (not posted).

Task i starts at s[i], lasts p[i] and uses h[i] units of a resource of capacity c:
at any time, the tasks in progress use at most c. Time-tabling always runs on the
CPU: device is accepted for symmetry with cumulativeER. Post it with cp.post(...).
Raises ValueError if s, p and h differ in size.

Global Constraint Catalog: https://sofdem.github.io/gccat/gccat/Ccumulative.html)doc";
   m.def("cumulativeTT",[checkTasks](Factory::Veci& s,const std::vector<int>& p,const std::vector<int>& h,int c,Factory::CDevice device) {
      checkTasks(s.size(),p,h);
      return Factory::cumulativeTT(s,p,h,c,device);
   },py::arg("s"),py::arg("p"),py::arg("h"),py::arg("c"),py::arg_v("device",Factory::CPU,"CDevice.CPU"),ttDoc);
   m.def("cumulativeTT",[asVeci,checkTasks](const std::vector<var<int>::Ptr>& s,const std::vector<int>& p,const std::vector<int>& h,int c,Factory::CDevice device) {
      checkTasks(s.size(),p,h);
      auto v = asVeci(s);
      return Factory::cumulativeTT(v,p,h,c,device);
   },py::arg("s"),py::arg("p"),py::arg("h"),py::arg("c"),py::arg_v("device",Factory::CPU,"CDevice.CPU"),ttDoc);

   m.def("minimize",&Factory::minimize,py::arg("x"),"The objective: minimize x (for DFSearch.optimize).");
   m.def("maximize",&Factory::maximize,py::arg("x"),"The objective: maximize x (for DFSearch.optimize).");

   const char* firstFailDoc =
      "First-fail branching: the unbound variable of xs with the smallest domain (first on ties), "
      "then x == x.min, else x != x.min.";
   m.def("firstFail",&firstFail<Factory::Veci>,py::arg("cp"),py::arg("xs"),firstFailDoc);
   m.def("firstFail",&firstFail<std::vector<var<int>::Ptr>>,py::arg("cp"),py::arg("xs"),firstFailDoc);
   m.def("firstFail",&firstFail<std::vector<var<bool>::Ptr>>,py::arg("cp"),py::arg("xs"),firstFailDoc);
   const char* smallestDoc =
      "Smallest-start branching: the unbound variable x of xs with the smallest minimum (first on ties), "
      "then x == x.min, else x != x.min. The usual heuristic for start times in scheduling.";
   m.def("smallest",&smallest<Factory::Veci>,py::arg("cp"),py::arg("xs"),smallestDoc);
   m.def("smallest",&smallest<std::vector<var<int>::Ptr>>,py::arg("cp"),py::arg("xs"),smallestDoc);
   const char* inc = "Static-order branching: the first unbound variable x of xs, then x == x.min, else x != x.min.";
   const char* dec = "Static-order branching: the first unbound variable x of xs, then x == x.max, else x != x.max.";
   m.def("inputOrderIncreasing",&inputOrderIncreasing<Factory::Veci>,py::arg("cp"),py::arg("xs"),inc);
   m.def("inputOrderIncreasing",&inputOrderIncreasing<std::vector<var<int>::Ptr>>,py::arg("cp"),py::arg("xs"),inc);
   m.def("inputOrderDecreasing",&inputOrderDecreasing<Factory::Veci>,py::arg("cp"),py::arg("xs"),dec);
   m.def("inputOrderDecreasing",&inputOrderDecreasing<std::vector<var<int>::Ptr>>,py::arg("cp"),py::arg("xs"),dec);
   const char* ffi =
      "First-fail for interchangeable values (bins, colours, ...): the unbound variable x with the smallest "
      "domain, tried with the values 0..m+1 only, m the largest value already used in xs (-1 if none).";
   m.def("firstFailInterchangeable",&firstFailInterchangeable<Factory::Veci>,py::arg("cp"),py::arg("xs"),ffi);
   m.def("firstFailInterchangeable",&firstFailInterchangeable<std::vector<var<int>::Ptr>>,py::arg("cp"),py::arg("xs"),ffi);
   m.def("land",[](const std::vector<std::function<Branches(void)>>& bs) { return land(bs);},py::arg("branchings"),
         "Sequential composition: at each node, the alternatives of the first branching that has any.");
   // Restarts and LNS (see search.hpp). Callbacks may be Python functions; a failure
   // raised in one (e.g. by cp.post in freeze) is a failure for the search, as dfs
   // treats any exception thrown by an alternative as a failure.
   using Body = std::function<Branches(void)>;
   m.def("limitFailures",[](CPSolver::Ptr cp,int n,Body body) { return limitFailures(cp,n,std::move(body));},
         py::arg("cp"),py::arg("n"),py::arg("body"),
         "The branching body, abandoned once its subtree has met n failures; re-entering it starts a new count.");
   m.def("limitTime",[](CPSolver::Ptr cp,double seconds,Body body) { return limitTime(cp,seconds,std::move(body));},
         py::arg("cp"),py::arg("seconds"),py::arg("body"),
         "The branching body, abandoned once its subtree has run for that many seconds.");
   m.def("repeat",[](CPSolver::Ptr cp,Body body,Action onRepeat,std::function<bool(void)> until) {
      if (until)
         return repeat(cp,std::move(body),std::move(onRepeat),std::move(until));
      return repeat(cp,std::move(body),std::move(onRepeat));
   },py::arg("cp"),py::arg("body"),py::arg("onRepeat"),py::arg("until") = py::none(),
     R"doc(Restarts: an unbounded series of runs of the branching body, all from the same node.

onRepeat() runs before every run but the first (it may post constraints; if that
fails, the next run starts). The series stops once until() returns True (never, if
None) or an enclosing limit fires. Wrap body in limitFailures to bound each run.)doc");
   m.def("lns",[](CPSolver::Ptr cp,Action capture,Action freeze,Body search,Limit iterationLimit,int maxStall) {
      return lns(cp,std::move(capture),std::move(freeze),std::move(search),std::move(iterationLimit),maxStall);
   },py::arg("cp"),py::arg("capture"),py::arg("freeze"),py::arg("search"),
     py::arg("iterationLimit") = py::none(),py::arg("maxStall") = 0,
     R"doc(Large neighbourhood search, as a branching.

Each iteration runs the branching search from the same node, under
iterationLimit(stats) if given. capture() is called at each solution, to record it;
from the second iteration on, freeze() posts constraints fixing part of the last
captured solution (skipped until there is one). It stops after maxStall consecutive
iterations without improvement (if maxStall > 0), or when an outer limit fires.)doc");
   m.def("DFFFail",[](CPSolver::Ptr cp,const Factory::Veci& vars) {
                      DFSearch search(cp,firstFail(cp,vars));
                      return search;
                   },py::arg("cp"),py::arg("xs"),"A DFSearch of cp with the firstFail branching on xs.");
   using FVInt2Bool = std::function<bool(var<int>::Ptr)>;
   using FVInt2Int  = std::function<int(var<int>::Ptr)>;
   m.def("selectMin",static_cast<var<int>::Ptr (*)(const Factory::Veci&,FVInt2Bool,FVInt2Int)>(&selectMin3),
         py::arg("xs"),py::arg("test"),py::arg("key"),
         "The variable x of xs with test(x) true and the smallest key(x) (first on ties), or None.");
   m.def("selectFirst",static_cast<var<int>::Ptr (*)(const Factory::Veci&,FVInt2Bool)>(&selectFirst),py::arg("xs"),py::arg("test"),
         "The first variable x of xs with test(x) true, or None.");
   m.def("selectFirst",static_cast<var<int>::Ptr (*)(const std::vector<var<int>::Ptr>&,FVInt2Bool)>(&selectFirst),py::arg("xs"),py::arg("test"),
         "The first variable x of xs with test(x) true, or None.");
   using IntSet   = std::vector<int>;
   using IntTest  = std::function<bool(int)>;
   using IntKey   = std::function<py::object(int)>;
   using IntBody  = std::function<Branches(int)>;
   m.def("forall",[](CPSolver::Ptr cp,const IntSet& S,IntBody body) {
      return forall(cp,S,std::move(body));
   },py::arg("cp"),py::arg("S"),py::arg("body"),
     R"doc(A branching running body(i) for each i of S, in order.

body(i) returns Branches; the loop stays on i until body(i) returns empty Branches
(e.g. label(cp, x[i]) once x[i] is bound), then moves on. Its state follows the search.)doc");
   m.def("forall",[](CPSolver::Ptr cp,const IntSet& S,IntKey order,IntBody body) {
      return forall(cp,S,std::move(order),std::move(body));
   },py::arg("cp"),py::arg("S"),py::arg("order"),py::arg("body"),
     "As forall(cp, S, body), taking next the i of S not done yet with the smallest order(i), evaluated when "
     "chosen (ties: first in S). Keys are compared with <, so a tuple breaks ties.");
   m.def("forall",[](CPSolver::Ptr cp,const IntSet& S,IntTest suchThat,IntKey order,IntBody body) {
      return forall(cp,S,std::move(suchThat),std::move(order),std::move(body));
   },py::arg("cp"),py::arg("S"),py::arg("suchThat"),py::arg("order"),py::arg("body"),
     "As forall(cp, S, order, body), over the i with suchThat(i) true only: e.g. "
     "forall(cp, range(n), lambda i: not x[i].isBound, lambda i: x[i].size, lambda i: label(cp, x[i])).");
   m.def("label",[](CPSolver::Ptr cp,var<int>::Ptr x) {
      return label(cp,x);
   },py::arg("cp"),py::arg("x"),
     "One labeling step: Branches x == x.min, else x != x.min; empty Branches once x is bound. Meant as a forall body.");
   m.def("label",[](CPSolver::Ptr cp,var<int>::Ptr x,IntKey o1) {
      return label(cp,x,std::move(o1));
   },py::arg("cp"),py::arg("x"),py::arg("by"),
     "As label(cp, x), trying the value v of x with the smallest by(v) (ties: smallest v); by=lambda v: -v tries the largest first.");
   m.def("label",[](CPSolver::Ptr cp,var<int>::Ptr x,IntKey o1,IntKey o2) {
      return label(cp,x,std::move(o1),std::move(o2));
   },py::arg("cp"),py::arg("x"),py::arg("by"),py::arg("then"),
     "As label(cp, x, by), ties on by(v) broken by the smallest then(v).");
   m.def("indomain_min",static_cast<Branches (*)(CPSolver::Ptr,var<int>::Ptr)>(&indomain_min),py::arg("cp"),py::arg("x"),
         "Branches x == x.min, else x != x.min (empty Branches if x is None).");
   m.def("indomain_max",static_cast<Branches (*)(CPSolver::Ptr,var<int>::Ptr)>(&indomain_max),py::arg("cp"),py::arg("x"),
         "Branches x == x.max, else x != x.max (empty Branches if x is None).");
   m.def("selectFirstUnbound",&selectFirstUnbound<Factory::Veci>,py::arg("xs"),
         "The first unbound variable of xs, or None.");
   m.def("selectFirstUnbound",&selectFirstUnbound<std::vector<var<int>::Ptr>>,py::arg("xs"),
         "The first unbound variable of xs, or None.");
   m.def("selectFirstFail",&selectFirstFail<Factory::Veci>,py::arg("xs"),
         "The unbound variable of xs with the smallest domain (first on ties), or None.");
   m.def("selectFirstFail",&selectFirstFail<std::vector<var<int>::Ptr>>,py::arg("xs"),
         "The unbound variable of xs with the smallest domain (first on ties), or None.");
   m.def("maxBoundValue",&maxBoundValue<Factory::Veci>,py::arg("xs"),py::arg("none") = -1,
         "The largest value among the bound variables of xs, or none if no variable is bound.");
   m.def("maxBoundValue",&maxBoundValue<std::vector<var<int>::Ptr>>,py::arg("xs"),py::arg("none") = -1,
         "The largest value among the bound variables of xs, or none if no variable is bound.");
   m.def("indomainUpTo",&indomainUpTo<var<int>::Ptr>,py::arg("cp"),py::arg("x"),py::arg("lo"),py::arg("hi"),
         "Branches x == lo | x == lo+1 | ... | x == hi.");
}
