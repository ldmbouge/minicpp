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

#ifndef __FAIL_H
#define __FAIL_H

enum Status { Failure,Success,Suspend };

//#define CPPFAIL 1

#if defined(CPPFAIL)
static inline void failNow() {
    throw Failure;
}

// Only a failure is caught: any other exception propagates (see runFailable).
#define TRYFAIL try {
#define ONFAIL  } catch(Status) {
#define ENDFAIL }

#else

#include <stdio.h>
#include <setjmp.h>

extern __thread jmp_buf* ptr;

#define TRYFAIL  { \
   jmp_buf buf; \
   jmp_buf* old = ptr; \
   int st = _setjmp(buf); \
   if (st==0) { \
      ptr = &buf;

#define ONFAIL ptr = old; \
     } else {             \
      ptr = old;

#define ENDFAIL }}

static inline void failNow() {
   _longjmp(*ptr,1);
}

#endif

#include <exception>

/**
 * A test telling whether a caught exception is a solver failure. See setFailureTest.
 */
using FailureTest = bool (*)(const std::exception_ptr&);

/**
 * Add to what isFailureException accepts. The Python bindings use it to recognize
 * their minicpp.Failure exception, raised by a solver failure in Python code (an
 * alternative, a solution listener, ...) and caught by the search. nullptr (the
 * default) leaves only a thrown Status.
 */
void setFailureTest(FailureTest test);

/**
 * Whether the exception p is a solver failure: a thrown Status (failNow() under
 * CPPFAIL, or a binding reporting one), or what the test given to setFailureTest
 * accepts. Any other exception is an error, not a failure.
 */
bool isFailureException(const std::exception_ptr& p);

/**
 * Run body, and tell whether it failed: by failNow(), or by throwing a failure
 * exception (see isFailureException). Any other exception propagates, so an error
 * is never mistaken for a failure.
 *
 * In longjmp mode, a C++ exception leaving a TRYFAIL body skips the restore of
 * the failure handler: ptr would keep pointing at that body's jmp_buf, which no
 * longer exists. The handler is therefore restored here before going on.
 * Note that the catch below never longjmps: a caller that must turn the result
 * into failNow() does so after runFailable returns.
 */
template <class F> bool runFailable(F&& body)
{
#if !defined(CPPFAIL)
   jmp_buf* const saved = ptr;
#endif
   bool failed = false;
   try {
      TRYFAIL {
         body();
      } ONFAIL {
         failed = true;
      } ENDFAIL
   } catch (...) {
#if !defined(CPPFAIL)
      ptr = saved;
#endif
      if (!isFailureException(std::current_exception()))
         throw;
      failed = true;
   }
   return failed;
}

#endif
