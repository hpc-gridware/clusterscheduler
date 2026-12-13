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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief work - a job that consumes a requested amount of CPU, memory or I/O
 *
 * The load generator the tests submit. The "cheat options" are deliberate:
 * they let a job ignore SIGXCPU, change its process group or daemonize, so
 * that the resource limits and the process tracking can be tested against a
 * job that actively tries to escape them.
 */
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <csignal>

#include "uti/ocs_parse_number.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/sge_daemonize.h"

volatile int should_stop = 0;   ///< Set from the signal handler to end the run

/* cpu load profile */
int working_time = 0;   ///< Seconds to burn CPU for
int nproc = 0;          ///< How many processes burn CPU in parallel

/* mem load profile */
int stack_mb = 0;   ///< Stack to reserve, in MB
int stack_kb = 0;   ///< Stack to reserve, in KB

#if defined(DARWIN) || defined(LINUX) || defined(FREEBSD)
int malloc_mb = 0;   ///< Heap to allocate, in MB
#else
size_t malloc_mb = 0;   ///< Heap to allocate, in MB
#endif
int malloc_kb = 0;   ///< Heap to allocate, in KB
int touch_mb = 0;   ///< Heap to allocate and write, so that it is resident, in MB
char *volatile touched_memory = nullptr;   ///< Keeps the -touchM buffer observable, so it is really allocated

/* io load profile */
int in = -1;    ///< Descriptor to read from, -1 when no read load was asked for
int out = -1;   ///< Descriptor to write to, -1 when no write load was asked for

/* cheat profile */   
int block_sigxcpu = 0;   ///< Ignore SIGXCPU, to test what happens when a job outlives its CPU limit
int block_sigxfsz = 0;   ///< Ignore SIGXFSZ, to test what happens when a job outgrows its file limit
int change_pgrp = 0;     ///< Move into a new process group, to test whether the job is still tracked
int do_daemonize = 0;    ///< Detach from the controlling terminal, for the same reason

/* options */

/** @brief Produce load until SIGALRM ends the run: compute, touch memory and copy file bytes
 * @param mmp the memory to touch (malloc_mb MiB), nullptr for none
 */
void work(char *mmp);
static void reserve_stack_mem_mb(int n);
static void reserve_stack_mem_kb(int n);


static void usage(int exit_code);
void stop_work(int signo);

static void usage(int exit_code) {
   FILE *fp;

   if (exit_code)
      fp = stderr;
   else 
      fp = stdout;

   fprintf(fp, "usage:\n");
   fprintf(fp, "work [options]\n");
   fprintf(fp, "  options are:\n");
   fprintf(fp, "cpu\n");
   fprintf(fp, "   [-f n]            do work 'n' times using 'n' processes default is 1 process\n");
   fprintf(fp, "   [-w n]            work 'n' seconds default is 100 seconds\n");

   fprintf(fp, "io\n");
   fprintf(fp, "   [-in fname]       read from <fname>\n");
   fprintf(fp, "   [-out fname]      write to <fname>\n");

   fprintf(fp, "mem\n");
   fprintf(fp, "   [-stackK n]       force stack size with at least 'n' KB\n");
   fprintf(fp, "   [-stackM n]       force stack size with at least 'n' MB\n");
   fprintf(fp, "   [-mallocK n]      force malloc() with 'n' KB\n");
   fprintf(fp, "   [-mallocM n]      force malloc() with 'n' MB\n");
   fprintf(fp, "   [-touchM n]       force malloc() with 'n' MB and write it, so that it is resident\n");
   fprintf(fp, "cheat options:\n");
   fprintf(fp, "   [-block_sigxcpu]  ignore SIGXCPU\n");
   fprintf(fp, "   [-block_sigxfsz]  ignore SIGXFSZ\n");
   fprintf(fp, "   [-change_pgrp]    change process group\n");  
   fprintf(fp, "   [-daemonize]      daemonize\n");

   exit(exit_code);
}

/**
 * @brief Entry point of the load generator: allocates, touches and burns what the options ask for
 * @param argc argument count
 * @param argv argument vector, see usage()
 * @return 0 on success, 1 if memory could not be allocated
 */
int main(int argc, char *argv[]) {
   int i;
   char *kmp = nullptr, *mmp = nullptr, *tmp = nullptr; /* pointers for mallocing */

   // the numbers of the options are parsed strictly since CS-3423, "10s" is no working time
   while (argc>1 && argv[1][0] == '-') {
      /* ---------------------- cpu load cmd line options ------- */
      if (!strcmp(argv[1], "-w")) {
         argc--;
         argv++;
         if (argc== 1 || !ocs::uti::parse_number(argv[1], working_time))
            usage(1);
   
/*          fprintf(stderr, "-w = %d\n", working_time); */
         argc--;
         argv++;
         continue;
      }
      if (!strcmp(argv[1], "-f")) {
         argc--;
         argv++;

         if (argc== 1 || !ocs::uti::parse_number(argv[1], nproc))
            usage(1);
/*          fprintf(stderr, "-f = %d\n", nproc); */
         argc--;
         argv++;
         continue;
      }
      /* ---------------------- cheat cmd line options ------- */
      if (!strcmp(argv[1], "-block_sigxcpu")) {
         block_sigxcpu = 1;
         argc--;
         argv++;
         continue;
      }
      if (!strcmp(argv[1], "-block_sigxfsz")) {
         block_sigxfsz = 1;
         argc--;
         argv++;
         continue;
      }
      if (!strcmp(argv[1], "-change_pgrp")) {
         change_pgrp = 1;
         argc--;
         argv++;
         continue;
      }
      if (!strcmp(argv[1], "-daemonize")) {
         do_daemonize = 1;
         argc--;
         argv++;
         continue;
      }

      /* ---------------------- malloc cmd line options ------- */
      if (!strcmp(argv[1], "-mallocM")) {
         argc--;
         argv++;
         if (argc== 1 || !ocs::uti::parse_number(argv[1], malloc_mb))
            usage(1);
         argc--;
         argv++;
         continue;
      }

      if (!strcmp(argv[1], "-touchM")) {
         argc--;
         argv++;
         if (argc == 1 || !ocs::uti::parse_number(argv[1], touch_mb) || touch_mb < 0) {
            usage(1);
         }
         argc--;
         argv++;
         continue;
      }

      if (!strcmp(argv[1], "-mallocK")) {
         argc--;
         argv++;
         if (argc== 1 || !ocs::uti::parse_number(argv[1], malloc_kb))
            usage(1);
         argc--;
         argv++;
         continue;
      }

      /* ---------------------- io cmd line options ------- */
      if (!strcmp(argv[1], "-in")) {
         argc--;
         argv++;
         if (argc==1)
            usage(1);
         if ((in = open(argv[1], O_RDONLY, 0644))<0) {
            fprintf(stderr, "cannot read from \"%s\": %s\n", 
               argv[1], ocs_strerror(errno));
         }
         argc--;
         argv++;
         continue;
      }

      if (!strcmp(argv[1], "-out")) {
         argc--;
         argv++;
         if (argc== 1)
            usage(1);
         if ((out = open(argv[1], O_CREAT|O_APPEND|O_WRONLY, 0644))<0) {
            fprintf(stderr, "cannot write to \"%s\": %s\n", 
               argv[1], ocs_strerror(errno));
         }
         argc--;
         argv++;
         continue;
      }

      /* ---------------------- stack cmd line options ------- */
      if (!strcmp(argv[1], "-stackM")) {
         argc--;
         argv++;
         if (argc== 1 || !ocs::uti::parse_number(argv[1], stack_mb))
            usage(1);
         argc--;
         argv++;
         continue;
      }

      if (!strcmp(argv[1], "-stackK")) {
         argc--;
         argv++;
         if (argc== 1 || !ocs::uti::parse_number(argv[1], stack_kb))
            usage(1);
         argc--;
         argv++;
         continue;
      }
      if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "-help")) {
         usage(0);
      }
      fprintf(stderr, "unknown option \"%s\"\n", argv[1]);
      usage(1);
   }

#ifdef SIGXFSZ
   if (block_sigxfsz) {
      sigset_t sigset;
      sigemptyset(&sigset);
      sigaddset(&sigset, SIGXFSZ);
      sigprocmask(SIG_BLOCK, &sigset, nullptr);
      printf("blocking signal SIGXFSZ\n");
      fflush(stdout);
   }
#endif
#ifdef SIGXCPU
   if (block_sigxcpu) {
      sigset_t sigset;
      sigemptyset(&sigset);
      sigaddset(&sigset, SIGXCPU);
      sigprocmask(SIG_BLOCK, &sigset, nullptr);
      printf("blocking signal SIGXCPU\n");
      fflush(stdout);
   }
#endif
   
   if (change_pgrp) {
      u_long old_pgrp, new_pgrp;
      old_pgrp = GETPGRP;
      SETPGRP;
      new_pgrp = GETPGRP;
      printf("changed pgrp from %d to %d\n", 
         (int)old_pgrp, (int)new_pgrp);
      fflush(stdout);
   }

   if (do_daemonize) {
      int keep_open[3];
      dup2(0, 3);
      dup2(1, 4);
      dup2(2, 5);
      keep_open[0] = 3;
      keep_open[1] = 4;
      keep_open[2] = 5;

      sge_daemonize(keep_open, 3);
      dup2(3, 0);
      dup2(4, 1);
      dup2(5, 2);
   }

   if (malloc_kb) {
      printf("going to alloce %d kb via malloc\n", malloc_kb); fflush(stdout);
      if (!(kmp = ocs::uti::c_alloc_uninit<char>(1024*malloc_kb))) {
         printf("failed getting %d kb mem via malloc\n", malloc_kb); fflush(stdout);
         return 1;
      } else {
         printf("got %d kb mem via malloc\n", malloc_kb); fflush(stdout);
      }
   }
   if (malloc_mb) { 
      printf("going to alloce %d mb via malloc\n", malloc_mb); fflush(stdout);
      if (!(mmp = ocs::uti::c_alloc_uninit<char>(1024*1024*malloc_mb))) {
         printf("failed getting %d mb mem via malloc\n", malloc_mb); fflush(stdout);
         return 1;
      } else {
         printf("got %d mb mem via malloc\n", malloc_mb); fflush(stdout);
      }
   }

   if (touch_mb) {
      printf("going to alloc and write %d mb\n", touch_mb); fflush(stdout);
      size_t size = static_cast<size_t>(touch_mb) * 1024 * 1024;
      tmp = ocs::uti::c_alloc_uninit<char>(size);
      if (tmp == nullptr) {
         printf("failed getting %d mb mem via malloc\n", touch_mb); fflush(stdout);
         return 1;
      }
      // write every byte - only memory which was written is resident
      memset(tmp, 1, size);
      // the buffer is never read: without this, an optimized build drops malloc() and memset() altogether
      touched_memory = tmp;
      printf("got and wrote %d mb\n", touch_mb); fflush(stdout);
   }

   if (stack_kb) {
      printf("going to alloce %d kb on stack ", stack_kb); fflush(stdout);
      reserve_stack_mem_kb(stack_kb);
      printf("got %d kb mem on stack\n", stack_kb); fflush(stdout);
   }
   if (stack_mb) {
      printf("going to alloce %d mb on stack ", stack_mb); fflush(stdout);
      reserve_stack_mem_mb(stack_mb);
      printf("got %d mb mem on stack\n", stack_mb); fflush(stdout);
   }


   fprintf(stderr, "Forking %d times.\n", nproc-1);
   /* fork nproc-1 times */
   if (nproc) {
      for (i=1; i<nproc && fork()>0; i++)
         ;
   }

   if (working_time) {
      /* install signal handler for SIGALRM */
      signal(SIGALRM, stop_work); 
   /*       fprintf(stderr, "Working for %d seconds.\n", working_time); */
      alarm(working_time);
      work(mmp);
   }
  
   if (in>=0)
      close(in);
   if (out>=0)
      close(out);
   if (kmp)
      ocs::uti::c_free(kmp);
   if (mmp)
      ocs::uti::c_free(mmp);
   if (tmp)
      ocs::uti::c_free(tmp);

   return 0;
}

void work(char *mmp) {
   float a=0.0, b = 0.1;
   char c;
   char *miter = nullptr, *miter_max = nullptr;
   char buffer[2];

   if (mmp) {
      miter = mmp;
      miter_max = &mmp[1024*1024*malloc_mb];
   }

   while (!should_stop) {
      a = a + b;
      if (mmp) {
         c = *miter + 1;
         *miter = c;
         miter += 8;
         if (miter >= miter_max)
            miter = mmp;
      }
      if (in >= 0) {
         if (read(in, buffer, 1) == -1) {
            fprintf(stderr, "error reading from file: %s\n", ocs_strerror(errno));
            close(in); in = -1;
         }
      }
      if (out >= 0) {
         if (write(out, buffer, 1) != 1) {
            fprintf(stderr, "error writing to file: %s\n", ocs_strerror(errno));
            close(out); out = -1;
         }
      }
   }
}

/** @brief Signal handler for SIGALRM: ends the run
 * @param signo the signal that arrived
 */
void stop_work(int signo) {
   should_stop = 1;
}

static void reserve_stack_mem_kb(int n) {
   char stack_mem[1024];   
   stack_mem[0] = '\0';
   if (n==1) {
      printf(".%s\n", stack_mem); fflush(stdout);
      return;
   }
   printf("."); fflush(stdout);
   reserve_stack_mem_kb(n-1);
   return;
}


static void reserve_stack_mem_mb(int n) {
   char stack_mem[1024*1024];   
   stack_mem[0] = '\0';
   if (n==1) {
      printf(".%s\n", stack_mem); fflush(stdout);
      return;
   }
   printf("."); fflush(stdout);
   reserve_stack_mem_mb(n-1);
   return;
}
