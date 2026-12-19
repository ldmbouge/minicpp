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

#ifndef __INTVAR_H
#define __INTVAR_H

#include <iostream>
#include <iomanip>
#include <vector>
#include <functional>
#include <assert.h>
#include "avar.hpp"
#include "varitf.hpp"
#include "acstr.hpp"
#include "solver.hpp"
#include "domain.hpp"
#include "trailList.hpp"
#include "matrix.hpp"

class IntVarImpl :public var<int> { 
   CPSolver::Ptr           _solver;
   BitDomain::Ptr             _dom;
   trailList<Constraint::Ptr> _onBindList;
   trailList<Constraint::Ptr> _onBoundsList;
   trailList<Constraint::Ptr> _onDomList;
   struct DomainListener :public IntNotifier {
      IntVarImpl* theVar;
      DomainListener(IntVarImpl* x) : theVar(x) {}
      void empty() override;
      void bind() override;
      void change()  override;
      void changeMin() override;
      void changeMax() override;
   };
   DomainListener*       _domListener;
public:
   IntVarImpl(CPSolver::Ptr& cps,int min,int max);
   IntVarImpl(CPSolver::Ptr& cps,int n) : IntVarImpl(cps,0,n-1) {}
   Storage::Ptr getStore() override   { return _solver->getStore();}
   CPSolver::Ptr getSolver() override { return _solver;}
   int min() const override { return _dom->min();}
   int max() const override { return _dom->max();}
   int size() const override { return _dom->size();}
   bool isBound() const override { return _dom->isBound();}
   bool contains(int v) const override { return _dom->member(v);}
   bool containsBase(int v) const override { return _dom->memberBase(v);}
   bool changed() const noexcept override  { return _dom->changed();}

// var<bool>::assign(bool) hides this on purpose. gcc reports the hiding here, at
// the hidden function, so it is silenced here (clang: in var<bool> below).
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverloaded-virtual"
#endif
   void assign(int v) override;
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
   void remove(int v) override;
   void removeBelow(int newMin) override;
   void removeAbove(int newMax) override;
   void updateBounds(int newMin,int newMax) override;
   
   TLCNode* whenBind(Action&& f) override;
   TLCNode* whenBoundsChange(Action&& f) override;
   TLCNode* whenDomainChange(Action&& f) override;
   TLCNode* propagateOnBind(Constraint::Ptr c)  override         { return _onBindList.emplace_back(std::move(c));}
   TLCNode* propagateOnBoundChange(Constraint::Ptr c)  override  { return _onBoundsList.emplace_back(std::move(c));}
   TLCNode* propagateOnDomainChange(Constraint::Ptr c ) override { return _onDomList.emplace_back(std::move(c));}

    std::ostream& print(std::ostream& os) const override {
       // if (size() == 1)
       //     os << min();
       // else
       os << "x_" << getId() << '(' << *_dom << ')';
       return os;
    }
};

class IntVarViewOpposite :public var<int> {
   var<int>::Ptr _x;
public:
   IntVarViewOpposite(const var<int>::Ptr& x) : _x(x) {}
   Storage::Ptr getStore() override   { return _x->getStore();}
   CPSolver::Ptr getSolver() override { return _x->getSolver();}
   int min() const  override { return - _x->max();}
   int max() const  override { return - _x->min();}
   int size() const override { return _x->size();}
   bool isBound() const override { return _x->isBound();}
   bool contains(int v) const override { return _x->contains(-v);}
   bool changed() const noexcept override  { return _x->changed();}
   
   void assign(int v) override { _x->assign(-v);}
   void remove(int v) override { _x->remove(-v);}
   void removeBelow(int newMin) override { _x->removeAbove(-newMin);}
   void removeAbove(int newMax) override { _x->removeBelow(-newMax);}
   void updateBounds(int newMin,int newMax) override { _x->updateBounds(-newMax,-newMin);}
   
   TLCNode* whenBind(Action&& f) override { return _x->whenBind(std::move(f));}
   TLCNode* whenBoundsChange(Action&& f) override { return _x->whenBoundsChange(std::move(f));}
   TLCNode* whenDomainChange(Action&& f) override { return _x->whenDomainChange(std::move(f));}
   TLCNode* propagateOnBind(Constraint::Ptr c)          override { return _x->propagateOnBind(c);}
   TLCNode* propagateOnBoundChange(Constraint::Ptr c)   override { return _x->propagateOnBoundChange(c);}
   TLCNode* propagateOnDomainChange(Constraint::Ptr c ) override { return _x->propagateOnDomainChange(c);}
   std::ostream& print(std::ostream& os) const override {
      os << '{';
      for(int i = min();i <= max() - 1;i++) 
         if (contains(i)) os << i << ',';
      if (size()>0) os << max();
      return os << '}';      
   }
};

static inline int floorDiv(int a,int b) {
   const int q = a/b;
   return (a < 0 && q * b != a) ? q - 1 : q;
}
static inline int ceilDiv(int a,int b) {
   const int q = a / b;
   return (a > 0 && q * b != a) ? q + 1 : q;
}

/**
 * @brief The class is meant to represent a multiplicative (affine) view.
 *
 * Namely, this variable (\f$y\f$)
 * stands for \f$y = a * x\f$ (where \f$a\f$ is a constant).
 * The affine view can be used anywhere where a conventional variable is expected.
 * Note that the variable registers Observers and callbacks with variable \f$x\f$.
 */
class IntVarViewMul :public var<int> {
    var<int>::Ptr _x;
    int _a;
public:
   /**
    * Constructor that takes a variable and  a constant and creates the muliplicative view
    * @param x the source variable to view
    * @param a the scaling constant (multiplier)
    */
   IntVarViewMul(const var<int>::Ptr& x,int a) : _x(x),_a(a) { assert(a> 0);}
   Storage::Ptr getStore() override   { return _x->getStore();}
   CPSolver::Ptr getSolver() override { return _x->getSolver();}
   int min() const  override { return _a * _x->min();}
   int max() const  override { return _a * _x->max();}
   int size() const override { return _x->size();}
   bool isBound() const override { return _x->isBound();}
   bool contains(int v) const override { return (v % _a != 0) ? false : _x->contains(v / _a);}
   bool changed() const noexcept override  { return _x->changed();}
   
   void assign(int v) override {
      if (v % _a == 0)
         _x->assign(v / _a);
      else failNow();
   }
   void remove(int v) override {
      if (v % _a == 0)
         _x->remove(v / _a);
   }
   void removeBelow(int v) override { _x->removeBelow(ceilDiv(v,_a));}
   void removeAbove(int v) override { _x->removeAbove(floorDiv(v,_a));}
   void updateBounds(int min,int max) override { _x->updateBounds(ceilDiv(min,_a),floorDiv(max,_a));}   
   TLCNode* whenBind(Action&& f) override { return _x->whenBind(std::move(f));}
   TLCNode* whenBoundsChange(Action&& f) override { return _x->whenBoundsChange(std::move(f));}
   TLCNode* whenDomainChange(Action&& f) override { return _x->whenDomainChange(std::move(f));}
   TLCNode* propagateOnBind(Constraint::Ptr c)          override { return _x->propagateOnBind(c);}
   TLCNode* propagateOnBoundChange(Constraint::Ptr c)   override { return _x->propagateOnBoundChange(c);}
   TLCNode* propagateOnDomainChange(Constraint::Ptr c ) override { return _x->propagateOnDomainChange(c);}
   std::ostream& print(std::ostream& os) const override {
      os << '{';
      for(int i = min();i <= max() - 1;i++) 
         if (contains(i)) os << i << ',';
      if (size()>0) os << max();
      return os << '}';      
   }
};

/**
 * @brief The class is meant to represent an additive (affine) view.
 *
 * Namely, this variable (\f$y\f$)
 * stands for \f$y = x + o\f$ (where \f$o\f$ is a constant).
 * The affine view can be used anywhere where a conventional variable is expected.
 * Note that the variable registers Observers and callbacks with variable \f$x\f$.
 */
class IntVarViewOffset : public var<int> {
    var<int>::Ptr _x;
    int _o;
public:
   /**
    * Constructor that takes a variable and  a constant and creates the additive views
    * @param x the source variable to view
    * @param o the additive shift   
    */
   IntVarViewOffset(const var<int>::Ptr& x,int o) : _x(x),_o(o) {}
   Storage::Ptr getStore() override   { return _x->getStore();}
   CPSolver::Ptr getSolver() override { return _x->getSolver();}
   int min() const  override { return _o + _x->min();}
   int max() const  override { return _o + _x->max();}
   int size() const override { return _x->size();}
   bool isBound() const override { return _x->isBound();}
   bool contains(int v) const override { return _x->contains(v - _o);}
   bool changed() const noexcept override  { return _x->changed();}
   
   void assign(int v) override { _x->assign(v - _o);}
   void remove(int v) override { _x->remove(v - _o);}
   void removeBelow(int v) override { _x->removeBelow(v - _o);}
   void removeAbove(int v) override { _x->removeAbove(v - _o);}
   void updateBounds(int min,int max) override { _x->updateBounds(min - _o,max - _o);}   
   TLCNode* whenBind(Action&& f) override { return _x->whenBind(std::move(f));}
   TLCNode* whenBoundsChange(Action&& f) override { return _x->whenBoundsChange(std::move(f));}
   TLCNode* whenDomainChange(Action&& f) override { return _x->whenDomainChange(std::move(f));}
   TLCNode* propagateOnBind(Constraint::Ptr c)          override { return _x->propagateOnBind(c);}
   TLCNode* propagateOnBoundChange(Constraint::Ptr c)   override { return _x->propagateOnBoundChange(c);}
   TLCNode* propagateOnDomainChange(Constraint::Ptr c ) override { return _x->propagateOnDomainChange(c);}
   std::ostream& print(std::ostream& os) const override {
      os << '{';
      for(int i = min();i <= max() - 1;i++) 
         if (contains(i)) os << i << ',';
      if (size()>0) os << max();
      return os << '}';      
   }
};

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Woverloaded-virtual"
#endif

/**
 * @brief Template specialization for boolean domains.
 *
 * This class is meant to represent variables whose domain is \f$\{0,1\}\f$.
 * It offers an additional smart pointer type as well as convenience methods to
 * set and query the underlying Boolean domain.
 */
template <>
class var<bool> :public IntVarImpl {
public:
   using Ptr = handle_ptr<var<bool>>;
   /**
    * Constructor.
    * It only takes the owning solver and creates a Boolean domain.
    */
   var(CPSolver::Ptr& cps) : IntVarImpl(cps,0,1) {}
   /**
    * Query the domain.
    * @return true if and only if the Boolean variable is bound to 1
    */
   bool isTrue() const { return min()==1;}
   /**
    * Query the domain.
    * @return true if and only if the Boolean variable is bound to 0
    */
   bool isFalse() const { return max()==0;}
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Woverloaded-virtual"
#endif
   /**
    * Updates the domain of the variable
    * @param b is the value to be assigned to the variable. Note that this call
    * can trigger a failure event since setting the variable to `b` might cause a
    * domain wipe-out.
    */
    void assign(bool b)  { IntVarImpl::assign(b);}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
};
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

inline std::ostream& operator<<(std::ostream& os,const var<int>::Ptr& xp) {
    return xp->print(os);
}
inline std::ostream& operator<<(std::ostream& os,const var<bool>::Ptr& xp) {
    return xp->print(os);
}

/** 
 * Convenience output operator<< to print a C++ vector (STL) of variables.
 * @param os the stream to print to
 * @param v the C++ vector of objects of type `T` on an allocator of type `A` that should be printed.
 * @return the stream that we printed to
 */ 
template <class T,class A> inline std::ostream& operator<<(std::ostream& os,const std::vector<T,A>& v) {
   os << '[';
   for(typename std::vector<T,A>::size_type i = 0; i < v.size(); ++i) {
      os << v[i];
      if (i != v.size() - 1)
            os << ", ";
   }
   return os << ']';
}

namespace Factory {
   template <class Vec> var<int>::Ptr elementVar(const Vec& xs,var<int>::Ptr y);
};

/**
 * Templated derived class from `vector<T,A>` meant to provide one additional indexing bracket operator for _element_.
 * Namely, the class has one operator that allows in index a vector of variables with a CP variable. It creates
 * the necessary constraint and returns a fresh auxiliary variable.
 * @see `elementVar(const Vec& xs,var<int>::Ptr y)`
 */
template <class T,class A = std::allocator<T>>
class EVec : public std::vector<T,A> {
   typedef std::vector<T,A> BVec;
public:
   using BVec::BVec;
   //EVec() = delete;
   /**
    * Convenience [] operator to support a natural syntax for the element constraint.
    * The operator creates an auxiliary variable and imposes an element constraint to connect
    * the vector and the indexing variable with the fresh auxiliary
    * @param i the indexing variable
    * @return an auxiliary variable constrained to be the i^th element of the vector (of variables).
    * @see `elementVar(const Vec& xs,var<int>::Ptr y)`
    */
   var<int>::Ptr operator[](var<int>::Ptr i) {
      return Factory::elementVar(*this,i);
   }
   /**
    * Classic indexing operator with a constant
    * @param i is a constant
    * @return the i^th entry of the vector
    */
   T& operator[](typename BVec::size_type i)      { return BVec::operator[](i);}
   /**
    * Classic indexing operator with a constant (on a constant vector)
    * @param i is a constant
    * @return the i^th entry of the vector
    */
   T operator[](typename BVec::size_type i) const { return BVec::operator[](i);}
};

/**
 * @namespace Factory
 * @brief An instance of the Factory design pattern to manage all object creations.
 */
namespace Factory {
   /**
    * @brief Allocator type for integer variables
    */
   using alloci = stl::StackAdapter<var<int>::Ptr,Storage::Ptr>;
   /**
    * @brief Allocator type for boolean variables
    */
   using allocb = stl::StackAdapter<var<bool>::Ptr,Storage::Ptr>;
   /**
    * @brief Vector type (derived from the STL `vector<T>`) for integer variables
    */
   using Veci   = EVec<var<int>::Ptr,alloci>;
   /**
    * @brief Vector type (derived from the STL `vector<T>`) for boolean variables
    */
   using Vecb   = EVec<var<bool>::Ptr,allocb>;
   /**
    * Factory method to create an integer variable. Note that the variable is to be allocated
    * on the memory manager associated to the given solver.
    * @param cps the owning solver controlling the variable to be
    * @param min the lower bound of the integer variable
    * @param max the upper bound of the integer variable
    * @return a smart pointer to a solver allocated integer variable.
    */
   var<int>::Ptr makeIntVar(CPSolver::Ptr cps,int min,int max);
   /**
    * Factory method to create an integer variable. Note that the variable is to be allocated
    * on the memory manager associated to the given solver.
    * @param cps the owning solver controlling the variable to be
    * @param vals the list of values to be included in the domain
    * @return a smart pointer to a solver allocated integer variable.
    */
   var<int>::Ptr makeIntVar(CPSolver::Ptr cps,std::initializer_list<int> vals);
   /**
    * Factory method to create an integer variable. Note that the variable is to be allocated
    * on the memory manager associated to the given solver.
    * @param cps the owning solver controlling the variable to be
    * @param vals the list of values to be included in the domain
    * @return a smart pointer to a solver allocated integer variable.
    */
   var<int>::Ptr makeIntVar(CPSolver::Ptr cps,std::vector<int> const & vals);

    std::vector<var<int>::Ptr> makeIntVars(CPSolver::Ptr cps, int sz, int min, int max);

    /**
    * Factory method to create a Boolean variable. Note that the variable is to be allocated
    * on the memory manager associated to the given solver.
    * @param cps the owning solver controlling the variable to be
    * @return a smart pointer to a solver allocated Boolean variable.
    */
   var<bool>::Ptr makeBoolVar(CPSolver::Ptr cps);
   var<bool>::Ptr makeBoolVar(CPSolver::Ptr cps, bool value);
   /**
    * Factory method. Creates an opposite view on the given integer variable `x`. Namely, it returns `-x`
    * @param x the variable to be viewed
    * @return -x the opposite of `x`
    */
   inline var<int>::Ptr minus(var<int>::Ptr x)     { return new (x->getSolver()) IntVarViewOpposite(x);}
   /**
    * Factory operator. Creates an opposite view on the given integer variable `x`. Namely, it returns `-x`
    * @param x the variable to be viewed
    * @return -x the opposite of `x`
    */
   inline var<int>::Ptr operator-(var<int>::Ptr x) { return minus(x);}
   /**
    * Factory operator. Creates a multiplicative view on the given integer variable `x`. Namely, it returns `a * x`
    * @param x the variable to be viewed
    * @param a the scaling coefficient
    * @return `a * x` the scaled version of `x` by constant `a`
    *
    * Note: this can do simplifications based on the algebraic properties of `*` and the value of `a`.
    */
   inline var<int>::Ptr operator*(var<int>::Ptr x,int a) {
      if (a == 0)
         return makeIntVar(x->getSolver(),0,0);
      else if (a==1)
         return x;
      else if (a <0)
         return minus(new (x->getSolver()) IntVarViewMul(x,-a));
      else return new (x->getSolver()) IntVarViewMul(x,a);
   }
   /**
    * Factory operator. Creates a multiplicative view on the given integer variable `x`. Namely, it returns `a * x`
    * @param a the scaling coefficient
    * @param x the variable to be viewed
    * @return `a * x` the scaled version of `x` by constant `a`
    *
    * Note: this can do simplifications based on the algebraic properties of `*` and the value of `a`.
    */
   inline var<int>::Ptr operator*(int a,var<int>::Ptr x) { return x * a;}
   inline var<int>::Ptr operator*(var<bool>::Ptr x,int a)  { return Factory::operator*((var<int>::Ptr)x,a);}
   inline var<int>::Ptr operator*(int a,var<bool>::Ptr x)  { return x * a;}
   inline var<int>::Ptr operator+(var<int>::Ptr x,int a) { return new (x->getSolver()) IntVarViewOffset(x,a);}
   inline var<int>::Ptr operator+(int a,var<int>::Ptr x) { return new (x->getSolver()) IntVarViewOffset(x,a);}
   inline var<int>::Ptr operator-(var<int>::Ptr x,const int a) { return new (x->getSolver()) IntVarViewOffset(x,-a);}
   inline var<int>::Ptr operator-(const int a,var<int>::Ptr x) { return new (x->getSolver()) IntVarViewOffset(-x,a);}
   /**
    * Factory method. Allocates an array of integer variables to be used on the solver
    * @param cps the owner of the array
    * @param sz the size of the array (from 0 to sz-1)
    * @param min the smallest value for the domain of all variables in the array
    * @param max the largest value for the domain of all variables in the array
    * @return a subclass of std::vector<T> holding `var<int>::Ptr` instances to the newly
    * created variables. The subclass is meant to support indexing the array with
    * variables (element constraint) in addition to indexing with constants.
    */
   Veci intVarArray(CPSolver::Ptr cps,int sz,int min,int max);
   /**
    * Factory method. Allocates an array of integer variables to be used on the solver
    * @param cps the owner of the array
    * @param sz the size of the array (from 0 to sz-1)
    * @param n the largest value for the domain of all variables in the array
    * @return a subclass of std::vector<T> holding `var<int>::Ptr` instances to the newly
    * created variables. The subclass is meant to support indexing the array with
    * variables (element constraint) in addition to indexing with constants.
    */   
   Veci intVarArray(CPSolver::Ptr cps,int sz,int n);
   Veci intVarArray(CPSolver::Ptr cps,int sz,int min,int max);
   /**
    * Factory method. Allocates an array of integer variables to be used on the solver
    * @param cps the owner of the array
    * @param sz the size of the array (from 0 to sz-1)
    * @return a subclass of std::vector<T> holding `var<int>::Ptr` instances that are
    * initially equal to nullptr. The user of this method needs to fill the array with
    * references to variables obtained some other way.
    */   
   Veci intVarArray(CPSolver::Ptr cps,int sz);

   inline Veci operator<<(const Veci&a, const typename Veci::value_type& c) {
        Veci b(a.size(),(alloci(c->getStore())));
        b.push_back(c);
        return b;        
    }
   /**
    * Factory method. Allocates an array of Boolean variables to be used on the solver
    * @param cps the owner of the array
    * @param sz the size of the array (from 0 to sz-1)
    * @param createVar tells the factory method to fill the array with nullptr references
    * (`createVar` is false) or with actual fresh Boolean variables (`createVar` is true).
    * @return a subclass of std::vector<T> holding `var<bool>::Ptr` instances.
    */
   Vecb boolVarArray(CPSolver::Ptr cps,int sz,bool createVar = true);
   /**
    * Factory method. Allocates an array of integer variables of the specified size and
    * populate each entry by calling the first-order function body.
    * @param cps the owner of the array
    * @param sz the size of the array to create (from 0 to sz-1)
    * @param body a first-order function with type `int -> var<int>::Ptr` to obtain pointers
    * to each element to be stored in the array.
    */
   template<typename Fun> Veci intVarArray(CPSolver::Ptr cps,int sz,Fun body) {
      auto x = intVarArray(cps,sz);
      for(auto i=0u;i < x.size();i++)
         x[i] = body(i);
      return x;
   }
   /**
    * Factory method. Allocates an array of Boolean variables of the specified size and
    * populate each entry by calling the first-order function body.
    * @param cps the owner of the array
    * @param sz the size of the array to create (from 0 to sz-1)
    * @param body a first-order function with type `int -> var<bool>::Ptr` to obtain pointers
    * to each element to be stored in the array.
    */
   template<typename Fun> Vecb boolVarArray(CPSolver::Ptr cps,int sz,Fun body) {
      auto x = boolVarArray(cps,sz,false);
      for(auto i=0u;i < x.size();i++)
         x[i] = body(i);
      return x;
   }
   /**
    * Factory method. Allocates a rows x cols matrix of integer variables and
    * populates entry [i][j] by calling body(i,j).
    * @param cps the owner of the variables
    * @param rows the number of rows (from 0 to rows-1)
    * @param cols the number of columns (from 0 to cols-1)
    * @param body a function of type `(int,int) -> var<int>::Ptr`
    * @return a `Matrix<var<int>::Ptr,2>`; `flat()` gives all variables, row by row.
    */
   template <typename Fun>
   Matrix<var<int>::Ptr,2> intVarMatrix(CPSolver::Ptr cps,int rows,int cols,Fun body) {
      Matrix<var<int>::Ptr,2> x({rows,cols});
      for(int i=0;i < rows;i++)
         for(int j=0;j < cols;j++)
            x[i][j] = body(i,j);
      return x;
   }
   /**
    * Factory method. Allocates a rows x cols matrix of fresh integer variables,
    * each with domain [min,max].
    */
   inline Matrix<var<int>::Ptr,2> intVarMatrix(CPSolver::Ptr cps,int rows,int cols,int min,int max) {
      return intVarMatrix(cps,rows,cols,[cps,min,max](int,int) { return makeIntVar(cps,min,max);});
   }
   /**
    * Convenience function to sum up the number of values in an list of vectors (template)
    * provided as argument.
    * @param v the list of vectors
    * @return the sum of the vector sizes.
    */    
   template <class Vec>             size_t count(Vec& v) { return v.size();}
   template <class Vec,class ...Ts> size_t count(Vec& v,Ts... vecs) {
      return v.size() + count(vecs...);
   }
   template <class Vec> int fill(Vec& dest,int from,Vec& src) {
      for(auto& v : src)
         dest[from++]=v;
      return from;
   }
   template <class Vec,class ...Ts> int fill(Vec& dest,int from,Vec& src,Ts... vecs) {
      for(auto& v : src)
         dest[from++]=v;
      return fill(dest,from,vecs...);
   }
   /**
    * Convenience function to allocate an array of integer variables that holds _all_
    * the variables appearing in the arrays provided (as a variable length) argument list.
    * `v, vecs...` is a variadic list of at least one vector (of integer variables or Boolean
    * variables): `v` is peeled off the front, and count/fill recur on the rest.
    * @param v the first vector of the list
    * @param vecs the remaining vectors of the list (possibly none)
    * @return a newly allocated array holding all the variables, in the order of the list
    */
   template <class Vec,class ...Ts> Vec collect(Vec& v,Ts... vecs) {
      auto nbv = count(v,vecs...);
      auto cps = (*v.cbegin())->getSolver();
      Vec rv = Factory::intVarArray(cps,nbv);
      fill(rv,0,v,vecs...);
      return rv;
   }

};

/**
 * Convenience function callable from the debugger to print an integer variable
 * @param x a C pointer to a `var<int>`
 */ 
void printVar(var<int>* x);
/**
 * Convenience function callable from the debugger to print an integer variable
 * @param x a handle pointer to a `var<int>`, i.e., a `var<int>::Ptr`
 */ 
void printVar(var<int>::Ptr x);

inline auto valueOf(const Factory::Veci& v) {
    std::vector<int> r;
    r.reserve(v.size());
    for(const auto& vi : v)
        r.push_back(vi->min());
    return r;
}


#endif
