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
 * @brief The process data collector: what each job on this host is consuming
 *
 * @see pdc.h for why the totals are accumulated rather than read.
 */

#if !defined(COMPILE_DC)

/** @brief Placeholder so the translation unit is not empty
 *
 * Everything in this file is behind `COMPILE_DC`; on a platform that does not
 * build the collector the compiler would otherwise see an empty file.
 */
int verydummypdc;

#   if defined(MODULE_TEST) || defined(PDC_STANDALONE)
#include <cstdio>
#include <cinttypes>
#include "uti/sge_language.h"
#include "uti/sge_os.h"
#include "uti/sge_log.h"

int main(int argc, char *argv[]) {
#ifdef __SGE_COMPILE_WITH_GETTEXT__  
   /* init language output for gettext() , it will use the right language */
   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */
   printf("sorry - no pdc for this architecture yet\n");
   return 0;
}
#endif
#else

/** @brief Ask the system headers for the kernel-visible struct layouts
 *
 * Some of the per-process fields the collector reads are only declared when
 * this is set before the headers are included.
 */
#define _KMEMUSER 1

#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <cstdlib>
#include <fcntl.h>
#include <csignal>
#include <sys/types.h>
#include <sys/time.h>

#if defined(FREEBSD)
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <fcntl.h>
#include <kvm.h>
#include <climits>
#endif

#if defined(DARWIN)
#include <sys/sysctl.h>
#include <mach/mach.h>
#include <mach/task.h>
#include <mach/mach_init.h>
#endif

#if defined(LINUX) || defined(SOLARIS) || defined(DARWIN) || defined (FREEBSD) || defined(NETBSD)

#include "uti/sge_os.h"
#endif

#if defined(LINUX) || defined(SOLARIS)
/** @brief printf conversion for a 64 bit unsigned value on this platform */
#  define F64 "%ld"
/** @brief scanf conversion for a 64 bit signed value on this platform */
#  define S64 "%li"
#else
#  define F64 "%d"
#  define S64 "%i"
#endif

#  if DEBUG
      static FILE *df = nullptr;
#  endif

#include <cerrno>
#include <memory>

#include "uti/sge_language.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_uidgid.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_parse_number.h"

#include "tom/ocs_Types.h"

#include "ocs_common_systemd.h"

#include "sgedefs.h"
#include "exec_ifm.h"
#include "pdc.h"
#include "procfs.h"
#include <cinttypes>

#include "msg_execd.h"

#if defined(PDC_STANDALONE)
#  include "uti/sge_log.h"
#  include "uti/sge_language.h"
#  if defined(LINUX)
#     include "sge_proc.h"
#  endif
#endif

/** @brief How often the collector is willing to re-read each kind of data
 *
 * A cap, not a schedule: a caller asking twice within the interval gets the
 * figures from the previous read rather than another walk of `/proc`.
 */
typedef struct {
   int job_collection_interval;  ///< max job data collection interval
   int prc_collection_interval;  ///< max process data collection interval
   int sys_collection_interval;  ///< max system data collection interval
} ps_config_t;

/* default collection intervals */
static ps_config_t ps_config = { 0, 0, 5 };

time_t last_time = 0;    ///< When /proc was last walked, for the collection intervals
lnk_link_t job_list;     ///< Head of the list of watched jobs
long pagesize;           ///< size of a page of memory (probably 8k)
int physical_memory;     ///< size of real mem in KB
char unixname[128];      ///< the name of the booted kernel

#if defined(LINUX)
int sup_grp_in_proc;     ///< Whether /proc lists supplementary groups; see sup_groups_in_proc()
#endif

/** @brief Advance a pointer by a byte count, whatever it points at
 *
 * The reply to psGetOneJob() is a job followed by a variable number of
 * processes in one block, so walking it means stepping by bytes rather than
 * by elements.
 *
 * @param type the pointer's target type
 * @param ptr the pointer, advanced in place
 * @param nbyte how far to advance it
 */
#define INCPTR(type, ptr, nbyte) ptr = (type *)((char *)ptr + nbyte)

/** @brief #INCPTR for a job pointer
 * @param ptr the pointer, advanced in place
 * @param nbyte how far to advance it
 */
#define INCJOBPTR(ptr, nbyte) INCPTR(struct psJob_s, ptr, nbyte)

/** @brief #INCPTR for a process pointer
 * @param ptr the pointer, advanced in place
 * @param nbyte how far to advance it
 */
#define INCPROCPTR(ptr, nbyte) INCPTR(struct psProc_s, ptr, nbyte)

#if defined(LINUX)
   /** @brief Whether this kernel lists a process's supplementary groups in /proc
    *
    * Determined once at startup. Without it the collector cannot attribute a
    * process to a job by its additional group id.
    *
    * @return true when /proc reports supplementary groups
    */
   int sup_groups_in_proc () {
      return(sup_grp_in_proc);
   }
#endif

#if defined(LINUX) || defined(SOLARIS) || defined(FREEBSD) || defined(DARWIN)

/** @brief Signal every process belonging to one additional group id
 *
 * This is how a job is killed as a whole: the shepherd gives every process of
 * the job the same additional group id, so signalling that group reaches the
 * children too, including the ones that tried to escape their process group.
 *
 * @param add_grp_id the job's additional group id
 * @param sig the signal to send
 * @param shepherd_trace called to record what was signalled; may be nullptr
 * @return nothing
 */
   void pdc_kill_addgrpid(gid_t add_grp_id, int sig,
                          tShepherd_trace shepherd_trace) {
#if defined(LINUX) || defined(SOLARIS)
      procfs_kill_addgrpid(add_grp_id, sig, shepherd_trace);
#elif defined(FREEBSD)
      kvm_t *kd;
      int i, nprocs;
      struct kinfo_proc *procs;
      char kerrbuf[_POSIX2_LINE_MAX];

      kd = kvm_openfiles(nullptr, nullptr, nullptr, O_RDONLY, kerrbuf);
      if (kd == nullptr) {
#if DEBUG
         fprintf(stderr, "kvm_openfiles: error %s\n", kerrbuf);
#endif
         return;
      }

      procs = kvm_getprocs(kd, KERN_PROC_ALL, 0, &nprocs);
      if (procs == nullptr) {
#if DEBUG
         fprintf(stderr, "kvm_getprocs: error %s\n", kvm_geterr(kd));
#endif
         kvm_close(kd);
         return;
      }
      for (; nprocs > 0; nprocs--, procs++) {
         for (i = 0; i < procs->ki_ngroups; i++) {
            if (procs->ki_groups[i] == add_grp_id) {
               // the message goes straight to the trace function, it was cut at 255 characters in a buffer before
               if (procs->ki_uid != 0 && procs->ki_ruid != 0 &&
                   procs->ki_svuid != 0 &&
                   procs->ki_rgid != 0 && procs->ki_svgid != 0) {
                  kill(procs->ki_pid, sig);
                  if (shepherd_trace) {
                     shepherd_trace(MSG_SGE_KILLINGPIDXY_PI, procs->ki_pid, add_grp_id);
                  }
               } else if (shepherd_trace) {
                  shepherd_trace(MSG_SGE_DONOTKILLROOTPROCESSXY_PI, procs->ki_pid, add_grp_id);
               }
            }
         }
      }
      kvm_close(kd);
#elif defined(DARWIN)
      int i, nprocs;
      int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0};
      size_t bufSize = 0;

      if (sysctl(mib, 4, nullptr, &bufSize, nullptr, 0) < 0) {
         return;
      }
      // owns the process table, malloc() aligns it for struct kinfo_proc
      std::unique_ptr<char, decltype(&std::free)> buffer{ocs::uti::c_alloc_uninit<char>(bufSize), &std::free};
      if (buffer == nullptr) {
         return;
      }
      if (sysctl(mib, 4, buffer.get(), &bufSize, nullptr, 0) < 0) {
         return;
      }
      auto *procs = reinterpret_cast<struct kinfo_proc *>(buffer.get());
      nprocs = bufSize / sizeof(struct kinfo_proc);

      for (; nprocs > 0; nprocs--, procs++) {
         for (i = 0; i < procs->kp_eproc.e_ucred.cr_ngroups; i++) {
            if (procs->kp_eproc.e_ucred.cr_groups[i] == add_grp_id) {
               // the message goes straight to the trace function, it was cut at 255 characters in a buffer before
               if (procs->kp_eproc.e_ucred.cr_uid != 0 && procs->kp_eproc.e_pcred.p_ruid != 0 &&
                   procs->kp_eproc.e_pcred.p_svuid != 0 &&
                   procs->kp_eproc.e_pcred.p_rgid != 0 && procs->kp_eproc.e_pcred.p_svgid != 0) {
                  kill(procs->kp_proc.p_pid, sig);
                  if (shepherd_trace) {
                     shepherd_trace(MSG_SGE_KILLINGPIDXY_PI, procs->kp_proc.p_pid, add_grp_id);
                  }
               } else if (shepherd_trace) {
                  shepherd_trace(MSG_SGE_DONOTKILLROOTPROCESSXY_PI, procs->kp_proc.p_pid, add_grp_id);
               }
            }
         }
      }
#endif
   }
#endif

/** @brief The list entry of a watched job
 * @param jid the job
 * @return its link, or nullptr when the job is not being watched
 */
lnk_link_t * find_job(JobID_t jid) {
   lnk_link_t *curr;

   for (curr=job_list.next; curr != &job_list; curr=curr->next) {
      if (jid == LNK_DATA(curr, job_elem_t, link)->job.jd_jid)
         return curr;
   }
   return nullptr;
}

static int
get_gmt() {
   struct timeval now;

#ifdef SOLARIS
   gettimeofday(&now, nullptr);
#else
   struct timezone tzp;
   gettimeofday(&now, &tzp);
#endif

   return now.tv_sec;
}

#ifdef PDC_STANDALONE
static psSys_t sysdata;
#endif

/** @brief Set how often each kind of data may be re-read
 *
 * @param jobi job data interval in seconds; -1 leaves it unchanged
 * @param prci process data interval in seconds; -1 leaves it unchanged
 * @param sysi system data interval in seconds; -1 leaves it unchanged
 */
void psSetCollectionIntervals(int jobi, int prci, int sysi) {
   if (jobi != -1)
      ps_config.job_collection_interval = jobi;

   if (prci != -1)
      ps_config.prc_collection_interval = prci;

   if (sysi != -1)
      ps_config.sys_collection_interval = sysi;
}

/**
 * @brief Unlink and destroy every process element of a job
 * @param job_elem the job whose process list is emptied
 */
static void
free_process_list(job_elem_t *job_elem) {
   lnk_link_t *currp;

   /* free process list */
   while((currp=job_elem->procs.next) != &job_elem->procs) {
      proc_elem_t *ptr;

      LNK_DELETE(currp);
      ptr = LNK_DATA(currp, proc_elem_t, link);
      ocs::uti::destroy(ptr);
   }
}

/**
 * @brief Destroy a job element together with its process elements
 *
 * The job element must already be unlinked from the job list.
 *
 * @param job_elem the job element, made by ocs::uti::create() in psWatchJob()
 */
static void
free_job(job_elem_t *job_elem) {
   free_process_list(job_elem);

   /* free job element */
   ocs::uti::destroy(job_elem);
}

/**
 * @brief Collect the processes of the tracked jobs from the operating system
 *
 * Runs at most once per job collection interval; earlier calls return at once. Adds new processes to
 * the process lists of the jobs, updates the usage of the known ones and drops jobs that ended.
 *
 * @return 0 on success or when the interval has not passed yet, -1 if the process table cannot be read
 */
static int psRetrieveOSJobData() {
   DENTER(TOP_LAYER);

   lnk_link_t *curr, *next;
   time_t time_stamp = get_gmt();
   static time_t next_time, pnext_time;

   if (time_stamp <= next_time) {
      DRETURN(0);
   }
   next_time = time_stamp + ps_config.job_collection_interval;

#if defined(LINUX) || defined(SOLARIS)
   bool enable_mem_details = mconf_get_enable_mem_details();
   {

      /* There is no way to retrieve a pid list containing all processes 
         of a session id. So we have to iterate through the whole process 
         table to decide whether a process is needed for a job or not. */
      pt_open();

      // pt_dispatch_proc_to_job will read data of a single process from /proc
      // it will return 0 if there are still processes to read
      // it will return 1 if there are no more processes to read
      // we want to read them all
      while (pt_dispatch_proc_to_job(&job_list, time_stamp, last_time, enable_mem_details) == 0) {
         ;
      }
      last_time = time_stamp;
      pt_close();
   }
#elif defined(FREEBSD)
   {
      kvm_t *kd;
      int i, nprocs;
      struct kinfo_proc *procs;
      char kerrbuf[_POSIX2_LINE_MAX];
      job_elem_t *job_elem;
      double old_time = 0.0;
      uint64 old_vmem = 0;

      kd = kvm_openfiles(nullptr, nullptr, nullptr, O_RDONLY, kerrbuf);
      if (kd == nullptr) {
         DPRINTF("kvm_openfiles: error %s\n", kerrbuf);
         DRETURN(-1);
      }

      procs = kvm_getprocs(kd, KERN_PROC_ALL, 0, &nprocs);
      if (procs == nullptr) {
         DPRINTF("kvm_getprocs: error %s\n", kvm_geterr(kd));
         kvm_close(kd);
         DRETURN(-1);
      }
      for (; nprocs > 0; nprocs--, procs++) {
         for (curr=job_list.next; curr != &job_list; curr=curr->next) {
            job_elem = LNK_DATA(curr, job_elem_t, link);

            for (i = 0; i < procs->ki_ngroups; i++) {
               if (job_elem->job.jd_jid == procs->ki_groups[i]) {
                  lnk_link_t  *curr2;
                  proc_elem_t *proc_elem;
                  int newprocess = 1;
                  
                  if (job_elem->job.jd_proccount != 0) {
                     for (curr2=job_elem->procs.next; curr2 != &job_elem->procs; curr2=curr2->next) {
                        proc_elem = LNK_DATA(curr2, proc_elem_t, link);

                        if (proc_elem->proc.pd_pid == procs->ki_pid) {
                           newprocess = 0;
                           break;
                        }
                     }
                  }
                  if (newprocess) {
                     proc_elem = ocs::uti::create<proc_elem_t>();

                     proc_elem->proc.pd_length = sizeof(psProc_t);
                     proc_elem->proc.pd_state  = 1; /* active */
                     proc_elem->proc.pd_pstart = procs->ki_start.tv_sec;

                     LNK_ADD(job_elem->procs.prev, &proc_elem->link);
                     job_elem->job.jd_proccount++;
                  } else {
                     /* save previous usage data - needed to build delta usage */
                     old_time = proc_elem->proc.pd_utime + proc_elem->proc.pd_stime;
                     old_vmem  = proc_elem->vmem;
                  }
                  proc_elem->proc.pd_tstamp = time_stamp;
                  proc_elem->proc.pd_pid    = procs->ki_pid;

                  proc_elem->proc.pd_utime  = procs->ki_rusage.ru_utime.tv_sec;
                  proc_elem->proc.pd_stime  = procs->ki_rusage.ru_stime.tv_sec;

                  proc_elem->proc.pd_uid    = procs->ki_uid;
                  proc_elem->proc.pd_gid    = procs->ki_rgid;
                  proc_elem->vmem           = procs->ki_size;
                  proc_elem->rss            = procs->ki_rssize;
                  proc_elem->mem = ((proc_elem->proc.pd_stime + proc_elem->proc.pd_utime) - old_time) *
                                    ((old_vmem + proc_elem->vmem)/2);
               }
            }
         }
      }
      kvm_close(kd);
   }
#elif defined(DARWIN)
   {
      int i, nprocs;
      job_elem_t *job_elem;
      double old_time = 0.0;
      uint64 old_vmem = 0;
      int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
      size_t bufSize = 0;

      if (sysctl(mib, 4, nullptr, &bufSize, nullptr, 0) < 0) {
         DPRINTF("sysctl() failed(1)\n");
         DRETURN(-1);
      }
      // owns the process table, malloc() aligns it for struct kinfo_proc
      std::unique_ptr<char, decltype(&std::free)> buffer{ocs::uti::c_alloc_uninit<char>(bufSize), &std::free};
      if (buffer == nullptr) {
         DPRINTF("malloc() failed\n");
         DRETURN(-1);
      }
      if (sysctl(mib, 4, buffer.get(), &bufSize, nullptr, 0) < 0) {
         DPRINTF("sysctl() failed(2)\n");
         DRETURN(-1);
      }
      auto *procs = reinterpret_cast<struct kinfo_proc *>(buffer.get());
      nprocs = bufSize/sizeof(struct kinfo_proc);
      
      for (; nprocs > 0; nprocs--, procs++) {
         for (curr=job_list.next; curr != &job_list; curr=curr->next) {
            job_elem = LNK_DATA(curr, job_elem_t, link);

            for (i = 0; i < procs->kp_eproc.e_ucred.cr_ngroups; i++) {
               if (job_elem->job.jd_jid == procs->kp_eproc.e_ucred.cr_groups[i]) {
                  lnk_link_t  *curr2;
                  proc_elem_t *proc_elem;
                  int newprocess = 1;
                  
                  if (job_elem->job.jd_proccount != 0) {
                     for (curr2=job_elem->procs.next; curr2 != &job_elem->procs; curr2=curr2->next) {
                        proc_elem = LNK_DATA(curr2, proc_elem_t, link);

                        if (proc_elem->proc.pd_pid == procs->kp_proc.p_pid) {
                           newprocess = 0;
                           break;
                        }
                     }
                  }
                  if (newprocess) {
                     proc_elem = ocs::uti::create<proc_elem_t>();

                     proc_elem->proc.pd_length = sizeof(psProc_t);
                     proc_elem->proc.pd_state  = 1; /* active */
                     proc_elem->proc.pd_pstart = procs->kp_proc.p_starttime.tv_sec;

                     LNK_ADD(job_elem->procs.prev, &proc_elem->link);
                     job_elem->job.jd_proccount++;
                  } else {
                     /* save previous usage data - needed to build delta usage */
                     old_time = proc_elem->proc.pd_utime + proc_elem->proc.pd_stime;
                     old_vmem  = proc_elem->vmem;
                  }
                  proc_elem->proc.pd_tstamp = time_stamp;
                  proc_elem->proc.pd_pid    = procs->kp_proc.p_pid;
                  DPRINTF("pid: %d\n", proc_elem->proc.pd_pid);

                  {
                     struct task_basic_info t_info;
                     struct task_thread_times_info t_times_info;
                     mach_port_t task;
                     unsigned int info_count = TASK_BASIC_INFO_COUNT;

                     if (task_for_pid(mach_task_self(), proc_elem->proc.pd_pid, &task) != KERN_SUCCESS) {
                        DPRINTF("task_for_pid() error");
                     } else {
                        if (task_info(task, TASK_BASIC_INFO, (task_info_t)&t_info, &info_count) != KERN_SUCCESS) {
                           DPRINTF("task_info() error");
                        } else {
                           proc_elem->vmem           = t_info.virtual_size/1024;
                           DPRINTF("vmem: %d\n", proc_elem->vmem);
                           proc_elem->rss            = t_info.resident_size/1024;
                           DPRINTF("rss: %d\n", proc_elem->rss);
                        }

                        info_count = TASK_THREAD_TIMES_INFO_COUNT;
                        if (task_info(task, TASK_THREAD_TIMES_INFO, (task_info_t)&t_times_info, &info_count) != KERN_SUCCESS) {
                           DPRINTF("task_info() error\n");
                        } else {
                           proc_elem->proc.pd_utime  = t_times_info.user_time.seconds;
                           DPRINTF("user_time: %d\n", proc_elem->proc.pd_utime);
                           proc_elem->proc.pd_stime  = t_times_info.system_time.seconds;
                           DPRINTF("system_time: %d\n", proc_elem->proc.pd_stime);
                        }
                     }
                  }

                  proc_elem->proc.pd_uid    = procs->kp_eproc.e_ucred.cr_uid;
                  DPRINTF("uid: %d\n", proc_elem->proc.pd_uid);
                  proc_elem->proc.pd_gid    = procs->kp_eproc.e_pcred.p_rgid;
                  DPRINTF("gid: %d\n", proc_elem->proc.pd_gid);
                  proc_elem->mem = ((proc_elem->proc.pd_stime + proc_elem->proc.pd_utime) - old_time) *
                                         ((old_vmem + proc_elem->vmem)/2);
                  DPRINTF("mem %d\n", proc_elem->mem);
               }
            }
         }
      }
   }
#endif

   for (curr=job_list.next; curr != &job_list; curr=next) {
      psJob_t *job;
      job_elem_t *job_elem;

      next = curr->next;
      job_elem = LNK_DATA(curr, job_elem_t, link);
      job = &job_elem->job;

      // if job has not been watched within 30 seconds of being pre-added to job list, delete it
      if (job_elem->precreated) {

         if ((job_elem->precreated + 30) < time_stamp) {

#           if DEBUG

               fprintf(df, "%d deleting precreated "F64"\n", time_stamp,
                       job->jd_jid);
               fflush(df);

#           endif

            /* remove from list */
            LNK_DELETE(curr);
            free_job(job_elem);
         }

         continue;  /* skip precreated jobs */
      }

#if defined(FREEBSD) || defined(LINUX) || defined(SOLARIS) || defined(DARWIN)
      {
         //int proccount;
         lnk_link_t *currp, *nextp;

         /* sum up usage of each process for this job */
         //proccount = job->jd_proccount;
         job->jd_utime_a = job->jd_stime_a = 0;
         job->jd_vmem = 0;
         job->jd_rss = 0;
         job->jd_pss = 0;
         job->jd_pmem = 0;
         job->jd_smem = 0;

         for (currp=job_elem->procs.next; currp != &job_elem->procs; currp=nextp) {

            proc_elem_t *proc_elem = LNK_DATA(currp, proc_elem_t, link);
            psProc_t *proc = &proc_elem->proc;

            nextp = currp->next; /* in case currp is deleted */

            if (time_stamp == proc->pd_tstamp) { 
               // maybe still living
               // in hybrid mode, we are not interested in cpu and rss / maxrss
               if (ocs::common::use_pdc_for_usage_collection(job_elem->usage_collection)) {
                  job->jd_utime_a += proc->pd_utime;
                  job->jd_stime_a += proc->pd_stime;
                  job->jd_rss += proc_elem->rss;
               }
               job->jd_vmem += proc_elem->vmem;
               job->jd_mem += (proc_elem->mem/1024.0);
#if defined(LINUX)
               job->jd_chars += proc_elem->delta_chars;
               job->jd_ioops += proc_elem->delta_ioops;
               job->jd_iow += proc_elem->delta_iow;
               if (enable_mem_details) {
                  job->jd_pss += proc_elem->pss;
                  job->jd_pmem += proc_elem->pmem;
                  job->jd_smem += proc_elem->smem;
               }
#endif
            } else { 
               // most likely exited
               // we do not sum up memory usage (@todo should we?)
               if (ocs::common::use_pdc_for_usage_collection(job_elem->usage_collection)) {
                  job->jd_utime_c += proc->pd_utime;
                  job->jd_stime_c += proc->pd_stime;
               }
               job->jd_proccount--;
              
               /* remove process entry from list */
               LNK_DELETE(currp);
               ocs::uti::destroy(proc_elem);
            }
         }
         /* estimate high water memory mark */
         if (job->jd_vmem > job->jd_himem) {
            job->jd_himem = job->jd_vmem;
         }
         if (ocs::common::use_pdc_for_usage_collection(job_elem->usage_collection)) {
            if (job->jd_rss > job->jd_maxrss) {
               job->jd_maxrss = job->jd_rss;
            }
         }
#if defined(LINUX)
         if (enable_mem_details) {
            // update maxpss
            if (job->jd_pss > job->jd_maxpss) {
               job->jd_maxpss = job->jd_pss;
            }
         }
#endif
      } 

#endif
   }

   if (time_stamp > pnext_time)
      pnext_time = time_stamp + ps_config.prc_collection_interval;

   DRETURN(0);
}

static time_t start_time;

/** @brief Start the collector
 *
 * Idempotent - the execution daemon calls it from more than one place.
 *
 * @return 0; the signature returns int for symmetry with the rest of the API
 */
int psStartCollector() {
   static int initialized = 0;
#ifdef PDC_STANDALONE
   int ncpus = 0;
#endif   

   if (initialized)
      return 0;

   initialized = 1;

#if defined(LINUX)
   /* 
    * supplementary groups in proc filesystem? 
    */
   sup_grp_in_proc = groups_in_proc();
#endif

   LNK_INIT(&job_list);
   start_time = get_gmt();


#ifdef PDC_STANDALONE
   /* Length of struct (set@run-time) */
   sysdata.sys_length = sizeof(sysdata);
#endif

   /* page size */
   pagesize = sysconf(_SC_PAGESIZE);

   /* retrieve static parameters */
#if defined(LINUX) || defined(SOLARIS) || defined(DARWIN) || defined(FREEBSD) || defined(NETBSD)
#ifdef PDC_STANDALONE
   ncpus = sge_nprocs();
#endif   
#endif
#ifdef PDC_STANDALONE
   sysdata.sys_ncpus = ncpus;
#endif   
   return 0;
}


/** @brief Stop the collector
 *
 * Nothing to do: the collector holds no thread and no descriptor of its own,
 * only the job list, which the daemon keeps until it exits.
 *
 * @return 0
 */
int psStopCollector() {
   return 0;
}


/** @brief Start accounting for a job
 *
 * A job may already be in the list: the collector creates an entry as soon as
 * it sees a process carrying that id, which can happen before the daemon gets
 * round to asking for it. Such an entry is marked `precreated` and is hidden
 * from callers until this function clears the mark.
 *
 * @param JobID the job; 0 is ignored
 * @param usage_collection how much detail to collect for it
 * @return 0
 */
int psWatchJob(JobID_t JobID, usage_collection_t usage_collection) {
   if (JobID != 0) {
      lnk_link_t *curr;

#  if DEBUG

      if (df == nullptr)
         df = fopen("/tmp/pacct.out", "w");
      fprintf(df, "%d watching "F64"\n", get_gmt(), JobID);
      fflush(df);

#  endif

      /* if job to watch is not already in the list then add it */
      curr = find_job(JobID);
      if (curr != nullptr) {
         LNK_DATA(curr, job_elem_t, link)->precreated = 0;
      } else {
         // value-initialized, released by free_job()
         job_elem_t *job_elem = ocs::uti::create<job_elem_t>();
         job_elem->starttime = get_gmt();
         job_elem->job.jd_jid = JobID;
         job_elem->usage_collection = usage_collection;
         job_elem->job.jd_length = sizeof(psJob_t);
         LNK_INIT(&job_elem->procs);
         LNK_INIT(&job_elem->arses);
         /* add to job list */
         LNK_ADD(job_list.prev, &job_elem->link);
      }
   }

   return 0;
}


/** @brief Stop accounting for a job and release what was collected for it
 * @param JobID the job; 0 is ignored
 * @return 0
 */
int psIgnoreJob(JobID_t JobID) {
   if (JobID != 0) {
      lnk_link_t *curr;

      /* if job is in the list, remove it */

      if ((curr = find_job(JobID))) {
         LNK_DELETE(curr);
         free_job(LNK_DATA(curr, job_elem_t, link));
      }
   }

   return 0;
}

/** @brief The current usage of one job, with its processes
 *
 * Re-reads `/proc` first, so the answer is current rather than as of the last
 * interval. Precreated entries are skipped - a job the caller never asked to
 * watch is not reported.
 *
 * @param JobID the job
 * @return a block holding the job followed by its processes; empty when the job is not being watched
 */
std::vector<char> psGetOneJob(JobID_t JobID) {
   psJob_t *job;
   lnk_link_t *curr;
   job_elem_t *job_elem = nullptr;
   int found = 0;
   struct rjob_s {
      psJob_t job;
      psProc_t proc[1];
   };
   std::vector<char> ret;

   /* retrieve job data */
   psRetrieveOSJobData();

   /* see if job is in list */

   for (curr=job_list.next; curr != &job_list; curr=curr->next) {
      job_elem = LNK_DATA(curr, job_elem_t, link);
      if (job_elem->precreated) continue; /* skip precreated jobs */
      if (job_elem->job.jd_jid == JobID) {
         found = 1;
         break;
      }
   }

   if (found) {
      job = &job_elem->job;
      const unsigned long rsize = sizeof(psJob_t) + job->jd_proccount * sizeof(psProc_t);
      // operator new aligns like malloc(), the block can be read as rjob_s
      ret.resize(rsize);
      auto *rjob = reinterpret_cast<struct rjob_s *>(ret.data());
      memcpy(&rjob->job, job, sizeof(psJob_t));
      {
         lnk_link_t *currp;
         int nprocs = 0;

         for (currp=job_elem->procs.next; currp != &job_elem->procs;
                  currp=currp->next) {
            psProc_t *proc = &(LNK_DATA(currp, proc_elem_t, link)->proc);
            memcpy(&rjob->proc[nprocs++], proc, sizeof(psProc_t));
         }
      }
   }

   return ret;
}


/** @brief The current usage of every watched job
 *
 * Re-reads `/proc` first, like psGetOneJob().
 *
 * @return a block holding the job count (uint64) followed by the jobs, each followed by its processes;
 *         never empty
 */
std::vector<char> psGetAllJobs() {
   psJob_t *jobs;
   lnk_link_t *curr;
   size_t rsize;
   uint64 jobcount = 0;

   /* retrieve job data */
   psRetrieveOSJobData();

   /* calculate size of return data */
   rsize = sizeof(uint64);

   for (curr=job_list.next; curr != &job_list; curr=curr->next) {
      job_elem_t *job_elem = LNK_DATA(curr, job_elem_t, link);
      psJob_t *job = &job_elem->job;
      if (job_elem->precreated) continue; /* skip precreated jobs */
      rsize += (sizeof(psJob_t) + (job->jd_proccount*sizeof(psProc_t)));
      jobcount++;
   }

   /* allocate space for return data, operator new aligns like malloc() */
   std::vector<char> ret(rsize);

   /* fill in return data */
   jobs = reinterpret_cast<psJob_t *>(ret.data());
   *(uint64 *)jobs = jobcount;

   INCJOBPTR(jobs, sizeof(uint64));

   /* copy the job data */
   for (curr=job_list.next; curr != &job_list; curr=curr->next) {
      job_elem_t *job_elem = LNK_DATA(curr, job_elem_t, link);
      psJob_t *job = &job_elem->job;
      psProc_t *procs;

      if (job_elem->precreated) continue; /* skip precreated jobs */
      memcpy(jobs, job, sizeof(psJob_t));
      INCJOBPTR(jobs, sizeof(psJob_t));

      /* copy the process data */
      procs = (psProc_t *)jobs;
      {
         lnk_link_t *currp;
         for (currp=job_elem->procs.next; currp != &job_elem->procs; currp=currp->next) {
            psProc_t *proc = &(LNK_DATA(currp, proc_elem_t, link)->proc);
            memcpy(procs, proc, sizeof(psProc_t));
            INCPROCPTR(procs, sizeof(psProc_t));
         }
      }
      jobs = (psJob_t *)procs;

   }

   return ret;
}

/** @brief Check the collector's internal state
 *
 * A stub: it has always returned success. Kept because it is part of the
 * collector's published interface.
 *
 * @return 0
 */
int psVerify() {
   return 0;
}

#ifdef PDC_STANDALONE

#define INTOMEGS(x) (((double)x)/(1024*1024))


void usage() {
   fprintf(stderr, "\n%s\n\n", MSG_SGE_USAGE);
   fprintf(stderr, "\t-s\t%s\n",  MSG_SGE_s_OPT_USAGE);
   fprintf(stderr, "\t-n\t%s\n",  MSG_SGE_n_OPT_USAGE);
   fprintf(stderr, "\t-p\t%s\n",  MSG_SGE_p_OPT_USAGE);
   fprintf(stderr, "\t-i\t%s\n",  MSG_SGE_i_OPT_USAGE);
   fprintf(stderr, "\t-g\t%s\n",  MSG_SGE_g_OPT_USAGE);
   fprintf(stderr, "\t-j\t%s\n",  MSG_SGE_j_OPT_USAGE);
   fprintf(stderr, "\t-J\t%s\n",  MSG_SGE_J_OPT_USAGE);
   fprintf(stderr, "\t-k\t%s\n",  MSG_SGE_k_OPT_USAGE);
   fprintf(stderr, "\t-K\t%s\n",  MSG_SGE_K_OPT_USAGE);
   fprintf(stderr, "\t-P\t%s\n",  MSG_SGE_P_OPT_USAGE);
   fprintf(stderr, "\t-S\t%s\n",  MSG_SGE_S_OPT_USAGE);
}


static void
print_job_data(psJob_t *job) {
   printf("%s\n", MSG_SGE_JOBDATA );
   printf("jd_jid="OSJOBID_FMT"\n", job->jd_jid);
   printf("jd_length=%d\n", job->jd_length);
   printf("jd_uid=" uid_t_fmt "\n", job->jd_uid);
   printf("jd_gid=" uid_t_fmt "\n", job->jd_gid);
   printf("jd_tstamp=%s\n", ctime(&job->jd_tstamp));
   printf("jd_proccount=%d\n", (int)job->jd_proccount);
   printf("jd_refcnt=%d\n", (int)job->jd_refcnt);
   printf("jd_utime_a=%8.3f\n", job->jd_utime_a);
   printf("jd_stime_a=%8.3f\n", job->jd_stime_a);
   printf("jd_utime_c=%8.3f\n", job->jd_utime_c);
   printf("jd_stime_c=%8.3f\n", job->jd_stime_c);
   printf("jd_mem=%lu\n", job->jd_mem);
   printf("jd_chars=%8.3fM\n", INTOMEGS(job->jd_chars));
   printf("jd_vmem=%8.3fM\n", INTOMEGS(job->jd_vmem));
   printf("jd_rss=%8.3fM\n", INTOMEGS(job->jd_rss));
   printf("jd_himem=%8.3fM\n", INTOMEGS(job->jd_himem));
   printf("jd_pss=%8.3fM\n", INTOMEGS(job->jd_pss));
   printf("jd_pmem=%8.3fM\n", INTOMEGS(job->jd_pmem));
   printf("jd_smem=%8.3fM\n", INTOMEGS(job->jd_smem));
}
static void
print_process_data(psProc_t *proc) {
   printf("\t******* Process Data *******\n");
   printf("\tpd_pid=" pid_t_fmt "\n", proc->pd_pid);
   printf("\tpd_length=%d\n", (int)proc->pd_length);
   printf("\tpd_tstamp=%s\n", ctime(&proc->pd_tstamp));
   printf("\tpd_uid=" uid_t_fmt "\n", proc->pd_uid);
   printf("\tpd_gid=" uid_t_fmt "\n", proc->pd_gid);
   printf("\tpd_state=%d\n", (int)proc->pd_state);
   printf("\tpd_pstart=%8.3f\n", proc->pd_pstart);
   printf("\tpd_utime=%8.3f\n", proc->pd_utime);
   printf("\tpd_stime=%8.3f\n", proc->pd_stime);
}

/**
 * @brief Entry point of the standalone data collector (PDC_STANDALONE), prints the job and process data or writes
 *        it in the sgeview export format
 * @param argc argument count
 * @param argv argument vector, see the usage text
 * @return exit status of the program
 */
int main(int argc, char **argv) {
   char sgeview_bar_title[256] = "";  
   char sgeview_window_title[256] = ""; 
   int arg;
   JobID_t osjobid;
   extern int optind;
   extern char *optarg;
   int verbose = 1;
   int showproc = 0;
   int interval = 2;
   int system = 0;
   int use_getonejob = 0;
   int sgeview = 0;
   int killjob = 0;
   int forcekill = 0;
   int signo = 15;
   int c;
   int sysi=-1, jobi=-1, prci=-1;
   int numjobs = 0;
   double *curr_cpu=nullptr, *prev_cpu=nullptr, *diff_cpu=nullptr;
   int jobid_count = 0;
   char *jobids[256];
   int stop = 1;
/* snprintf(sgeview_bar_title, sizeof(sgeview_bar_title), "%-.250s", MSG_SGE_CPUUSAGE);
   snprintf(sgeview_window_title, sizeof(sgeview_window_title), "%-.100s %-.150s",
            ocs_feature_product_name(FS_SHORT).c_str(), MSG_SGE_SGEJOBUSAGECOMPARSION);
*/

#ifdef __SGE_COMPILE_WITH_GETTEXT__ 
   /* init language output for gettext() , it will use the right language */

   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */
   
   psStartCollector();

#if defined (LINUX)
   gen_procList();
#endif
   if (argc < 2) {
      usage();
      exit(1);
   }

   while ((c = getopt(argc, argv, "g1snpi:S:J:P:j:k:K:")) != -1)
      switch(c) {
         case 'g':
            sgeview = 1;
            break;
         case 'j':
            jobids[jobid_count++] = optarg;
            break;
         case 'K':
            forcekill = 1;
            /* no break here, fall into 'k' case */
         case 'k':
	    killjob = 1;
            // the numbers of the options are parsed strictly since CS-3423, "5x" is no signal and no interval
            if (!ocs::uti::parse_number(optarg, signo)) {
               fprintf(stderr, MSG_SGE_XISNOTAVALIDSIGNALNUMBER_S , optarg);
               fprintf(stderr, "\n");
               usage();
               exit(6);
            }
            break;
         case '1':
            use_getonejob = 1;
            break;
         case 's':
            system = 1;
            break;
         case 'n':
            verbose = 0;
            break;
	 case 'p':
	    showproc = 1;
	    break;
	 case 'S':
            if (!ocs::uti::parse_number(optarg, sysi)) {
               fprintf(stderr, MSG_SGE_XISNOTAVALIDINTERVAL_S, optarg);
               fprintf(stderr, "\n");
               usage();
               exit(4);
            }
	    break;
	 case 'P':
            if (!ocs::uti::parse_number(optarg, prci)) {
               fprintf(stderr, MSG_SGE_XISNOTAVALIDINTERVAL_S, optarg);
               fprintf(stderr, "\n");
               usage();
               exit(5);
            }
	    break;
	 case 'J':
            if (!ocs::uti::parse_number(optarg, jobi)) {
               fprintf(stderr, MSG_SGE_XISNOTAVALIDINTERVAL_S, optarg);
               fprintf(stderr, "\n");
               usage();
               exit(6);
            }
	    break;
	 case 'i':
            if (!ocs::uti::parse_number(optarg, interval)) {
               fprintf(stderr, MSG_SGE_XISNOTAVALIDINTERVAL_S, optarg);
               fprintf(stderr, "\n");
               usage();
               exit(3);
            }
	    break;
	 case '?':
	 default:
	    usage();
	    exit(2);
      }

   for (arg=optind; arg<argc; arg++) {
      if (!ocs::uti::parse_number(argv[arg], osjobid)) {
	      fprintf(stderr, MSG_SGE_XISNOTAVALIDJOBID_S , argv[arg]);
         fprintf(stderr, "\n");
	      exit(2);
      }
      psWatchJob(osjobid);
      numjobs++;
   }

   psSetCollectionIntervals(jobi, prci, sysi);

   if (sgeview) {
      int i;
      int base_interval = 2; /* in tenths of a second */
      int sample_rate = 1;
      int num_samples = 1000;
      int use_winsize = 0;

      curr_cpu = ocs::uti::c_alloc<double>(numjobs);
      prev_cpu = ocs::uti::c_alloc<double>(numjobs);
      diff_cpu = ocs::uti::c_alloc<double>(numjobs);

      printf("%s\n", MSG_SGE_GROSVIEWEXPORTFILE );
      printf("=14 3\n");  /* arbsize */
      printf("=14 2 1\n");
      if (use_winsize)
         printf("=14 6 800 100\n"); /* winsize(x,y) */
      printf("=14 9 %d\n", base_interval);
      printf("=14 7 46\n");
      printf("=14 8 0\n");
      printf("=11 0  0x20000 0x4 0x%x 0x%x 0.000 1.000 0x%x 0 0 0 0 0 0x%x "
             "0 0 0x2e 0 0 0x1 0x7 0x4 0x%x 0x%x 0 0 0 0x4 0x1 0x6 "
             "0x%x 0x5 0x2e\n", sample_rate, sample_rate, numjobs+1,
             num_samples, sample_rate, sample_rate, numjobs+1);
      printf("h%s \n", sgeview_bar_title);
      for (i=0; i<numjobs; i++)
         if (jobid_count > i)
	    printf("ljob %s \n", jobids[i]);
         else
	    printf("ljob %d \n", i+1);
      printf("l \n");
      printf("=8\n");
      printf("%s\n", sgeview_window_title);
      fflush(stdout);

   }

   while(stop == 1) {
      psJob_t *jobs, *ojob;
      psProc_t *procs;
      psStat_t *stat = nullptr;
      psSys_t *sys = nullptr;
      int jobcount, proccount, i, j, activeprocs;

      activeprocs = 0;
      jobcount = 0;
      ojob = nullptr;
      stat = nullptr;
      sys = nullptr;

      if (!sgeview && system) {
      std::vector<char> all_jobs = psGetAllJobs();
      ojob = jobs = reinterpret_cast<psJob_t *>(all_jobs.data());
      if (jobs) {
         jobcount = *(uint64 *)jobs;
         INCJOBPTR(jobs, sizeof(uint64));
         for (i=0; i<jobcount; i++) {

            if (sgeview) {
               prev_cpu[i] = curr_cpu[i];
               curr_cpu[i] = jobs->jd_utime_a + jobs->jd_stime_a +
                             jobs->jd_utime_c + jobs->jd_stime_c;
            } else if (use_getonejob) {
               psJob_t *jp;
               psProc_t *pp;
               std::vector<char> one_job = psGetOneJob(jobs->jd_jid);
               if ((jp = one_job.empty() ? nullptr : reinterpret_cast<psJob_t *>(one_job.data()))) {
                  if (verbose && !killjob)
                     print_job_data(jp);
                  proccount = jp->jd_proccount;
                  INCJOBPTR(jp, jp->jd_length);
                  pp = (psProc_t *)jp;
                  for (j=0; j<proccount; j++) {
                     if (verbose && showproc)
                        print_process_data(pp);
                     INCPROCPTR(pp, pp->pd_length);
                  }
               } 

            } else if (verbose && !killjob)
               print_job_data(jobs);

            proccount = jobs->jd_proccount;
            activeprocs += proccount;
            INCJOBPTR(jobs, jobs->jd_length);
            procs = (psProc_t *)jobs;

            for (j=0; j<proccount; j++) {
               if (killjob) {
                  if (getuid() == SGE_SUPERUSER_UID ||
                      getuid() == procs->pd_uid) {
                     if (kill(procs->pd_pid, signo)<0) {
                        char buf[128];
                        snprintf(buf, sizeof(buf), "kill(" pid_t_fmt ", %d)", procs->pd_pid, signo);
                        perror(buf);
                     } else if (verbose)
                        printf("kill(" pid_t_fmt ", %d) issued\n", procs->pd_pid, signo);
                  } else {
                     fprintf(stderr, "kill: " pid_t_fmt ": %s\n",
                             procs->pd_pid, MSG_SGE_PERMISSIONDENIED);
                  }
               }
               if (verbose && showproc && !use_getonejob)
                  print_process_data(procs);
               INCPROCPTR(procs, procs->pd_length);
            }

            jobs = (psJob_t *)procs;
         }

      } else if (verbose)
         printf("%s\n", MSG_SGE_NOJOBS );

      if (sgeview && jobcount>0) {
         int i;
         double cpu_pct, total_cpu = 0, total_cpu_pct = 0;

         for(i=0; i<jobcount; i++) {
            diff_cpu[i] = curr_cpu[i] - prev_cpu[i];
            total_cpu += diff_cpu[i];
         }

         printf("=3 0 ");
         for(i=0; i<jobcount; i++) {
            cpu_pct = 0;
            if (total_cpu > 0)
               cpu_pct = diff_cpu[i] / total_cpu;
            total_cpu_pct += cpu_pct;
            printf("%8.5f ", cpu_pct);
         }
         printf("%8.5f ", 1.0 - total_cpu_pct);
         printf("\n=15\n");
         fflush(stdout);
      }

      if (stat) {
         ocs::uti::c_free(stat);
      }
      if (sys) {
         ocs::uti::c_free(sys);
      }
      if (killjob && (!forcekill || activeprocs == 0))
         break;

      sleep(interval);
   }
#if defined(LINUX)
   free_procList();
#endif
   return 0;
}

#endif

#endif /* !defined(COMPILE_DC) */
