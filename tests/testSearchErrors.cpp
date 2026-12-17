// Failures versus errors in the search (DFSearch).
//  - a failure, whether failNow() or a thrown failure exception (a Status, or what the
//    test given to setFailureTest accepts), fails the node: same statistics either way,
//    also inside a scoped limit (limitFailures);
//  - any other exception thrown by an alternative, a solution listener or a repeat's
//    onRepeat is an error: it propagates out of solve, which leaves the state at the
//    root and the failure handler as it was, so that the solver can search again.
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

using namespace Factory;

struct Boom : std::runtime_error {
   Boom() : std::runtime_error("boom") {}
};
struct MyFailure {};

// What an injected failure does, at the alternatives the test picks.
enum Inject { None, Longjmp, ThrowStatus, ThrowMine, ThrowBoom };

static void inject(Inject how)
{
   switch (how) {
      case None:
         break;
      case Longjmp:
         failNow();
         break;
      case ThrowStatus:
         throw Failure;
      case ThrowMine:
         throw MyFailure();
      case ThrowBoom:
         throw Boom();
   }
}

// First fail over x, whose k-th alternative (k counted from 0 over the whole search)
// first runs inject(how) when pick(k) holds.
static std::function<Branches(void)> instrumented(CPSolver::Ptr cp,Veci& x,Inject how,
                                                  std::function<bool(int)> pick)
{
   auto ff = firstFail(cp,x);
   auto count = std::make_shared<int>(0);
   return [ff,how,pick,count]() -> Branches {
      Branches b = ff();
      if (b.size() == 0)
         return b;
      std::vector<Action> alts;
      for (auto& alt : b)
         alts.push_back([alt,how,pick,count] {
            int const k = (*count)++;
            if (pick(k))
               inject(how);
            alt();
         });
      return Branches(alts);
   };
}

struct Model {
   CPSolver::Ptr cp;
   Veci x;
   Model() : cp(makeSolver()),x(intVarArray(cp,4,0,3)) {
      cp->post(allDifferent(x));
   }
   bool atRoot() const {
      for (size_t i = 0; i < x.size(); i++)
         if (x[i]->size() != 4)
            return false;
      return true;
   }
};

static bool sameStats(const SearchStatistics& a,const SearchStatistics& b)
{
   return a.numberOfSolutions() == b.numberOfSolutions()
      && a.numberOfFailures() == b.numberOfFailures()
      && a.numberOfNodes() == b.numberOfNodes();
}

static SearchStatistics run(Inject how,std::function<bool(int)> pick)
{
   Model m;
   DFSearch search(m.cp,instrumented(m.cp,m.x,how,pick));
   return search.solve();
}

static SearchStatistics runLimited(Inject how,std::function<bool(int)> pick,int maxFailures)
{
   Model m;
   DFSearch search(m.cp,limitFailures(m.cp,maxFailures,instrumented(m.cp,m.x,how,pick)));
   return search.solve();
}

int main()
{
   auto never = [](int) { return false; };
   auto everyThird = [](int k) { return k % 3 == 1; };

   // A failure exception fails the node exactly as failNow() does.
   SearchStatistics const plain = run(None,never);
   assert(plain.numberOfSolutions() == 24);
   SearchStatistics const jumped = run(Longjmp,everyThird);
   assert(jumped.numberOfFailures() > 0);
   assert(jumped.numberOfSolutions() < 24);
   assert(sameStats(jumped,run(ThrowStatus,everyThird)));

   // ... also inside a scoped limit, which must count it in its scope.
   for (int n = 1; n <= 6; n++)
      assert(sameStats(runLimited(Longjmp,everyThird,n),runLimited(ThrowStatus,everyThird,n)));

   // setFailureTest adds failure exceptions; without it, the same exception is an error.
   setFailureTest([](const std::exception_ptr& p) {
      try {
         std::rethrow_exception(p);
      } catch (MyFailure&) {
         return true;
      } catch (...) {
         return false;
      }
   });
   assert(sameStats(jumped,run(ThrowMine,everyThird)));
   setFailureTest(nullptr);
   bool propagated = false;
   try {
      run(ThrowMine,everyThird);
   } catch (MyFailure&) {
      propagated = true;
   }
   assert(propagated);

   // An error in an alternative leaves solve; the solver is then back at the root,
   // the failure handler is unchanged, and the same solver searches again.
   {
      Model m;
#if !defined(CPPFAIL)
      jmp_buf* const handler = ptr;
#endif
      DFSearch search(m.cp,instrumented(m.cp,m.x,ThrowBoom,[](int k) { return k == 7; }));
      bool thrown = false;
      try {
         search.solve();
      } catch (Boom&) {
         thrown = true;
      }
      assert(thrown);
      assert(m.atRoot());
#if !defined(CPPFAIL)
      assert(ptr == handler);
#endif
      DFSearch again(m.cp,firstFail(m.cp,m.x));
      assert(sameStats(again.solve(),plain));
      assert(m.atRoot());
   }

   // An error in a solution listener leaves solve too.
   {
      Model m;
      DFSearch search(m.cp,firstFail(m.cp,m.x));
      int seen = 0;
      search.onSolution([&seen] {
         if (++seen == 3)
            throw Boom();
      });
      bool thrown = false;
      try {
         search.solve();
      } catch (Boom&) {
         thrown = true;
      }
      assert(thrown);
      assert(seen == 3);
      assert(m.atRoot());
      DFSearch again(m.cp,firstFail(m.cp,m.x));
      assert(again.solve().numberOfSolutions() == 24);
   }

   // An error in repeat's onRepeat (an unbounded node) leaves solve as well.
   {
      Model m;
      int iterations = 0;
      auto body = firstFail(m.cp,m.x);
      DFSearch search(m.cp,repeat(m.cp,body,[&iterations] {
         if (++iterations == 2)
            throw Boom();
      },[] { return false; }));
      bool thrown = false;
      try {
         search.solve();
      } catch (Boom&) {
         thrown = true;
      }
      assert(thrown);
      assert(m.atRoot());
      DFSearch again(m.cp,firstFail(m.cp,m.x));
      assert(again.solve().numberOfSolutions() == 24);
   }

   // A failure at the root (the branching itself fails) is a failed search, not a crash.
   {
      Model m;
      DFSearch search(m.cp,[]() -> Branches {
         failNow();
         return Branches({});
      });
      SearchStatistics const s = search.solve();
      assert(s.numberOfSolutions() == 0);
      assert(s.numberOfFailures() == 1);
      assert(m.atRoot());
   }

   std::cout << "testSearchErrors: OK" << std::endl;
   return 0;
}
