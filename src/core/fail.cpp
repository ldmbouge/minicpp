#include "fail.hpp"

#if !defined(CPPFAIL)
__thread jmp_buf* ptr = 0;
#endif

static FailureTest failureTest = nullptr;

void setFailureTest(FailureTest test)
{
   failureTest = test;
}

bool isFailureException(const std::exception_ptr& p)
{
   if (!p)
      return false;
   try {
      std::rethrow_exception(p);
   } catch (Status) {
      return true;
   } catch (...) {
      return failureTest != nullptr && failureTest(p);
   }
}
