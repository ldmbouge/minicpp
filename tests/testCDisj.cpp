// Constructive disjunction tests (CDisjunction / Factory::cdisj).
//  - hand cases: max(x,y), a precedence disjunction, a clause dead from the start,
//    a disjunction with no viable clause;
//  - exact root pruning: disjunctions of single-atom clauses whose propagators are domain
//    consistent, checked against a brute-force reference of constructive disjunction
//    (each original keeps the union of what the live clauses support, to a fixpoint);
//  - random models (base constraints + several disjunctions with multi-atom clauses):
//    search enumerates exactly the brute-force solutions, and root pruning is sound.
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <random>
#include <set>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

using namespace Factory;
using Sol = std::vector<int>;

// ---------------------------------------------------------------- atoms
enum Kind { EQ, NE, LE, ULE, UGE, UNE };   // x==y+k, x!=y+k, x<=y+k, x<=k, x>=k, x!=k
struct Atom { Kind kind; int x, y, k; };
using Conj = std::vector<Atom>;
using Disj   = std::vector<Conj>;

bool holds(const Atom& a,const Sol& s) {
   switch (a.kind) {
      case EQ:  return s[a.x] == s[a.y] + a.k;
      case NE:  return s[a.x] != s[a.y] + a.k;
      case LE:  return s[a.x] <= s[a.y] + a.k;
      case ULE: return s[a.x] <= a.k;
      case UGE: return s[a.x] >= a.k;
      case UNE: return s[a.x] != a.k;
   }
   return false;
}
bool holds(const Conj& c,const Sol& s) {
   for (auto& a : c)
      if (!holds(a,s))
         return false;
   return true;
}
bool holds(const Disj& d,const Sol& s) {
   for (auto& c : d)
      if (holds(c,s))
         return true;
   return false;
}

// state one atom inside a clause, over the clause's clones
void stateAtom(CDisjunction::Clause& c,const Atom& a,const std::vector<var<int>::Ptr>& x) {
   switch (a.kind) {
      case EQ:
         c.post(equal(c[x[a.x]],c[x[a.y]],a.k));
         break;
      case NE:
         c.post(notEqual(c[x[a.x]],c[x[a.y]],a.k));
         break;
      case LE:
         c.post(c[x[a.x]] <= c[x[a.y]] + a.k);
         break;
      case ULE:
         c.post(c[x[a.x]] <= a.k);
         break;
      case UGE:
         c.post(c[x[a.x]] >= a.k);
         break;
      case UNE:
         c.post(c[x[a.x]] != a.k);
         break;
   }
}

CDisjunction::Ptr postDisj(CPSolver::Ptr cp,const Disj& d,const std::vector<var<int>::Ptr>& x) {
   auto cd = cdisj(cp);
   for (auto& cl : d)
      cd->clause([&](CDisjunction::Clause& c) { for (auto& a : cl) stateAtom(c,a,x); });
   cp->post(cd);
   return cd;
}

// ---------------------------------------------------------------- brute force
using Doms = std::vector<std::set<int>>;

template <class F> void forAll(const Doms& D,F f) {
   const int n = (int)D.size();
   std::vector<std::vector<int>> v(n);
   for (int i = 0; i < n; i++) v[i].assign(D[i].begin(),D[i].end());
   for (auto& vi : v) if (vi.empty()) return;
   std::vector<int> idx(n,0);
   Sol s(n);
   while (true) {
      for (int i = 0; i < n; i++) s[i] = v[i][idx[i]];
      f(s);
      int i = 0;
      while (i < n && ++idx[i] == (int)v[i].size()) idx[i++] = 0;
      if (i == n) return;
   }
}

// Reference constructive disjunction for disjunctions of single-atom clauses (each atom
// domain consistent): to a fixpoint, D(x) <- D(x) /\ U_{live k} S_k(x), with S_k(x) the
// values of x supported by clause k on D, and S_k(x) = D(x) when clause k ignores x.
// Returns false on failure.
bool referenceCD(Doms& D,const std::vector<Disj>& ds) {
   const int n = (int)D.size();
   bool changed = true;
   while (changed) {
      changed = false;
      for (auto& d : ds) {
         Doms U(n);
         std::vector<bool> free(n,false);
         bool anyLive = false;
         for (auto& cl : d) {
            const Atom& a = cl[0];
            Doms S(n);
            forAll(D,[&](const Sol& s) {
               if (holds(a,s))
                  for (int i = 0; i < n; i++)
                     S[i].insert(s[i]);
            });
            const bool live = !S[a.x].empty();
            if (!live) continue;
            anyLive = true;
            for (int i = 0; i < n; i++) {
               const bool mentioned = i == a.x || ((a.kind == EQ || a.kind == NE || a.kind == LE) && i == a.y);
               if (!mentioned) free[i] = true;
               else U[i].insert(S[i].begin(),S[i].end());
            }
         }
         if (!anyLive) return false;
         for (int i = 0; i < n; i++) {
            if (free[i]) continue;
            std::set<int> nd;
            for (int v : D[i]) if (U[i].count(v)) nd.insert(v);
            if (nd.size() != D[i].size()) {
               D[i] = nd;
               changed = true;
            }
            if (nd.empty()) return false;
         }
      }
   }
   return true;
}

Doms domsOf(const std::vector<var<int>::Ptr>& x) {
   Doms D;
   for (auto& xi : x) {
      std::set<int> s;
      for (int v = xi->min(); v <= xi->max(); v++) if (xi->contains(v)) s.insert(v);
      D.push_back(s);
   }
   return D;
}

std::vector<var<int>::Ptr> makeVars(CPSolver::Ptr cp,const Doms& D) {
   std::vector<var<int>::Ptr> x;
   for (auto& d : D) x.push_back(makeIntVar(cp,std::vector<int>(d.begin(),d.end())));
   return x;
}

// ---------------------------------------------------------------- hand cases
void testMax() {   // objcp Clo/cdisj/main.m
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp,5,10), y = makeIntVar(cp,4,11), m = makeIntVar(cp,0,20);
   cp->post(x <= m);
   cp->post(y <= m);
   auto cd = cdisj(cp);
   cd->clause([&](CDisjunction::Clause& c) { c.post(equal(c[m],c[x],0)); });
   cd->clause([&](CDisjunction::Clause& c) { c.post(equal(c[m],c[y],0)); });
   cp->post(cd);
   assert(m->min() == 5 && m->max() == 11);     // the inequalities alone give 5..20
   DFSearch search(cp,firstFail(cp,{x,y,m}));
   int nbSol = 0;
   search.onSolution([&] {
      nbSol++;
      assert(m->min() == std::max(x->min(),y->min()));
   });
   auto st = search.solve();
   assert(nbSol == 6 * 8 && st.numberOfFailures() == 0);
}

void testPrecedence() {   // s1 + 5 <= s2  \/  s2 + 5 <= s1, with s1 in 0..2, s2 in 0..10
   CPSolver::Ptr cp = makeSolver();
   auto s1 = makeIntVar(cp,0,2), s2 = makeIntVar(cp,0,10);
   auto cd = cdisj(cp);
   cd->clause([&](CDisjunction::Clause& c) { c.post(c[s1] + 5 <= c[s2]); });
   cd->clause([&](CDisjunction::Clause& c) { c.post(c[s2] + 5 <= c[s1]); });
   cp->post(cd);
   assert(cd->nbAlive() == 1);                   // the second order is impossible
   assert(s1->min() == 0 && s1->max() == 2 && s2->min() == 5 && s2->max() == 10);
   cp->post(s2 <= 6);                            // the surviving clause keeps propagating
   assert(s1->max() == 1);
}

void testDeadClauses() {
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp,0,9), y = makeIntVar(cp,0,9);
   auto cd = cdisj(cp);
   cd->clause([&](CDisjunction::Clause& c) { c.post(c[x] >= 20); });          // dead while stated
   cd->clause([&](CDisjunction::Clause& c) { c.post(equal(c[x],c[y],3)); });
   assert(cd->nbAlive() == 1);
   cp->post(cd);
   assert(x->min() == 3 && y->max() == 6);

   CPSolver::Ptr cp2 = makeSolver();
   auto u = makeIntVar(cp2,0,3), v = makeIntVar(cp2,0,3);
   auto cd2 = cdisj(cp2);
   cd2->clause([&](CDisjunction::Clause& c) { c.post(equal(c[u],c[v],5)); });
   cd2->clause([&](CDisjunction::Clause& c) { c.post(equal(c[v],c[u],5)); });
   bool failed = false;
   TRYFAIL
      cp2->post(cd2);
   ONFAIL
      failed = true;
   ENDFAIL
   assert(failed);
}

// ---------------------------------------------------------------- random
Atom randomAtom(std::mt19937& rng,int n,int maxV,bool dcOnly) {
   std::uniform_int_distribution<int> var(0,n-1), val(0,maxV), off(-2,2);
   const Kind kinds[] = {EQ,NE,LE,ULE,UGE,UNE};
   const Kind dcKinds[] = {LE,ULE,UGE,UNE};
   Kind k = dcOnly ? dcKinds[rng() % 4] : kinds[rng() % 6];
   int x = var(rng), y = var(rng);
   while (y == x) y = var(rng);
   switch (k) {
      case ULE: case UGE: case UNE: return {k,x,x,val(rng)};
      default:                      return {k,x,y,off(rng)};
   }
}

Doms randomDoms(std::mt19937& rng,int n,int maxV) {
   Doms D(n);
   for (auto& d : D) {
      for (int v = 0; v <= maxV; v++) if (rng() % 4) d.insert(v);
      if (d.empty()) d.insert(rng() % (maxV + 1));
   }
   return D;
}

void testRootExact(int nbInst) {
   std::mt19937 rng(20261215);
   int nbFailed = 0, nbPruned = 0;
   for (int t = 0; t < nbInst; t++) {
      const int n = 2 + rng() % 3, maxV = 4 + rng() % 3;
      Doms D = randomDoms(rng,n,maxV);
      std::vector<Disj> ds(1 + rng() % 2);
      for (auto& d : ds) {   // every clause constrains the same pivot, so pruning happens
         const int pivot = rng() % n;
         d.resize(2 + rng() % 2);
         for (auto& cl : d) {
            Atom a = randomAtom(rng,n,maxV,true);
            if (a.y == pivot) a.y = a.x;
            if (a.kind == ULE || a.kind == UGE || a.kind == UNE) a.y = pivot;
            a.x = pivot;
            if (a.y == a.x && (a.kind == LE)) a.y = (pivot + 1) % n;
            cl = {a};
         }
      }
      Doms ref = D;
      const bool refOk = referenceCD(ref,ds);
      CPSolver::Ptr cp = makeSolver();
      auto x = makeVars(cp,D);
      bool ok = true;
      TRYFAIL
         for (auto& d : ds) postDisj(cp,d,x);
      ONFAIL
         ok = false;
      ENDFAIL
      if (ok != refOk || (ok && domsOf(x) != ref)) {
         std::cerr << "root mismatch on instance " << t << std::endl;
         assert(false);
      }
      nbFailed += !ok;
      nbPruned += ok && ref != D;
   }
   std::cout << "root-exact: " << nbInst << " instances, " << nbPruned << " pruned, "
             << nbFailed << " infeasible at the root" << std::endl;
   assert(nbPruned > nbInst / 5 && nbFailed > 0);   // the instances do exercise pruning and failure
}

void testRandomSearch(int nbInst) {
   std::mt19937 rng(147);
   long totalSols = 0;
   for (int t = 0; t < nbInst; t++) {
      const int n = 3 + rng() % 2, maxV = 3 + rng() % 3;
      Doms D = randomDoms(rng,n,maxV);
      std::vector<Disj> ds(1 + rng() % 3);
      for (auto& d : ds) {
         d.resize(2 + rng() % 2);
         for (auto& cl : d) {
            cl.resize(1 + rng() % 2);
            for (auto& a : cl) a = randomAtom(rng,n,maxV,false);
         }
      }
      Atom base = randomAtom(rng,n,maxV,false);   // one plain constraint, outside any disjunction
      std::set<Sol> expected;
      forAll(D,[&](const Sol& s) {
         bool ok = holds(base,s);
         for (auto& d : ds) ok = ok && holds(d,s);
         if (ok) expected.insert(s);
      });
      CPSolver::Ptr cp = makeSolver();
      auto x = makeVars(cp,D);
      bool rootFailed = false;
      TRYFAIL
         switch (base.kind) {   // base constraint on the originals
            case EQ:
               cp->post(equal(x[base.x],x[base.y],base.k));
               break;
            case NE:
               cp->post(notEqual(x[base.x],x[base.y],base.k));
               break;
            case LE:
               cp->post(x[base.x] <= x[base.y] + base.k);
               break;
            case ULE:
               cp->post(x[base.x] <= base.k);
               break;
            case UGE:
               cp->post(x[base.x] >= base.k);
               break;
            case UNE:
               cp->post(x[base.x] != base.k);
               break;
         }
         for (auto& d : ds) postDisj(cp,d,x);
      ONFAIL
         rootFailed = true;
      ENDFAIL
      std::set<Sol> found;
      if (!rootFailed) {
         Doms root = domsOf(x);                   // soundness: solutions survive the root
         for (auto& s : expected)
            for (int i = 0; i < n; i++) assert(root[i].count(s[i]));
         DFSearch search(cp,firstFail(cp,x));
         search.onSolution([&] {
            Sol s;
            for (auto& xi : x) s.push_back(xi->min());
            assert(!found.count(s));
            found.insert(s);
         });
         search.solve();
      }
      if (found != expected) {
         std::cerr << "solution mismatch on instance " << t << ": " << found.size()
                   << " found, " << expected.size() << " expected" << std::endl;
         assert(false);
      }
      totalSols += expected.size();
   }
   std::cout << "search: " << nbInst << " instances, " << totalSols << " solutions" << std::endl;
}

int main() {
   testMax();
   testPrecedence();
   testDeadClauses();
   testRootExact(800);
   testRandomSearch(400);
   std::cout << "testCDisj: all passed" << std::endl;
   return 0;
}
