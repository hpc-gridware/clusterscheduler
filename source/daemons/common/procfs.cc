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
 *  Portions of this code are Copyright 2011 Univa Inc.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#if !defined(COMPILE_DC)

int verydummyprocfs;

#else

#include <cstdio>
#include <fcntl.h>
#include <ctime>
#include <cerrno>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/signal.h>

#include <sys/syscall.h>

#include <unistd.h>
#include <sys/times.h>
#include <sys/wait.h>
#if defined(FREEBSD) || defined(DARWIN)
#include <sys/time.h>
#endif
#include <sys/resource.h>
#include <dirent.h>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <algorithm>
#include <vector>

#if defined(SOLARIS)
#  include <sys/procfs.h>   
#endif

#if defined(LINUX)
#include <sys/param.h>          /* for HZ (jiffies -> seconds ) */
#include "sgeobj/sge_proc.h"
#endif

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_unistd.h"

#include "cull/cull.h"

#include "basis_types.h"
#include "sgedefs.h"
#include "exec_ifm.h"
#include "pdc.h"
#include "msg_execd.h"

#if !defined(CRAY)
#include "procfs.h"
#include "ocs_procfs_smaps.h"
#endif

#if defined(LINUX) || defined(SOLARIS)
#   define PROC_DIR "/proc"
#endif

#if defined(LINUX)

#define BIGLINE 1024

#endif


/*-----------------------------------------------------------------------*/
#if defined(LINUX) || defined(SOLARIS)

static DIR *cwd;
static struct dirent *dent;

#if defined(LINUX)

/** @brief The label of the line of /proc/<pid>/status that lists the supplementary groups */
static constexpr char GROUPS_LABEL[] = "Groups:";

/**
 * @brief Tell whether /proc/<pid>/status lists the supplementary groups of a process
 *
 * @return 1 if /proc/self/status has a "Groups:" line, 0 otherwise
 */
int groups_in_proc() {
   DENTER(TOP_LAYER);

   FILE *f = fopen(PROC_DIR "/self/status", "r");
   if (f == nullptr) {
      DRETURN(0);
   }
   std::vector<gid_t> groups;
   const bool found = pt_read_status_groups(f, groups);
   fclose(f);

   DRETURN(found ? 1 : 0);
}

/**
 * @brief Parse the group IDs of the "Groups:" line of /proc/<pid>/status
 *
 * @param values the part of the line after the label: decimal group IDs, separated by blanks
 * @param[out] groups receives the group IDs, it is cleared first
 * @return true if all values are group IDs, false if one is not; @p groups then holds the
 *         IDs before it
 */
bool pt_parse_groups(const char *values, std::vector<gid_t> &groups) {
   DENTER(TOP_LAYER);

   groups.clear();
   const char *pos = values;
   while (true) {
      while (*pos == ' ' || *pos == '\t' || *pos == '\n') {
         pos++;
      }
      if (*pos == '\0') {
         break;
      }
      if (*pos < '0' || *pos > '9') {
         DRETURN(false);
      }
      char *end = nullptr;
      errno = 0;
      const unsigned long value = strtoul(pos, &end, 10);
      if (errno != 0 || value > static_cast<unsigned long>(static_cast<gid_t>(-1)) ||
          (*end != '\0' && *end != ' ' && *end != '\t' && *end != '\n')) {
         DRETURN(false);
      }
      groups.push_back(static_cast<gid_t>(value));
      pos = end;
   }

   DRETURN(true);
}

/**
 * @brief Read the supplementary groups of a process from its /proc/<pid>/status
 *
 * Reads each line completely, whatever its length (CS-3204): with many supplementary groups the
 * "Groups:" line is longer than any fixed size buffer.
 *
 * @param f the opened /proc/<pid>/status
 * @param[out] groups receives the group IDs, it is cleared first
 * @return true if the file has a "Groups:" line and all its values are group IDs
 */
bool pt_read_status_groups(FILE *f, std::vector<gid_t> &groups) {
   DENTER(TOP_LAYER);

   groups.clear();
   bool found = false;
   char *line = nullptr;
   size_t size = 0;
   while (getline(&line, &size, f) != -1) {
      if (strncmp(line, GROUPS_LABEL, sizeof(GROUPS_LABEL) - 1) == 0) {
         found = pt_parse_groups(line + sizeof(GROUPS_LABEL) - 1, groups);
         break;
      }
   }
   free(line);

   DRETURN(found);
}

#endif


/* search in job list for the pid
   return the proc element */
static lnk_link_t *find_pid_in_jobs(pid_t pid, lnk_link_t *job_list)
{
   lnk_link_t *job, *proc = nullptr;
   proc_elem_t *proc_elem = nullptr;
   job_elem_t *job_elem = nullptr;

   /*
    * try to find a matching job
    */
   for (job=job_list->next; job != job_list; job=job->next) {

      job_elem = LNK_DATA(job, job_elem_t, link);

      /*
       * try to find process in this jobs' proc list
       */

      for (proc=job_elem->procs.next; proc != &job_elem->procs;
               proc=proc->next) {

         proc_elem = LNK_DATA(proc, proc_elem_t, link);
         if (proc_elem->proc.pd_pid == pid)
            break; /* found it */
      }

      if (proc == &job_elem->procs) {
         /* end of procs list - no process found - try next job */
         proc = nullptr;
      } else
         /* found a process */
         break;
   }

   return proc;
}


static void touch_time_stamp(const char *d_name, int time_stamp, lnk_link_t *job_list)
{
   pid_t pid;
   proc_elem_t *proc_elem;
   lnk_link_t *proc;

   DENTER(TOP_LAYER);

   sscanf(d_name, pid_t_fmt, &pid);
   if ((proc = find_pid_in_jobs(pid, job_list))) {
      proc_elem = LNK_DATA(proc, proc_elem_t, link);
      proc_elem->proc.pd_tstamp = time_stamp;
#ifdef MONITOR_PDC
      INFO("found job to process %s: set time stamp\n", d_name);
#endif
   }
#ifdef MONITOR_PDC
   else
      INFO("found no job to process %s\n", d_name);
#endif

   DRETURN_VOID;
}

/**
 * @brief Send a signal to all processes of a job, found by the job's additional group ID
 *
 * Processes of root (real and effective user and group ID 0) are not signalled.
 *
 * @param add_grp_id the additional group ID of the job
 * @param sig the signal to send
 * @param shepherd_trace the function to trace with, may be nullptr
 */
void procfs_kill_addgrpid(gid_t add_grp_id, int sig, tShepherd_trace shepherd_trace) {
   DENTER(TOP_LAYER);

   /* quick return in case of invalid add. group id */
   if (add_grp_id == 0) {
      DRETURN_VOID;
   }

#if defined(SOLARIS)
   const long max_groups = sge_sysconf(SGE_SYSCONF_NGROUPS_MAX);
   if (max_groups <= 0) {
      if (shepherd_trace) {
         shepherd_trace("%s", MSG_SGE_NGROUPS_MAXOSRECONFIGURATIONNECESSARY);
      }
      DRETURN_VOID;
   }
   gid_t *list = (gid_t*) sge_malloc(max_groups*sizeof(gid_t));
   if (list == nullptr) {
      if (shepherd_trace) {
         shepherd_trace("%s", MSG_SGE_PROCFSKILLADDGRPIDMALLOCFAILED);
      }
      DRETURN_VOID;
   }
#elif defined(LINUX)
   std::vector<gid_t> list;
#endif

   pt_open();

   /* find next valid entry in procfs  */
   while ((dent = readdir(cwd))) {
#ifndef LINUX
      if (!dent->d_name)
         continue;
#endif
      if (!dent->d_name[0])
         continue;

      if (!strcmp(dent->d_name, "..") || !strcmp(dent->d_name, "."))
         continue;

      if (atoi(dent->d_name) == 0)
         continue;

      char procnam[1024];
      int groups = 0;
      bool is_member = false;
#if defined(SOLARIS)
      sprintf(procnam, "%s/%s", PROC_DIR, dent->d_name);
      int fd = open(procnam, O_RDONLY, 0);
      if (fd == -1) {
         DPRINTF("open(%s) failed: %s\n", procnam, strerror(errno));
         continue;
      }

      /* get number of groups */
      prcred_t proc_cred;
      if (ioctl(fd, PIOCCRED, &proc_cred) == -1) {
         close(fd);
         continue;
      }

      /* get list of supplementary groups */
      groups = proc_cred.pr_ngroups;
      if (ioctl(fd, PIOCGROUPS, list) == -1) {
         close(fd);
         continue;
      }
      close(fd);

      for (int i = 0; i < groups; i++) {
         if (list[i] == add_grp_id) {
            is_member = true;
            break;
         }
      }
#elif defined(LINUX)
      if (!strcmp(dent->d_name, "self"))
         continue;

      sprintf(procnam, PROC_DIR "/%s/status", dent->d_name);
      FILE *fp = fopen(procnam, "r");
      if (fp == nullptr) {
         continue;
      }

      /* get the supplementary groups and current uids, gids
       * uids[0], gids[0] => UID and GID
       * uids[1], gids[1] => EUID and EGID
       * uids[2], gids[2] => SUID and SGID
       * uids[3], gids[3] => FSUID and FSGID
       *
       * each line is read completely, the "Groups:" line can be longer than any fixed size buffer
       * (CS-3204)
       */
      uid_t uids[4] = {0, 0, 0, 0};
      gid_t gids[4] = {0, 0, 0, 0};
      list.clear();
      char *line = nullptr;
      size_t size = 0;
      while (getline(&line, &size, fp) != -1) {
         if (strncmp(line, GROUPS_LABEL, sizeof(GROUPS_LABEL) - 1) == 0) {
            pt_parse_groups(line + sizeof(GROUPS_LABEL) - 1, list);
            continue;
         }
         char *label = strtok(line, " \t\n");
         if (label != nullptr) {
            char *token = nullptr;
            if (strcmp("Uid:", label) == 0) {
               int i = 0;

               while ((i < 4) && (token = strtok(nullptr, " \t\n"))) {
                  uids[i]=(uid_t) atol(token);
                  i++;
               }
            } else if (strcmp("Gid:", label) == 0) {
               int i = 0;

               while ((i < 4) && (token = strtok(nullptr, " \t\n"))) {
                  gids[i]=(gid_t) atol(token);
                  i++;
               }
            }
         }
      }
      free(line);
      fclose(fp);

      groups = static_cast<int>(list.size());
      is_member = std::find(list.begin(), list.end(), add_grp_id) != list.end();
#endif

      /* send each process a signal which belongs to add_grg_id */
      if (is_member) {
         pid_t pid = (pid_t) atol(dent->d_name);

#if defined(LINUX)
         /* if UID, GID, EUID and EGID == 0
          *  don't kill the process!!! - it could be the rpc.nfs-daemon
          */
         if (!(uids[0] == 0 && gids[0] == 0 &&
               uids[1] == 0 && gids[1] == 0)) {
#elif defined(SOLARIS)
         if (!(proc_cred.pr_ruid == 0 && proc_cred.pr_rgid == 0 &&
               proc_cred.pr_euid == 0 && proc_cred.pr_egid == 0)) {
#endif

            if (shepherd_trace) {
               char err_str[256];

               sprintf(err_str, MSG_SGE_KILLINGPIDXY_PI, pid, groups);
               shepherd_trace("%s", err_str);
            }

            kill(pid, sig);

         } else {
            if (shepherd_trace) {
               char err_str[256];

               sprintf(err_str, MSG_SGE_DONOTKILLROOTPROCESSXY_PI, pid, groups);
               shepherd_trace("%s", err_str);
            }
         }
      }
   }
   pt_close();
#if defined(SOLARIS)
   sge_free(&list);
#endif
   DRETURN_VOID;
}

int pt_open() {
   cwd = opendir(PROC_DIR);
   return cwd == nullptr;
}

void pt_close() {
   closedir(cwd);
}

/** @brief Close a /proc file descriptor and mark it closed
 *
 * pt_dispatch_proc_to_job() closes its descriptor in the success path and in several error
 * paths, and the paths overlap: the close at the end of the function used to run on a number
 * which the success path had already closed, which cost an EBADF per process per usage pass,
 * and closed a descriptor belonging to someone else whenever the number had been reused in
 * between. Closing through this function cannot do that, because it marks the descriptor
 * closed.
 *
 * @param fd descriptor to close, -1 when the function returns
 */
static void pt_close_fd(int &fd) {
   if (fd >= 0) {
      close(fd);
      fd = -1;
   }
}

#if defined(LINUX)
/**
 * @brief Parse the line of /proc/<pid>/stat
 *
 * The command name (field 2) is enclosed in parentheses and can contain any character, also
 * whitespace and ')'. The fields after it are therefore parsed from the last ')' of the line,
 * see https://www.man7.org/linux/man-pages/man5/proc_pid_stat.5.html
 *
 * @param line the null-terminated content of /proc/<pid>/stat
 * @param pid returns the process id (field 1)
 * @param utime returns the user mode time in clock ticks (field 14)
 * @param stime returns the kernel mode time in clock ticks (field 15)
 * @param vsize returns the virtual memory size in bytes (field 23)
 * @param rss returns the resident set size in pages (field 24)
 * @param iow returns the aggregated block I/O delays in clock ticks (field 42)
 * @return true if all values could be parsed, false otherwise
 */
bool pt_parse_proc_stat(const char *line, unsigned long &pid, unsigned long &utime,
                        unsigned long &stime, unsigned long &vsize, long &rss,
                        unsigned long long &iow) {
   DENTER(TOP_LAYER);

   bool ret = false;
   const char *comm_end = strrchr(line, ')');
   if (comm_end != nullptr && sscanf(line, "%lu", &pid) == 1) {
      // field 3 (state) is the first field after the command name
      int parsed = sscanf(comm_end + 1, " %*c %*d %*d %*d %*d %*d %*u %*u "
                                        "%*u %*u %*u %lu %lu %*d %*d %*d %*d %*d "
                                        "%*d %*u %lu %ld %*u %*u %*u %*u %*u %*u "
                                        "%*u %*u %*u %*u %*u %*u %*u %*d %*d "
                                        "%*u %*u %llu",
                          &utime, // 14 (clock ticks)
                          &stime, // 15 (clock ticks)
                          &vsize, // 23 (bytes)
                          &rss,   // 24 (pages)
                          &iow    // 42 (clock ticks)
                          );
      ret = parsed == 5;
   }

   DRETURN(ret);
}
#endif

int pt_dispatch_proc_to_job(lnk_link_t *job_list, int time_stamp, time_t last_time, bool enable_mem_details) {
   DENTER(TOP_LAYER);

   char procnam[1024];
   int fd = -1;
#if defined(LINUX)
   char buffer[BIGLINE]{};

   lListElem *pr = nullptr;
   SGE_STRUCT_STAT fst;
   unsigned long utime{}, stime{}, vsize{}, pid{};
   unsigned long long iow{};
   long rss = 0;
   int pos_pid = lGetPosInDescr(PRO_Type, PRO_pid);
   int pos_utime = lGetPosInDescr(PRO_Type, PRO_utime);
   int pos_stime = lGetPosInDescr(PRO_Type, PRO_stime);
   int pos_vsize = lGetPosInDescr(PRO_Type, PRO_vsize);
   int pos_rss = lGetPosInDescr(PRO_Type, PRO_rss);
   int pos_groups = lGetPosInDescr(PRO_Type, PRO_groups);
   int pos_rel = lGetPosInDescr(PRO_Type, PRO_rel);
   int pos_run = lGetPosInDescr(PRO_Type, PRO_run);
   int pos_io = lGetPosInDescr(PRO_Type, PRO_io);
   int pos_ioops = lGetPosInDescr(PRO_Type, PRO_ioops);
   int pos_iow = lGetPosInDescr(PRO_Type, PRO_iow);
   int pos_group = lGetPosInDescr(GR_Type, GR_group);
#else
   prstatus_t pr;
   prpsinfo_t pri;
#endif

#if defined(SOLARIS)
   prcred_t proc_cred;
   gid_t *list;
   int groups=0;
#endif

   int ret;
   int pid_tmp;

   proc_elem_t *proc_elem = nullptr;
   job_elem_t *job_elem = nullptr;
   lnk_link_t *curr;
   double old_time = 0;
   uint64 old_vmem = 0;

#if defined(SOLARIS)
   const long max_groups = sge_sysconf(SGE_SYSCONF_NGROUPS_MAX);
   if (max_groups <= 0) {
      ERROR(SFNMAX, MSG_SGE_NGROUPS_MAXOSRECONFIGURATIONNECESSARY);
      DRETURN(1);
   }

   list = (gid_t*) sge_malloc(max_groups*sizeof(gid_t));
   if (list == nullptr) {
      ERROR(SFNMAX, MSG_SGE_PTDISPATCHPROCTOJOBMALLOCFAILED);
      DRETURN(1);
   }
#endif

   // loop over all processes in /proc
   while ((dent = readdir(cwd))) {
      char *pidname;

#ifndef LINUX
      // on Linux d_name is a char array, it cannot be nullptr
      // on other systems it is a pointer to a string, which can be nullptr
      if (dent->d_name == nullptr) {
         continue;
      }
#endif
      // skip empty string
      if (dent->d_name[0] == '\0') {
         continue;
      }

      // skip directory entries for current and parent directory
      if (strcmp(dent->d_name, "..") == 0 || strcmp(dent->d_name, ".") == 0) {
         continue;
      }

      // handle process names starting with a dot (e.g. ".1234") - @todo why would this be the case?
      if (dent->d_name[0] == '.') {
         pidname = &dent->d_name[1];
      } else {
         pidname = dent->d_name;
      }

      // skip entries which are not numeric (e.g. "self", "thread-self")
      if (atoi(pidname) == 0) {
         continue;
      }

#if defined(LINUX)
      // check only processes that belong to a job
      if ((pr = get_pr(atoi(pidname))) != nullptr) {
         /* set process as still running */
         lSetPosBool(pr, pos_run, true);
         if (lGetPosBool(pr, pos_rel) != true) {
            continue;
         }
      }

      // read the stat file
      // we get stime and utime, vmem and rss from it
      sprintf(procnam, PROC_DIR "/%s/stat", dent->d_name);
      if (SGE_STAT(procnam, &fst)) {
         if (errno != ENOENT) {
#ifdef MONITOR_PDC
            INFO("could not stat %s: %s\n", procnam, strerror(errno));
#endif
            touch_time_stamp(dent->d_name, time_stamp, job_list);
         }
         continue;
      }
      /* TODO (SH): This does not work with Linux 2.6. I'm looking for a workaround.
       * If the stat file was not changed since our last parsing there is no need to do it again
       * It also doesn't work with newer kernel versions, e.g. 5.x
       */
      /*if (pr == nullptr || fst.st_mtime > last_time)*/
      {
#else
         sprintf(procnam, "%s/%s", PROC_DIR, dent->d_name);
#endif
         if ((fd = open(procnam, O_RDONLY, 0)) == -1) {
            if (errno != ENOENT) {
#ifdef MONITOR_PDC
               if (errno == EACCES)
                  INFO("(uid:" gid_t_fmt " euid:" gid_t_fmt ") could not open %s: %s\n", getuid(), geteuid(), procnam, strerror(errno));
               else
                  INFO("could not open %s: %s\n", procnam, strerror(errno));
#endif
                  touch_time_stamp(dent->d_name, time_stamp, job_list);
            }
            continue;
         }

         /** 
          ** get a list of supplementary group ids to decide
          ** whether this process will be needed;
          ** read also prstatus
          **/

#  if defined(LINUX)

         /* 
          * Read the line and append a 0-Byte 
          */
         if ((ret = read(fd, buffer, BIGLINE-1))<=0) {
            if (ret == -1) {
#ifdef MONITOR_PDC
               INFO("could not read %s: %s\n", procnam, strerror(errno));
#endif
               touch_time_stamp(dent->d_name, time_stamp, job_list);
            }
            pt_close_fd(fd);
            continue;
         }
         // the buffer is reused for all processes, end the line where this read ended
         buffer[ret] = '\0';

         if (!pt_parse_proc_stat(buffer, pid, utime, stime, vsize, rss, iow)) {
            pt_close_fd(fd);
            continue;
         }

         if (pr == nullptr) {
            pr = lCreateElem(PRO_Type);
            lSetPosUlong(pr, pos_pid, pid);
            lSetPosBool(pr, pos_rel, false);
            append_pr(pr);
         }

         lSetPosUlong(pr, pos_utime, utime);
         lSetPosUlong(pr, pos_stime, stime);
         lSetPosUlong64(pr, pos_vsize, vsize);
         lSetPosUlong64(pr, pos_rss, rss * pagesize);
         lSetPosUlong64(pr, pos_iow, static_cast<u_long64>(iow));

         pt_close_fd(fd);
      }
      /* mark this proc as running */
      lSetPosBool(pr, pos_run, true);

      /*
       * get the list of supplementary groups, it is kept in the process element and only read
       * again when /proc/<pid>/status changed
       */
      lList *groupTable = lGetPosList(pr, pos_groups);
      {
         char procnam[1024];

         sprintf(procnam, PROC_DIR "/%s/status", dent->d_name);
         if (SGE_STAT(procnam, &fst) != 0) {
            if (errno != ENOENT) {
#ifdef MONITOR_PDC
               INFO("could not stat %s: %s\n", procnam, strerror(errno));
#endif
               touch_time_stamp(dent->d_name, time_stamp, job_list);
            }
            continue;
         }

         if (fst.st_mtime >= last_time || groupTable == nullptr) {
            FILE *f = fopen(procnam, "r");
            if (f == nullptr) {
               continue;
            }
            // the whole "Groups:" line, it can be longer than any fixed size buffer (CS-3204)
            std::vector<gid_t> groups;
            pt_read_status_groups(f, groups);
            fclose(f);

            /* save groups in the table */
            groupTable = lCreateList("groupTable", GR_Type);
            for (const gid_t group : groups) {
               lListElem *gr = lCreateElem(GR_Type);
               lSetPosUlong(gr, pos_group, group);
               lAppendElem(groupTable, gr);
            }
            lSetPosList(pr, pos_groups, groupTable);
         }
      }
#  elif defined(SOLARIS)
      
      /* 
       * get prstatus 
       */
      if (ioctl(fd, PIOCSTATUS, &pr)==-1) {
#ifdef MONITOR_PDC
         INFO("could not ioctl(PIOCSTATUS) %s: %s\n", procnam, strerror(errno));
#endif
         touch_time_stamp(dent->d_name, time_stamp, job_list);
         pt_close_fd(fd);
         continue;
      }
                                    
      /* 
       * get number of groups 
       */
      ret=ioctl(fd, PIOCCRED, &proc_cred);
      if (ret < 0) {
#ifdef MONITOR_PDC
         INFO("could not ioctl(PIOCCRED) %s: %s\n", procnam, strerror(errno));
#endif
         touch_time_stamp(dent->d_name, time_stamp, job_list);
         pt_close_fd(fd);
         continue;
      }
      
      /* 
       * get list of supplementary groups 
       */
      groups = proc_cred.pr_ngroups;
      ret=ioctl(fd, PIOCGROUPS, list);
      if (ret<0) {
#ifdef MONITOR_PDC
         INFO("could not ioctl(PIOCGROUPS) %s: %s\n", procnam, strerror(errno));
#endif
         touch_time_stamp(dent->d_name, time_stamp, job_list);
         pt_close_fd(fd);
         continue;
      }

#  endif

      /* 
       * try to find a matching job 
       */
      for (curr=job_list->next; curr != job_list; curr=curr->next) {
         job_elem = LNK_DATA(curr, job_elem_t, link);
         // jd_jid is the additional group ID of the job
         const gid_t job_group = static_cast<gid_t>(job_elem->job.jd_jid);
#if defined(LINUX)
         if (lGetElemUlong(groupTable, GR_group, job_group) != nullptr) {
            // mark this process as relevant
            lSetPosBool(pr, pos_rel, true);
            break;
         }
#else
         bool found_it = false;
         for (int group = 0; group < groups; group++) {
            if (job_group == list[group]) {
               found_it = true;
               break;
            }
         }
         if (found_it) {
            break;
         }
#endif
      }

      if (curr == job_list) { /* this is not a traced process */ 
         pt_close_fd(fd);
         continue;
      }

      // we always read only one entry per function call the while loop is needed to read next one
      break;
   } /* while */

#if defined(SOLARIS)
   sge_free(&list);
#endif

   if (dent == nullptr) { // visited all files in procfs
#if defined(LINUX)
      clean_procList();
#endif
      DRETURN(1);
   }
   /* 
    * try to find process in this jobs' proc list 
    */

#if defined(LINUX)
   pid_tmp = lGetPosUlong(pr, pos_pid);
#else
   pid_tmp = pr.pr_pid;
#endif
   for (curr=job_elem->procs.next; curr != &job_elem->procs; 
            curr=curr->next) {
      proc_elem = LNK_DATA(curr, proc_elem_t, link);
      
      if (proc_elem->proc.pd_pid == pid_tmp)
         break;
   }

   if (curr == &job_elem->procs) { 
      /* new process, add a proc element into jobs proc list */
      if (!(proc_elem=(proc_elem_t *)sge_malloc(sizeof(proc_elem_t)))) {
         pt_close_fd(fd);
         DRETURN(0);
      }
      memset(proc_elem, 0, sizeof(proc_elem_t));
      proc_elem->proc.pd_length = sizeof(psProc_t);
      proc_elem->proc.pd_state  = 1; /* active */
      LNK_ADD(job_elem->procs.prev, &proc_elem->link);
      job_elem->job.jd_proccount++;

#ifdef MONITOR_PDC
      {
         double utime, stime;
#if defined(LINUX)
         utime = ((double)lGetPosUlong(pr, pos_utime))/HZ;
         stime = ((double)lGetPosUlong(pr, pos_stime))/HZ;

         INFO("new process " sge_u32" for job " pid_t_fmt " (utime = %f stime = %f)\n", lGetPosUlong(pr, pos_pid), job_elem->job.jd_jid, utime, stime);
#else
         utime = pr.pr_utime.tv_sec + pr.pr_utime.tv_nsec*1E-9;
         stime = pr.pr_stime.tv_sec + pr.pr_stime.tv_nsec*1E-9;

         INFO("new process " pid_t_fmt " for job " pid_t_fmt " (utime = %f stime = %f)\n", pr.pr_pid, job_elem->job.jd_jid, utime, stime);
#endif
      }
#endif

   } else {
      /* save previous usage data - needed to build delta usage */
      old_time = proc_elem->proc.pd_utime + proc_elem->proc.pd_stime;
      old_vmem  = proc_elem->vmem;
   }

   proc_elem->proc.pd_tstamp = time_stamp;

#if defined(LINUX)
   proc_elem->proc.pd_pid = lGetPosUlong(pr, pos_pid);
   proc_elem->proc.pd_utime  = static_cast<double>(lGetPosUlong(pr, pos_utime)) / HZ;
   proc_elem->proc.pd_stime  = static_cast<double>(lGetPosUlong(pr, pos_stime)) / HZ;
   /* could retrieve uid/gid using stat() on stat file */
   proc_elem->vmem           = lGetPosUlong64(pr, pos_vsize);
   proc_elem->rss            = lGetPosUlong64(pr, pos_rss);

   // iow can go to 0 at job end, so we calculate a delta which we will add to iow reached so far
   double new_iow = static_cast<double>(lGetPosUlong64(pr, pos_iow)) / HZ;
   if (new_iow > 0 && new_iow > proc_elem->iow) {
      proc_elem->delta_iow = new_iow - proc_elem->iow;
      proc_elem->iow = new_iow;
   } else {
      proc_elem->delta_iow = 0;
   }

   /*
    * I/O accounting
    */
   proc_elem->delta_chars    = 0UL;
   proc_elem->delta_ioops    = 0UL;
   {
      char procnam[1024];
      uint64 new_iochars{};
      uint64 new_ioops{};

      sprintf(procnam, PROC_DIR "/%s/io", dent->d_name);

      /* This io processing needs to be enabled in the kernel */
      if (SGE_STAT(procnam, &fst) == 0) {
         {
         /*if (fst.st_mtime > last_time) {*/
            FILE *f;
            if ((f = fopen(procnam, "r"))) {
               char buf[1024];

               /*
                * Trying to parse /proc/<pid>/io
                */

               while (fgets(buf, sizeof(buf), f)) {
                 char *label = strtok(buf, " \t\n");
                 char *token = strtok((char*) nullptr, " \t\n");

                 if (label != nullptr && token != nullptr) {
                    if (strcmp("rchar:", label) == 0 ||
                        strcmp("wchar:", label) == 0) {
                       unsigned long long nchar = 0UL;
                       if (sscanf(token, "%llu", &nchar) == 1) {
                          new_iochars += (uint64) nchar;
                       }
                    } else if (strcmp("syscr:", label) == 0 ||
                               strcmp("syscw:", label) == 0) {
                       unsigned long long nops = 0UL;
                       if (sscanf(token, "%llu", &nops) == 1) {
                          new_ioops += (uint64) nops;
                       }
                    }
                 }
               } /* while */

               fclose(f);
               lSetPosUlong(pr, pos_io, new_iochars);
               lSetPosUlong(pr, pos_ioops, new_ioops);
            }
         }
      } else {
         new_iochars = lGetPosUlong(pr, pos_io);
         new_ioops = lGetPosUlong(pr, pos_ioops);
      }
      /*
       *  Update process I/O info
       */
      if (new_iochars > 0UL) {
         uint64 old_iochars = proc_elem->iochars;

         if (new_iochars > old_iochars) {
            proc_elem->delta_chars = new_iochars - old_iochars;
            proc_elem->iochars = new_iochars;
         }
      }
      if (new_ioops > 0UL) {
         uint64 old_ioops = proc_elem->ioops;

         if (new_ioops > old_ioops) {
            proc_elem->delta_ioops = new_ioops - old_ioops;
            proc_elem->ioops = new_ioops;
         }
      }
   }

   // Additional memory values when execd_params ENABLE_MEM_DETAILS=TRUE
   if (enable_mem_details) {
      ocs::smaps_sums_t smaps_sums{};
      ocs::procfs_parse_smaps_sums(pid, smaps_sums);
      proc_elem->pss = smaps_sums.pss_kb * 1024;
      proc_elem->pmem = smaps_sums.pmem_kb * 1024;
      proc_elem->smem = smaps_sums.smem_kb * 1024;
   }
#else
   proc_elem->proc.pd_pid    = pr.pr_pid;
   proc_elem->proc.pd_utime  = pr.pr_utime.tv_sec + pr.pr_utime.tv_nsec*1E-9;
   proc_elem->proc.pd_stime  = pr.pr_stime.tv_sec + pr.pr_stime.tv_nsec*1E-9;
    
   /* Don't care if this part fails */
   if (ioctl(fd, PIOCPSINFO, &pri) != -1) {
      proc_elem->proc.pd_uid    = pri.pr_uid;
      proc_elem->proc.pd_gid    = pri.pr_gid;
      proc_elem->vmem           = pri.pr_size * pagesize;
      proc_elem->rss            = pri.pr_rssize * pagesize;
      proc_elem->proc.pd_pstart = pri.pr_start.tv_sec + pri.pr_start.tv_nsec*1E-9;
   }
#endif         

   // Calculate the mem integral value.
   proc_elem->mem = 
         ((proc_elem->proc.pd_stime + proc_elem->proc.pd_utime) - old_time) * 
         (( old_vmem + proc_elem->vmem)/2);

   // Close /proc/pid/stat. It cannot be closed earlier than this: on Solaris it is still
   // read a few lines above. On Linux it was closed right after it had been read, and
   // pt_close_fd() knows that, so this is not a second close of the same number.
   pt_close_fd(fd);

   DRETURN(0);
}
#endif

#endif /* (!COMPILE_DC) */
