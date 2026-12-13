/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 * 
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 * 
 *  Sun Microsystems Inc., March, 2001
 * 
 * 
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 * 
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 * 
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 * 
 *   Copyright: 2001 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Unit tests for profiling in `libs/uti`
 */

#include <cstdio>
#include <cstdlib>
#include <math.h>
#include <unistd.h>
#include <pthread.h>
#include <cstring>
#include <string>

#include "uti/sge_profiling.h"
#include "uti/sge_string.h"
#include "uti/ocs_Alloc.h"

/** @brief Do test
 * @return non-zero or true when the case passed
 */
int do_test();

/** @brief Test case: params
 * @return non-zero or true when the case passed
 */
int test_params();

/** @brief Test case: the thread is active exactly while one of its levels is started (CS-3056)
 * @return EXIT_SUCCESS when the case passed, EXIT_FAILURE otherwise
 */
int test_all_flag_follows_levels();

/** @brief Test case: error messages are appended to the caller's text, a successful call leaves it alone
 * @return EXIT_SUCCESS when the case passed, EXIT_FAILURE otherwise
 */
int test_error_text();

void *do_sleep(void *);

void *do_calc(void *);

void *do_calc2(void *);

void *do_malloc(void *);


int main(int argc, char *argv[]) {
   int ret = EXIT_SUCCESS;

   set_thread_name(pthread_self(), "test_uti_profiling.do_test");
   /* First with profiling enabled */
   printf("Testing with profiling enabled.\n");
   ret = do_test();

   if (ret == EXIT_SUCCESS) {
      /* Then with profiling disabled */
      printf("Testing with profiling disabled.\n");
      sge_prof_set_enabled(false);
      ret = do_test();
   }

   if (ret == EXIT_SUCCESS) {
      /* Then again with profiling re-enabled */
      printf("Testing with profiling re-enabled.\n");
      sge_prof_set_enabled(true);
      ret = do_test();
   }

   if (ret == EXIT_SUCCESS) {
      ret = test_params();
   }

   if (ret == EXIT_SUCCESS) {
      ret = test_all_flag_follows_levels();
   }

   if (ret == EXIT_SUCCESS) {
      ret = test_error_text();
   }

   return ret;
}

/**
 * @brief Compare prof_is_active(SGE_PROF_ALL) with what a step expects
 * @param step the step, named in the error message
 * @param expected whether the thread should be active
 * @return true if prof_is_active(SGE_PROF_ALL) is as expected
 */
static bool all_flag_is(const char *step, const bool expected) {
   if (prof_is_active(SGE_PROF_ALL) != expected) {
      printf("%s: prof_is_active(SGE_PROF_ALL) is %s, expected %s\n", step,
             expected ? "false" : "true", expected ? "true" : "false");
      return false;
   }
   return true;
}

int test_all_flag_follows_levels() {
   bool ok = true;

   prof_start(SGE_PROF_CUSTOM1);
   ok = all_flag_is("one level started", true) && ok;
   prof_stop(SGE_PROF_CUSTOM1);
   ok = all_flag_is("the only level stopped", false) && ok;

   prof_start(SGE_PROF_CUSTOM1);
   prof_start(SGE_PROF_CUSTOM2);
   prof_stop(SGE_PROF_CUSTOM1);
   ok = all_flag_is("one of two levels stopped", true) && ok;
   prof_stop(SGE_PROF_CUSTOM2);
   ok = all_flag_is("both levels stopped", false) && ok;

   prof_start(SGE_PROF_ALL);
   prof_stop(SGE_PROF_CUSTOM1);
   ok = all_flag_is("one level of a fully profiled thread stopped", true) && ok;
   prof_stop(SGE_PROF_ALL);
   ok = all_flag_is("the thread stopped as a whole", false) && ok;

   if (ok) {
      printf("test_all_flag_follows_levels successful\n\n");
   }
   return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

int test_error_text() {
   bool ok = true;
   const auto invalid_level = static_cast<prof_level>(SGE_PROF_ALL + 1);
   const std::string previous = "previous text";

   // the message is appended, what the caller had in the string stays in front
   std::string error = previous;
   if (prof_start(invalid_level, error) || error.size() <= previous.size() ||
       error.compare(0, previous.size(), previous) != 0) {
      printf("prof_start() of an invalid level did not append an error text: \"%s\"\n", error.c_str());
      ok = false;
   }

   // a second error is appended after the first
   const size_t first_size = error.size();
   if (prof_stop(invalid_level, error) || error.size() <= first_size) {
      printf("prof_stop() of an invalid level did not append to the existing error text: \"%s\"\n", error.c_str());
      ok = false;
   }

   // prof_get_info_string() of an invalid level returns the caller's error text, as before with the dstring
   const char *info = prof_get_info_string(invalid_level, false, error);
   if (info != error.c_str()) {
      printf("prof_get_info_string() of an invalid level did not return the error text\n");
      ok = false;
   }

   // a successful call does not touch the string; SGE_PROF_ALL, because starting a single level also measures
   // SGE_PROF_OTHER, which is not started after test_all_flag_follows_levels() and would report that
   std::string untouched;
   if (!prof_start(SGE_PROF_ALL, untouched) || !prof_stop(SGE_PROF_ALL, untouched) || !untouched.empty()) {
      printf("starting and stopping SGE_PROF_ALL failed or wrote an error text: \"%s\"\n", untouched.c_str());
      ok = false;
   }

   if (ok) {
      printf("test_error_text successful\n\n");
   }
   return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

int test_params() {
   int ret = EXIT_SUCCESS;

   /* Test formerly broken actions for SGE_PROF_ALL level */

   prof_start(SGE_PROF_ALL);

   if (prof_is_active(SGE_PROF_ALL) != 1) {
      printf("prof_is_active(SGE_PROF_ALL) did not return 1!");
      ret = EXIT_FAILURE;
   }

   printf("the following prof_output_info call should output multiple profiling lines\n");
   prof_output_info(SGE_PROF_ALL, false, "test:\n");

   prof_stop(SGE_PROF_ALL);

   if (ret == EXIT_SUCCESS) {
      printf("test_params successful\n\n");
   }

   return ret;
}

int do_test() {
   pthread_t sleep_thread, calc_thread, calc2_thread, malloc_thread;

   std::string error;

   if (!prof_start(SGE_PROF_OTHER, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_start(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_CUSTOM1, "Main Loop", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_OTHER, "other", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }
   /*}*/

   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);

   pthread_create(&sleep_thread, nullptr, do_sleep, nullptr);
   sleep(1);
/*   set_thread_name(sleep_thread, "Sleep Thread");*/
/*   set_thread_prof_status_by_name(sleep_thread, "Sleep Thread", true);*/

   pthread_create(&calc_thread, nullptr, do_calc, nullptr);
   sleep(1);
/*   set_thread_name(calc_thread, "Calc Thread");
   set_thread_prof_status_by_name(calc_thread, "Calc Thread", true);*/

   pthread_create(&calc2_thread, nullptr, do_calc2, nullptr);
   sleep(1);
/*   set_thread_name(calc2_thread, "Calc2 Thread");
   set_thread_prof_status_by_name(calc2_thread, "Calc2 Thread", true);*/

   pthread_create(&malloc_thread, nullptr, do_malloc, nullptr);
/*   set_thread_name(malloc_thread, "Malloc Thread");
   set_thread_prof_status_by_name(malloc_thread, "Malloc Thread", true);*/

   pthread_join(sleep_thread, nullptr);
   pthread_join(calc_thread, nullptr);
   pthread_join(calc2_thread, nullptr);
   pthread_join(malloc_thread, nullptr);

   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);


   printf("after nested profiling:\n");
   printf("%s\n", prof_get_info_string(SGE_PROF_ALL, false, error));

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);
   printf("%s\n", prof_get_info_string(SGE_PROF_ALL, false, error));

   if (!prof_reset(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   printf("after reset: \n");
   printf("%s\n", prof_get_info_string(SGE_PROF_CUSTOM1, false, error));

   if (!prof_stop(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_stop(SGE_PROF_OTHER, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }


   return EXIT_SUCCESS;
}

/** @brief A worker that sleeps, so the profiler has wall time to attribute
 * @param p unused
 * @return the thread's result; the tests ignore it
 */
void *do_sleep(void *p) {
   std::string error;

   set_thread_name(pthread_self(), "test_uti_profiling.do_sleep");

/*   if (thread_prof_active_by_id(pthread_self())) {*/

   if (!prof_start(SGE_PROF_OTHER, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_start(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_start(SGE_PROF_CUSTOM2, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_CUSTOM1, "sleep thread", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_CUSTOM2, "sleep_thread_printf", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }
/*   }*/

   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);

   sleep(10);


   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM2);

   printf("Hello World!\n");
   sleep(1);

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM2);

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);
   printf("%s\n", prof_get_info_string(SGE_PROF_ALL, false, error));

   /*if (thread_prof_active_by_id(pthread_self())) {*/
   if (!prof_stop(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_stop(SGE_PROF_CUSTOM2, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_stop(SGE_PROF_OTHER, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }
   /*}*/

   return nullptr;
}


/** @brief A worker that burns CPU, so the profiler has user time to attribute
 * @param p unused
 * @return the thread's result; the tests ignore it
 */
void *do_calc(void *p) {
   int num = 3000;
   int i = 0;
   double x, y, z;
   std::string error;

   set_thread_name(pthread_self(), "test_uti_profiling.do_calc");

   /*if (thread_prof_active_by_id(pthread_self())) {   */
   if (!prof_start(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_CUSTOM1, "calc thread", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }
   /*}*/

   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);

   for (i = 0; i < num; i++) {
      x = sin(i % 10);
      y = cos(i % 10);
      z = x * y;
   }

   for (i = 0; i < num; i++) {
      x++;
   }

   for (i = 0; i < num; i++) {
      x = tan(i % 10);
   }

   sleep(4);

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);
   printf("%s\n", prof_get_info_string(SGE_PROF_ALL, false, error));

   if (!prof_stop(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }


   /* to please the compiler on irix */
   x = z;

   return nullptr;
}

/** @brief A worker that burns CPU differently, so two busy threads can be told apart
 * @param p unused
 * @return the thread's result; the tests ignore it
 */
void *do_calc2(void *p) {
   int num = 7000;
   int i = 0;
   int x, y;
   std::string error;

   set_thread_name(pthread_self(), "test_uti_profiling.do_calc2");

   /*if (thread_prof_active_by_id(pthread_self())) {*/
   if (!prof_start(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_CUSTOM1, "calc2 thread", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }
   /*}*/

   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);

   for (i = 0; i < num; i++) {
      x = sin(i % 10);
      y = cos(i % 10);
   }

   sleep(5);

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);
   printf("%s\n", prof_get_info_string(SGE_PROF_ALL, false, error));

   if (!prof_stop(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   /* to please the compiler on irix */
   y = x;
   x = y;


   return nullptr;
}

/** @brief A worker that allocates and frees, so the profiler sees a different kind of work
 * @param p unused
 * @return the thread's result; the tests ignore it
 */
void *do_malloc(void *p) {
   char *text;
   int count = 90000;
   int i;
   std::string error;

   set_thread_name(pthread_self(), "test_uti_profiling.do_malloc");

   /*if (thread_prof_active_by_id(pthread_self())) {*/
   if (!prof_start(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }

   if (!prof_set_level_name(SGE_PROF_CUSTOM1, "malloc thread", error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }
   /*}*/

   PROF_START_MEASUREMENT(SGE_PROF_CUSTOM1);

   for (i = 0; i < count; i++) {
      text = strdup("malloc thread");
      ocs::uti::c_free(text);
   }

   PROF_STOP_MEASUREMENT(SGE_PROF_CUSTOM1);

   printf("%s\n", prof_get_info_string(SGE_PROF_ALL, false, error));

   if (!prof_stop(SGE_PROF_CUSTOM1, error)) {
      fprintf(stderr, SFNMAX, error.c_str());
      fflush(stderr);
      fprintf(stderr, "\n");
      error.clear();
   }


   return nullptr;
}

