// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <set>
#include <tuple>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

using Tuple = std::tuple<int,int,int>;

// All solutions (x, y, z) of the model built by `post`, labelling x, y, z.
template <class Post>
std::set<Tuple> solveAll(int xl,int xu,int yl,int yu,int zl,int zu,Post post) {
   using namespace Factory;
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp,xl,xu);
   auto y = makeIntVar(cp,yl,yu);
   auto z = makeIntVar(cp,zl,zu);
   std::set<Tuple> sols;
   TRYFAIL
      post(cp,x,y,z);
   ONFAIL
      cp.dealloc();
      return sols;
   ENDFAIL
   std::vector<var<int>::Ptr> vars = {x,y,z};
   DFSearch search(cp,firstFail(cp,vars));
   search.onSolution([&] { sols.insert({x->min(),y->min(),z->min()}); });
   search.solve();
   cp.dealloc();
   return sols;
}

template <class Rel>
std::set<Tuple> brute(int xl,int xu,int yl,int yu,int zl,int zu,Rel rel) {
   std::set<Tuple> sols;
   for (int x = xl; x <= xu; x++)
      for (int y = yl; y <= yu; y++)
         for (int z = zl; z <= zu; z++)
            if (rel(x,y,z)) sols.insert({x,y,z});
   return sols;
}

const std::vector<std::pair<int,int>> ranges = {{-4,4},{-3,-1},{0,3},{2,5},{-5,0},{-1,1},{0,0},{-6,-6}};

// z == x * y over every combination of mixed-sign ranges
int testProduct() {
   using namespace Factory;
   int n = 0;
   for (auto [xl,xu] : ranges)
      for (auto [yl,yu] : ranges)
         for (auto [zl,zu] : std::vector<std::pair<int,int>>{{-20,20},{-6,6},{1,9},{-9,-1},{0,0},{4,4}}) {
            auto got = solveAll(xl,xu,yl,yu,zl,zu,[](auto cp,auto x,auto y,auto z) { cp->post(mul(x,y,z)); });
            auto exp = brute(xl,xu,yl,yu,zl,zu,[](int x,int y,int z) { return x * y == z; });
            assert(got == exp);
            n++;
         }
   std::cout << "product: " << n << " cases OK" << std::endl;
   return 0;
}

// z == x^2, through mul(x, x, z) and square(x)
int testSquare() {
   using namespace Factory;
   for (auto [xl,xu] : ranges)
      for (auto [zl,zu] : std::vector<std::pair<int,int>>{{-5,30},{0,0},{2,10},{9,9},{4,16}}) {
         auto got = solveAll(xl,xu,0,0,zl,zu,[](auto cp,auto x,auto,auto z) { cp->post(mul(x,x,z)); });
         auto exp = brute(xl,xu,0,0,zl,zu,[](int x,int,int z) { return x * x == z; });
         assert(got == exp);
      }
   // domain consistency: z = x^2 with z in {4, 9}: x in {-3,-2,2,3}
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp,-5,5);
   auto z = square(x);
   assert(z->min() == 0 && z->max() == 25);
   cp->post(z != 0); cp->post(z != 1);
   cp->post(z <= 9);
   assert(x->size() == 4 && !x->contains(0) && !x->contains(1) && x->contains(-3) && x->contains(2));
   for (int w = 0; w <= 25; w++)
      assert(z->contains(w) == (w == 4 || w == 9));
   cp.dealloc();
   std::cout << "square: OK" << std::endl;
   return 0;
}

// z == x / y, truncated towards 0
int testDiv() {
   using namespace Factory;
   for (auto [xl,xu] : ranges)
      for (auto [yl,yu] : ranges) {
         auto got = solveAll(xl,xu,yl,yu,-10,10,[](auto cp,auto x,auto y,auto z) { cp->post(div(x,y) == z); });
         auto exp = brute(xl,xu,yl,yu,-10,10,[](int x,int y,int z) { return y != 0 && x / y == z; });
         assert(got == exp);
      }
   std::cout << "div: OK" << std::endl;
   return 0;
}

// bounds propagation on a positive product
int testBounds() {
   using namespace Factory;
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp,1,10);
   auto y = makeIntVar(cp,1,10);
   auto z = x * y;
   assert(z->min() == 1 && z->max() == 100);
   cp->post(z >= 50);
   assert(x->min() == 5 && y->min() == 5);   // x >= ceil(50 / 10)
   cp->post(x <= 6);
   assert(y->min() == 9);                    // y >= ceil(50 / 6)
   assert(z->max() == 60);
   cp.dealloc();
   std::cout << "bounds: OK" << std::endl;
   return 0;
}

int main() {
   testProduct();
   testSquare();
   testDiv();
   testBounds();
   return 0;
}
