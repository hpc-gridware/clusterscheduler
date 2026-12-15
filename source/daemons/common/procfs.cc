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

/** @file
 * @brief Walking `/proc`: attributing processes to jobs, and signalling them
 */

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
#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(SOLARIS)
#  include <sys/procfs.h>   
#endif

#if defined(LINUX)
#include <sys/param.h>          /* for HZ (jiffies -> seconds ) */
#include "sgeobj/sge_proc.h"
#endif

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_io.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_strerror.h"

#include "tom/ocs_Types.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_GR.h"
#include "sgeobj/tom/ocs_tom_PRO.h"
#include "tom/ocs_List.h"

#include <cinttypes>
#include "sgedefs.h"
#include "exec_ifm.h"
#include "pdc.h"
#include "msg_execd.h"

#if !defined(CRAY)
#include "procfs.h"
#include "ocs_procfs_smaps.h"
#endif

#if defined(LINUX) || defined(SOLARIS)
/** @brief Where the per-process information is mounted */
#   define PROC_DIR "/proc"
#endif

#if defined(LINUX)

/** @brief Buffer size for one line read out of a `/proc` file */
#define BIGLINE 1024

#endif


/*-----------------------------------------------------------------------*/
#if defined(LINUX) || defined(SOLARIS)

static DIR *cwd;
static struct dirent *dent;

#if defined(LINUX)

/** @brief The label of the line of /proc/<pid>/status that lists the supplementary groups */
static constexpr char GROUPS_LABEL[] = "Groups:";

/** @brief Does this kernel list a process's supplementary groups in `/proc`?
 *
 * Determined once at startup by reading `/proc/self/status` and looking for
 * the `Groups:` line. Without it a process cannot be attributed to a job by
 * its additional group id, and usage collection falls back to what little the
 * shepherd itself can see.
 *
 * @return 1 when the field is present, 0 otherwise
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
   // getline() allocated the buffer, also when it read nothing
   const ocs::uti::c_ptr<char> line_owner{line};

   DRETURN(found);
}

#endif


/* search in job list for the pid
   return the proc element */
static lnk_link_t *find_pid_in_jobs(pid_t pid, lnk_link_t *job_list) {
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


/**
 * @brief Set the time stamp of the process of a `/proc` entry, if it belongs to a job
 *
 * The pid is parsed strictly with ocs::uti::parse_number() (CS-3409); an entry name that is no pid is
 * ignored, before sscanf() left the pid undefined then.
 *
 * @param d_name the name of the `/proc` entry, the pid
 * @param time_stamp the stamp of this walk
 * @param job_list the jobs of this execd
 */
static void touch_time_stamp(const char *const d_name, const int time_stamp, lnk_link_t *const job_list) {
   DENTER(TOP_LAYER);

   pid_t pid;
   proc_elem_t *proc_elem;
   lnk_link_t *proc;

   if (!ocs::uti::parse_number(d_name, pid)) {
      DRETURN_VOID;
   }
   if ((proc = find_pid_in_jobs(pid, job_list))) {
      proc_elem = LNK_DATA(proc, proc_elem_t, link);
      proc_elem->proc.pd_tstamp = time_stamp;
   }

   DRETURN_VOID;
}

/** @brief Signal every process in `/proc` carrying one additional group id
 *
 * Walks `/proc` rather than a process group, because a job's processes may
 * have changed their process group; the additional group id is the one thing
 * a job cannot shed.
 *
 * @param add_grp_id the job's additional group id
 * @param sig the signal to send
 * @param shepherd_trace called to record what was signalled; may be nullptr
 */
void procfs_kill_addgrpid(gid_t add_grp_id, int sig, tShepherd_trace shepherd_trace) {
   DENTER(TOP_LAYER);

   char procnam[1024];
   int i;
   int groups=0;
#if defined(SOLARIS)
   int fd;
   prcred_t proc_cred;
#elif defined(LINUX)
   FILE *fp;
#endif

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
   std::vector<gid_t> list(max_groups);
#else
   // filled for each process from its "Groups:" line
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

      // strict (CS-3438): only a directory named by a whole pid is a process
      pid_t dir_pid = 0;
      if (!ocs::uti::parse_number(dent->d_name, dir_pid) || dir_pid <= 0)
         continue;

#if defined(SOLARIS)
      snprintf(procnam, sizeof(procnam), "%s/%s", PROC_DIR, dent->d_name);
      if ((fd = open(procnam, O_RDONLY, 0)) == -1) {
         DPRINTF("open(%s) failed: %s\n", procnam, ocs_strerror(errno));
         continue;
      }
#elif defined(LINUX)
      if (!strcmp(dent->d_name, "self"))
         continue;

      snprintf(procnam, sizeof(procnam), PROC_DIR "/%s/status", dent->d_name);
      if (!(fp = fopen(procnam, "r")))
         continue;
#endif

#if defined(SOLARIS)
      /* get number of groups */
      if (ioctl(fd, PIOCCRED, &proc_cred) == -1) {
         close(fd);
         continue;
      }

      /* get list of supplementary groups */
      groups = proc_cred.pr_ngroups;
      if (ioctl(fd, PIOCGROUPS, list.data()) == -1) {
         close(fd);
         continue;
      }

#elif defined(LINUX)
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
         ocs::uti::Tokenizer tok{line, " \t\n"};
         if (const auto label = tok.next()) {
            /**
             * @brief The leading number of a token, 0 if there is none (a prefix parse, as before)
             * @param token the token
             * @return the number
             */
            const auto number = [](const std::string_view token) {
               long value = 0;
               const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
               return result.ec == std::errc{} ? value : 0L;
            };
            if (*label == "Uid:") {
               int i = 0;
               std::optional<std::string_view> token;
               while ((i < 4) && (token = tok.next())) {
                  uids[i]=(uid_t) number(*token);
                  i++;
               }
            } else if (*label == "Gid:") {
               int i = 0;
               std::optional<std::string_view> token;
               while ((i < 4) && (token = tok.next())) {
                  gids[i]=(gid_t) number(*token);
                  i++;
               }
            }
         }
      }
      // getline() allocated the buffer, also when it read nothing
      const ocs::uti::c_ptr<char> line_owner{line};
      groups = static_cast<int>(list.size());
#endif

#if defined(SOLARIS)
      close(fd);
#elif defined(LINUX)
      fclose(fp);
#endif

      /* send each process a signal which belongs to add_grg_id */
      for (i = 0; i < groups; i++) {
         if (list[i] == add_grp_id) {
            const pid_t pid = dir_pid;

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

                  snprintf(err_str, sizeof(err_str), MSG_SGE_KILLINGPIDXY_PI, pid, groups);
                  shepherd_trace("%s", err_str);
               }

               kill(pid, sig);

            } else {
               if (shepherd_trace) {
                  char err_str[256];

                  snprintf(err_str, sizeof(err_str), MSG_SGE_DONOTKILLROOTPROCESSXY_PI, dir_pid, groups);
                  shepherd_trace("%s", err_str);
               }
            }

            break;
         }
      }
   }
   pt_close();
   DRETURN_VOID;
}

/** @brief Open `/proc` for a walk over the processes
 * @return 0 on success, non-zero when the directory could not be opened
 */
int pt_open() {
   cwd = opendir(PROC_DIR);
   return cwd == nullptr;
}

/** @brief End the walk over `/proc` */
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
 *
 * The fields are split with ocs::uti::Tokenizer and the values read are parsed strictly with
 * ocs::uti::parse_number() (CS-3409); different from sscanf(), the fields that are skipped are not checked
 * any more, and a value with text attached is an error.
 *
 * @return true if all values could be parsed, false otherwise
 */
bool pt_parse_proc_stat(const char *line, unsigned long &pid, unsigned long &utime,
                        unsigned long &stime, unsigned long &vsize, long &rss,
                        unsigned long long &iow) {
   DENTER(TOP_LAYER);

   bool ret = false;
   const char *comm_end = strrchr(line, ')');
   if (comm_end != nullptr) {
      // field 1 (pid) in front of the command name, field 3 (state) is the first field after it
      ocs::uti::Tokenizer head{std::string_view{line, static_cast<std::size_t>(comm_end - line)}, " ("};
      const auto pid_field = head.next();
      ocs::uti::Tokenizer tail{comm_end + 1, " \t\n"};
      std::optional<std::string_view> fields[43];
      for (int field = 3; field <= 42; ++field) {
         fields[field] = tail.next();
      }
      const auto parse = [&fields](const int field, auto &value) {
         return fields[field] && ocs::uti::parse_number(*fields[field], value);
      };
      ret = pid_field && ocs::uti::parse_number(*pid_field, pid) &&
            parse(14, utime) &&  // clock ticks
            parse(15, stime) &&  // clock ticks
            parse(23, vsize) &&  // bytes
            parse(24, rss) &&    // pages
            parse(42, iow);      // clock ticks
   }

   DRETURN(ret);
}
#endif

/**
 * @brief Walk `/proc` once and attribute every process to the job it belongs to
 *
 * Each process is identified by its supplementary groups, which carry the job's
 * additional group id. The usage of a process found in a job's group is booked
 * to that job; the process table (PRO) remembers every process between
 * walks, so the group lookup is repeated only for processes that changed.
 *
 * @param job_list the jobs of this execd, whose process lists are updated
 * @param time_stamp the stamp of this walk, set on every process seen
 * @param last_time the time of the previous walk; processes whose `/proc`
 *        entry is older keep their cached group list
 * @param enable_mem_details whether the detailed memory values are read as well
 * @return 0 on success, 1 if the walk could not be done
 */
int pt_dispatch_proc_to_job(lnk_link_t *job_list, int time_stamp, time_t last_time, bool enable_mem_details) {
   DENTER(TOP_LAYER);

   char procnam[1024];
   int fd = -1;
#if defined(LINUX)
   char buffer[BIGLINE]{};

   // the entry of the process in the process table, which owns it
   ocs::tom::Element<ocs::tom::PRO> pr;
   SGE_STRUCT_STAT fst;
   unsigned long utime{}, stime{}, vsize{}, pid{};
   unsigned long long iow{};
   long rss = 0;
#else
   prstatus_t pr;
   prpsinfo_t pri;
#endif

#if defined(SOLARIS)
   prcred_t proc_cred;
#endif

   int ret;
   int groups=0;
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

   // max_groups is not 0 here, so the list is never empty
   std::vector<gid_t> list(max_groups);
#else
   // filled for each process from its "Groups:" line, or from the groups kept in the PRO element
   std::vector<gid_t> list;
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

      // skip entries which are not numeric (e.g. "self", "thread-self"); strict (CS-3438), "12x" is no pid
      pid_t dir_pid = 0;
      if (!ocs::uti::parse_number(pidname, dir_pid) || dir_pid <= 0) {
         continue;
      }

#if defined(LINUX)
      // check only processes that belong to a job
      if ((pr = get_pr(dir_pid))) {
         /* set process as still running */
         pr.set<PRO_run>(true);
         if (pr.get<PRO_rel>() != true) {
            continue;
         }
      }

      // read the stat file
      // we get stime and utime, vmem and rss from it
      snprintf(procnam, sizeof(procnam), PROC_DIR "/%s/stat", dent->d_name);
      if (SGE_STAT(procnam, &fst)) {
         if (errno != ENOENT) {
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
         snprintf(procnam, sizeof(procnam), "%s/%s", PROC_DIR, dent->d_name);
#endif
         if ((fd = open(procnam, O_RDONLY, 0)) == -1) {
            if (errno != ENOENT) {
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

         if (!pr) {
            auto new_pr = ocs::tom::ElementPtr<ocs::tom::PRO>::create();
            new_pr->set<PRO_pid>(pid);
            new_pr->set<PRO_rel>(false);
            // the process table takes the element over
            pr = append_pr(std::move(new_pr));
         }

         pr.set<PRO_utime>(utime);
         pr.set<PRO_stime>(stime);
         pr.set<PRO_vsize>(vsize);
         pr.set<PRO_rss>(rss * pagesize);
         pr.set<PRO_iow>(static_cast<uint64_t>(iow));

         pt_close_fd(fd);
      }
      /* mark this proc as running */
      pr.set<PRO_run>(true);

      /* 
       * get number of groups; 
       * get list of supplementary groups 
       */
      {
         char procnam[1024];
         const auto groupTable = pr.get<PRO_groups>();

         snprintf(procnam, sizeof(procnam), PROC_DIR "/%s/status", dent->d_name);
         if (SGE_STAT(procnam, &fst) != 0) {
            if (errno != ENOENT) {
               touch_time_stamp(dent->d_name, time_stamp, job_list);
            }
            continue;
         }

         list.clear();
         if (fst.st_mtime < last_time && groupTable) {
            for (const auto group : groupTable) {
               list.push_back(group.get<GR_group>());
            }
         } else {
            FILE *f = fopen(procnam, "r");
            if (f == nullptr) {
               continue;
            }
            // the whole "Groups:" line, it can be longer than any fixed size buffer (CS-3204)
            pt_read_status_groups(f, list);
            fclose(f);

            /* save groups also in the table */
            auto groupTable = ocs::tom::ListPtr<ocs::tom::GR>::create("groupTable");
            for (const gid_t group : list) {
               auto gr = ocs::tom::ElementPtr<ocs::tom::GR>::create();
               gr->set<GR_group>(group);
               groupTable->push_back(std::move(gr));
            }
            pr.set<PRO_groups>(std::move(groupTable));
         }
         groups = static_cast<int>(list.size());
      }
#  elif defined(SOLARIS)
      
      /* 
       * get prstatus 
       */
      if (ioctl(fd, PIOCSTATUS, &pr)==-1) {
         touch_time_stamp(dent->d_name, time_stamp, job_list);
         pt_close_fd(fd);
         continue;
      }
                                    
      /* 
       * get number of groups 
       */
      ret=ioctl(fd, PIOCCRED, &proc_cred);
      if (ret < 0) {
         touch_time_stamp(dent->d_name, time_stamp, job_list);
         pt_close_fd(fd);
         continue;
      }
      
      /* 
       * get list of supplementary groups 
       */
      groups = proc_cred.pr_ngroups;
      ret=ioctl(fd, PIOCGROUPS, list.data());
      if (ret<0) {
         touch_time_stamp(dent->d_name, time_stamp, job_list);
         pt_close_fd(fd);
         continue;
      }

#  endif

      /* 
       * try to find a matching job 
       */
      for (curr=job_list->next; curr != job_list; curr=curr->next) {
         int found_it = 0;
         int group;
         
         job_elem = LNK_DATA(curr, job_elem_t, link);
         for (group=0; !found_it && group<groups; group++) {
            // @todo: is this correct? jd_jid is a pid_t, list[group] gid_t
            if ((gid_t)job_elem->job.jd_jid == list[group]) {
#if defined(LINUX)
               // mark this process as relevant
               pr.set<PRO_rel>(true);
#endif
               found_it = 1;
            }
         }
         if (found_it) {
            break;
         }
      }

      if (curr == job_list) { /* this is not a traced process */ 
         pt_close_fd(fd);
         continue;
      }

      // we always read only one entry per function call the while loop is needed to read next one
      break;
   } /* while */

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
   pid_tmp = pr.get<PRO_pid>();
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
      // value-initialized, released by ocs::uti::destroy() in pdc.cc
      proc_elem = ocs::uti::create<proc_elem_t>();
      proc_elem->proc.pd_length = sizeof(psProc_t);
      proc_elem->proc.pd_state  = 1; /* active */
      LNK_ADD(job_elem->procs.prev, &proc_elem->link);
      job_elem->job.jd_proccount++;

   } else {
      /* save previous usage data - needed to build delta usage */
      old_time = proc_elem->proc.pd_utime + proc_elem->proc.pd_stime;
      old_vmem  = proc_elem->vmem;
   }

   proc_elem->proc.pd_tstamp = time_stamp;

#if defined(LINUX)
   proc_elem->proc.pd_pid = pr.get<PRO_pid>();
   proc_elem->proc.pd_utime  = static_cast<double>(pr.get<PRO_utime>()) / HZ;
   proc_elem->proc.pd_stime  = static_cast<double>(pr.get<PRO_stime>()) / HZ;
   /* could retrieve uid/gid using stat() on stat file */
   proc_elem->vmem           = pr.get<PRO_vsize>();
   proc_elem->rss            = pr.get<PRO_rss>();

   // iow can go to 0 at job end, so we calculate a delta which we will add to iow reached so far
   double new_iow = static_cast<double>(pr.get<PRO_iow>()) / HZ;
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

      snprintf(procnam, sizeof(procnam), PROC_DIR "/%s/io", dent->d_name);

      /* This io processing needs to be enabled in the kernel */
      if (SGE_STAT(procnam, &fst) == 0) {
         {
         /*if (fst.st_mtime > last_time) {*/
            FILE *f;
            if ((f = fopen(procnam, "r"))) {
               /*
                * Trying to parse /proc/<pid>/io, lines of any length (CS-3409)
                */

               std::string buf;
               while (ocs_read_line(f, buf)) {
                 ocs::uti::Tokenizer tok{buf, " \t\n"};
                 const auto label = tok.next();
                 const auto token = tok.next();

                 if (label && token) {
                    unsigned long long value = 0UL;
                    const bool parsed =
                       std::from_chars(token->data(), token->data() + token->size(), value).ec == std::errc{};
                    if (*label == "rchar:" || *label == "wchar:") {
                       if (parsed) {
                          new_iochars += (uint64) value;
                       }
                    } else if (*label == "syscr:" || *label == "syscw:") {
                       if (parsed) {
                          new_ioops += (uint64) value;
                       }
                    }
                 }
               } /* while */

               fclose(f);
               pr.set<PRO_io>(new_iochars);
               pr.set<PRO_ioops>(new_ioops);
            }
         }
      } else {
         new_iochars = pr.get<PRO_io>();
         new_ioops = pr.get<PRO_ioops>();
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
