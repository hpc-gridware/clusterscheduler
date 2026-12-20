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
 * @brief The job spool directory: one file per job, array task and parallel task
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <cerrno>
#include <string>
#include <tuple>
#include <utility>

#include "uti/ocs_Bits.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_startup_progress.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_string.h"
#include "uti/sge_log.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"

#include "tom/ocs_Types.h"

#include "sgeobj/sge_job.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/ocs_DataStore.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_SU.h"

#include "spool/sge_dirent.h"
#include "spool/ocs_spool_startup.h"

#include <cinttypes>
#include "msg_common.h"
#include "msg_spoollib_classic.h"
#include "ocs_spool_disk.h"
#include "read_write_job.h"
#include "sge_job_qmaster.h"

static ocs::tom::ListPtr<ocs::tom::JAT> ja_task_list_create_from_file(uint32_t job_id, uint32_t ja_task_id,
                                                                      sge_spool_flags_t flags);

static ocs::tom::ElementPtr<ocs::tom::JAT> ja_task_create_from_file(uint32_t job_id, uint32_t ja_task_id,
                                                                    const char *pe_task_id, sge_spool_flags_t flags);

static int ja_task_write_to_disk(ocs::tom::Element<ocs::tom::JAT> ja_task, uint32_t job_id, const char *pe_task_id,
                                 sge_spool_flags_t flags, std::string *error_text);

static int job_write_ja_task_part(ocs::tom::Element<ocs::tom::JB> job, uint32_t ja_task_id, const char *pe_task_id,
                                  sge_spool_flags_t flags, std::string *error_text);

static int job_write_as_single_file(ocs::tom::ConstElement<ocs::tom::JB> job, uint32_t ja_task_id,
                                    sge_spool_flags_t flags, std::string *error_text);

static ocs::tom::ElementPtr<ocs::tom::JB> job_create_from_file(uint32_t job_id, uint32_t task_id,
                                                               sge_spool_flags_t flags);

/**
 * @brief Report a failed rename() of a temporary spool file as the reason of a failed write
 *
 * Called right after rename() failed, errno is still its error.
 *
 * @param error_text if not nullptr, receives the message
 * @param from the temporary file
 * @param to the spool file
 * @return nothing
 */
static void rename_failed(std::string *error_text, const std::string &from, const std::string &to) {
   const int error = errno;
   if (error_text != nullptr) {
      OCS_LOG_TEXT(*error_text, MSG_FILE_RENAMEFAILED_SSS, from.c_str(), to.c_str(), ocs_strerror(error));
   }
}

static int job_has_to_spool_one_file(ocs::tom::ConstElement<ocs::tom::JB> job,
                                     ocs::tom::ConstList<ocs::tom::PE> pe_list, sge_spool_flags_t flags);

static int job_is_spooled_as_one_file(ocs::tom::ConstElement<ocs::tom::JB> job, uint32_t job_id,
                                      uint32_t ja_task_id,
                                      ocs::tom::ConstList<ocs::tom::PE> pe_list,
                                      sge_spool_flags_t flags);

static ocs::tom::ElementPtr<ocs::tom::PET> pe_task_create_from_file(uint32_t job_id, uint32_t ja_task_id,
                                                                    const char *pe_task_id, sge_spool_flags_t flags);

static int job_remove_script_file(uint32_t job_id);

static void
ocs_job_remove_spool_dir(uint32_t jobid, uint32_t ja_taskid, sge_spool_flags_t flags, bool one_file);

/* Here we cache the path of the last task spool dir that has been created.
   In case a task spool dir is removed the cache is no longer a proof of the
   existence of the task spool dir and is reinitialized */
static std::string old_task_spool_dir;

/**
 * @brief Read a job from the spool area
 *
 * A job spooled as a directory is read from its `common` file, and its
 * enrolled array tasks are read from the task files and appended to it. A job
 * spooled as one file is read from that file.
 *
 * The files hold jobs (JB) as lWriteElemToDisk() wrote them; a file
 * that cannot be read, or holds another type, gives an empty handle, as an
 * unreadable file did before.
 *
 * @param job_id the job
 * @param ja_task_id the array task the path is built for
 * @param flags spooling flags, see `sge_spool_flags_t`
 *
 * @return the job, or an empty handle if it could not be read
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
job_create_from_file(const uint32_t job_id, const uint32_t ja_task_id, const sge_spool_flags_t flags) {
   DENTER(TOP_LAYER);

   ocs::tom::ElementPtr<ocs::tom::JB> job;
   const auto spool_path = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id, nullptr);

   if (sge_is_directory(spool_path.c_str())) {
      const auto spool_path_common = sge_get_file_path(JOB_SPOOL_FILE, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                                       nullptr);
      job = ocs::spool::classic::ocs_spool_read_elem<ocs::tom::JB>(nullptr, spool_path_common.c_str(), "job");
      if (job) {
         auto ja_tasks = ja_task_list_create_from_file(job_id, ja_task_id, flags);
         if (ja_tasks) {
            const auto ja_task_list = job->get<JB_ja_tasks>();
            if (ja_task_list) {
               // never taken in practice: job_write_common_part() does not write JB_ja_tasks. lAddList()
               // returned -1 on a layout mismatch here, splice() throws WrongLayout instead
               ja_task_list.splice(std::move(ja_tasks));
            } else {
               job->set<JB_ja_tasks>(std::move(ja_tasks));
            }
            // The old code sorted the task list by JAT_task_number here, but only after it had handed the list
            // over, so it sorted nothing: the tasks keep the order of the directory entries.
         } else {
            /*
             * This is no error! It only means that there is no enrolled
             * task in the spool area (all tasks are unenrolled)
             */
         }
      }
   } else {
      job = ocs::spool::classic::ocs_spool_read_elem<ocs::tom::JB>(nullptr, spool_path.c_str(), "job");
   }
   DRETURN(job);
}

/**
 * @brief Read the enrolled array tasks of a job spooled as a directory
 *
 * Walks the task directories of the job. An array task with parallel tasks
 * is a directory itself; its parallel tasks are read into its task list.
 *
 * The directory entries are ST lists; the files hold array tasks
 * (JAT) and parallel tasks (PET) as lWriteElemToDisk() wrote them;
 * one that cannot be read, or holds another type, gives an empty handle.
 *
 * @param job_id the job
 * @param ja_task_id the array task the path of the job directory is built for
 * @param flags spooling flags, see `sge_spool_flags_t`
 *
 * @return the array tasks, or an empty handle on an error or if no array task is enrolled
 */
static ocs::tom::ListPtr<ocs::tom::JAT>
ja_task_list_create_from_file(const uint32_t job_id, const uint32_t ja_task_id, const sge_spool_flags_t flags) {
   DENTER(TOP_LAYER);

   auto ja_tasks = ocs::tom::ListPtr<ocs::tom::JAT>::create("ja_tasks");
   const auto spool_dir_job = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id, nullptr);
   const auto dir_entries = ocs_get_dirents(spool_dir_job.c_str());
   for (const ocs::tom::ConstElement<ocs::tom::ST> dir_entry : *dir_entries) {
      const char *entry = dir_entry.get<ST_name>();
      // dot entries are ".", ".." and the dot files a write leaves behind when its rename failed or the
      // daemon died before it (CS-3120): none of them is a task directory
      if (entry[0] != '.' && strcmp(entry, "common")) {
         std::string spool_dir_tasks;
         ocs::uti::sprintf_assign(spool_dir_tasks, SFN "/" SFN, spool_dir_job.c_str(), entry);
         const auto ja_task_entries = ocs_get_dirents(spool_dir_tasks.c_str());
         for (const ocs::tom::ConstElement<ocs::tom::ST> ja_task_entry : *ja_task_entries) {
            const char *ja_task_string = ja_task_entry.get<ST_name>();
            if (ja_task_string[0] != '.') {
               ocs::tom::ElementPtr<ocs::tom::JAT> ja_task;

               // strict (CS-3438): a task directory is named by a whole task id, "12x" is an error as "x" was
               uint32_t ja_task_id = 0;
               if (!ocs::uti::parse_number(ja_task_string, ja_task_id) || ja_task_id == 0) {
                  DTRACE;
                  DRETURN(nullptr);
               }
               std::string spool_dir_pe_tasks;
               ocs::uti::sprintf_assign(spool_dir_pe_tasks, SFN "/" SFN, spool_dir_tasks.c_str(), ja_task_string);

               if (sge_is_directory(spool_dir_pe_tasks.c_str())) {
                  ocs::tom::ListPtr<ocs::tom::PET> pe_tasks;

                  const auto spool_path_ja_task = sge_get_file_path(TASK_SPOOL_FILE, FORMAT_DEFAULT, flags, job_id,
                                                                    ja_task_id, nullptr);
                  ja_task = ocs::spool::classic::ocs_spool_read_elem<ocs::tom::JAT>(nullptr,
                                                                                    spool_path_ja_task.c_str(),
                                                                                    "ja_task");
                  const auto pe_task_entries = ocs_get_dirents(spool_dir_pe_tasks.c_str());
                  for (const ocs::tom::ConstElement<ocs::tom::ST> pe_task_entry : *pe_task_entries) {
                     const char *pe_task_string = pe_task_entry.get<ST_name>();
                     if (pe_task_string[0] != '.' && strcmp(pe_task_string, "common")) {
                        auto pe_task = pe_task_create_from_file(job_id, ja_task_id, pe_task_string, flags);
                        if (pe_task) {
                           if (!pe_tasks) {
                              pe_tasks = ocs::tom::ListPtr<ocs::tom::PET>::create("pe_tasks");
                           }
                           pe_tasks->push_back(std::move(pe_task));
                        } else {
                           DTRACE;
                           DRETURN(nullptr);
                        }
                     }
                  }
                  // an array task that could not be read keeps nothing; the parallel tasks are freed then
                  if (ja_task) {
                     ja_task.get().set<JAT_task_list>(std::move(pe_tasks));
                  }
               } else {
                  ja_task = ja_task_create_from_file(job_id, ja_task_id, nullptr, flags);
               }
               if (ja_task) {
                  ja_tasks->push_back(std::move(ja_task));
               } else {
                  DTRACE;
                  DRETURN(nullptr);
               }
            }
         }
      }
   }

   if (ja_tasks->empty()) {
      DTRACE;
      DRETURN(nullptr);
   }
   DRETURN(ja_tasks);
}

/**
 * @brief Read an array task spooled as one file
 *
 * The file holds an array task (JAT) as lWriteElemToDisk() wrote it; a
 * file that cannot be read, or holds another type, gives an empty handle.
 *
 * @param job_id the job
 * @param ja_task_id the array task
 * @param pe_task_id unused
 * @param flags spooling flags, see `sge_spool_flags_t`
 *
 * @return the array task, or an empty handle if the file could not be read
 */
static ocs::tom::ElementPtr<ocs::tom::JAT>
ja_task_create_from_file(const uint32_t job_id, const uint32_t ja_task_id, [[maybe_unused]] const char *pe_task_id,
                         const sge_spool_flags_t flags) {
   const auto spool_path_ja_task = sge_get_file_path(TASK_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, flags, job_id,
                                                     ja_task_id, nullptr);
   return ocs::spool::classic::ocs_spool_read_elem<ocs::tom::JAT>(nullptr, spool_path_ja_task.c_str(), "ja_task");
}

/**
 * @brief Read a parallel task from its spool file
 *
 * The file holds a parallel task (PET) as lWriteElemToDisk() wrote it; a
 * file that cannot be read, or holds another type, gives an empty handle.
 *
 * @param job_id the job
 * @param ja_task_id the array task
 * @param pe_task_id the parallel task
 * @param flags spooling flags, see `sge_spool_flags_t`
 *
 * @return the parallel task, or an empty handle if the file could not be read
 */
static ocs::tom::ElementPtr<ocs::tom::PET>
pe_task_create_from_file(const uint32_t job_id, const uint32_t ja_task_id, const char *pe_task_id,
                         const sge_spool_flags_t flags) {
   const auto spool_path_pe_task = sge_get_file_path(PE_TASK_SPOOL_FILE, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                                     pe_task_id);
   return ocs::spool::classic::ocs_spool_read_elem<ocs::tom::PET>(nullptr, spool_path_pe_task.c_str(), "pe_task");
}

/**
 * @brief Makes a job/task persistent
 *
 * This function writes a job or a task of an array job into the spool
 * area. It may be used within the qmaster or execd code.
 * The result from this function looks like this within the spool area
 * of the master for the job 10001, the array job 10002.1-3,
 * the tightly integrated job 20011 (two pe_tasks).
 * $SGE_ROOT/default/spool/qmaster/jobs
 * +---00
 *     +---0001
 *     |   +---0001                     (JB file)
 *     |   +---0002
 *     |       +---common               (JB without JB_ja_tasks)
 *     |       +---1-4096
 *     |           +---1                (JAT file)
 *     |           +---2                (JAT file)
 *     |           +---3                (JAT file)
 *     +---0002
 *         +---0011
 *             +---common               (JB without JB_ja_tasks)
 *             +---1-4096
 *                 +---1
 *                     +--- common      (JAT file witout JAT_task_list)
 *                     +--- 1.speedy    (PET file)
 *                     +--- 2.speedy    (PET file)
 *                     +--- past_usage  (PET file)
 *
 * @param job full job (JB)
 * @param ja_taskid 0 or a allowed array job task id
 * @param pe_task_id pe task id
 * @param flags where/how should we spool the object SPOOL_WITHIN_EXECD       -> has to be used within the execd SPOOL_DEFAULT            -> if no other flags are needed
 * @param error_text if not nullptr, receives the reason of a failure (the message logged for it, or the failed
 *                   rename); untouched on success
 *
 * @return 0 on success otherwise != 0
 */
int job_write_spool_file(const ocs::tom::Element<ocs::tom::JB> job, const uint32_t ja_taskid,
                         const char *pe_task_id, const sge_spool_flags_t flags, std::string *error_text) {
   DENTER(TOP_LAYER);

   int ret = 0;
   const bool report_long_delays = ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD);
   uint64_t start = 0;

   if (report_long_delays) {
      start = sge_get_gmt64();
   }

   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();
   const uint32_t job_id = job.get<JB_job_number>();
   if (job_is_spooled_as_one_file(job, job_id, ja_taskid, master_pe_list, flags)) {
      ret = job_write_as_single_file(job, ja_taskid, flags, error_text);
   } else {
      if (!ocs::uti::has_all(flags, SPOOL_ONLY_JATASK) && !ocs::uti::has_all(flags, SPOOL_ONLY_PETASK)) {
         ret = job_write_common_part(job, ja_taskid, flags, error_text);
      }
      if (!ret && !ocs::uti::has_all(flags, SPOOL_IGNORE_TASK_INSTANCES)) {
         ret = job_write_ja_task_part(job, ja_taskid, pe_task_id, flags, error_text);
      }
   }

   if (report_long_delays) {
      uint64_t duration = sge_get_gmt64() - start;
      if (duration > sge_gmt32_to_gmt64(30)) {
         /* administrators need to be aware of suspicious spooling delays */
         WARNING(MSG_CONFIG_JOBSPOOLINGLONGDELAY_UUF, job.get<JB_job_number>(), ja_taskid,
                 sge_gmt64_to_gmt32_double(duration));
      }
   }

   DRETURN(ret);
}


/**
 * @brief Whether a job is spooled as one file
 *
 * Within the execd a job is always one file. In the qmaster a job that might
 * be tightly parallel or has more array tasks than fit into one file is
 * spooled as a directory.
 *
 * @param job the job, may be an empty handle
 * @param pe_list the master parallel environment list (PE)
 * @param flags spooling flags, see `sge_spool_flags_t`
 *
 * @return 1 if the job is spooled as one file, else 0
 */
static int job_has_to_spool_one_file(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                     const ocs::tom::ConstList<ocs::tom::PE> pe_list, const sge_spool_flags_t flags) {
   DENTER(TOP_LAYER);

   if (ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD)) {
      DRETURN(1);
   }

   if (job_might_be_tight_parallel(job, pe_list) || (job_get_submit_ja_tasks(job) > sge_get_ja_tasks_per_file())) {
      DRETURN(0);
   }

   DRETURN(1);
}

/** @brief Checks whether a job is spooled as one file or as a directory
 *
 * A job keeps the layout it was spooled with: when its spool file or directory exists, the layout
 * on disk is used. Otherwise job_has_to_spool_one_file() decides from the job and its parallel
 * environment. Whether a job might be tightly integrated changes with qalter -pe or with
 * control_slaves of its parallel environment, and a write or remove in the other layout fails.
 *
 * @param job        the job, may be empty if the job no longer exists
 * @param job_id     the job id
 * @param ja_task_id the array task id, used for the spool path only
 * @param pe_list    the parallel environment list
 * @param flags      the spooling flags
 * @return 1 if the job is spooled as one file, 0 if as a directory
 */
static int job_is_spooled_as_one_file(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                      const uint32_t job_id, const uint32_t ja_task_id,
                                      const ocs::tom::ConstList<ocs::tom::PE> pe_list,
                                      const sge_spool_flags_t flags) {
   DENTER(TOP_LAYER);

   if (ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD)) {
      DRETURN(1);
   }

   const auto spool_path = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id, nullptr);
   if (sge_is_directory(spool_path.c_str()) != 0) {
      DRETURN(0);
   }
   if (sge_is_file(spool_path.c_str()) != 0) {
      DRETURN(1);
   }

   DRETURN(job_has_to_spool_one_file(job, pe_list, flags));
}

/**
 * @brief Write a job with all its array tasks into one file
 *
 * The job is written to a dot file first, which is then renamed.
 *
 * @param job the job
 * @param ja_task_id the array task the path is built for
 * @param flags spooling flags, see `sge_spool_flags_t`
 * @param error_text if not nullptr, receives the reason of a failure
 *
 * @return 0 on success, else != 0
 */
static int job_write_as_single_file(const ocs::tom::ConstElement<ocs::tom::JB> job, const uint32_t ja_task_id,
                                    const sge_spool_flags_t flags, std::string *error_text) {
   DENTER(TOP_LAYER);

   int ret = 0;
   const uint32_t job_id = job.get<JB_job_number>();

   const auto job_dir_third = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_THIRD_PART, flags, job_id, ja_task_id, nullptr);
   sge_mkdir(job_dir_third.c_str(), 0755, false, false);
   const auto spool_file = sge_get_file_path(JOB_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                             nullptr);
   const auto tmp_spool_file = sge_get_file_path(JOB_SPOOL_DIR_AS_FILE, FORMAT_DOT_FILENAME, flags, job_id,
                                                 ja_task_id, nullptr);
   ret = ocs::spool::classic::ocs_spool_write_elem<ocs::tom::JB>(job, tmp_spool_file.c_str(), nullptr, "job",
                                                                 error_text);
   if (!ret && (rename(tmp_spool_file.c_str(), spool_file.c_str()) == -1)) {
      rename_failed(error_text, tmp_spool_file, spool_file);
      ret = 1;
   }
   if (ret != 0) {
      // do not leave the temporary file behind
      unlink(tmp_spool_file.c_str());
   }
   DRETURN(ret);
}

/**
 * @brief Write the array tasks of a job spooled as a directory
 *
 * Writes one array task, or all enrolled ones if @p ja_task_id is 0.
 *
 * @param job the job
 * @param ja_task_id the array task to write, or 0 for all
 * @param pe_task_id the parallel task to write, or nullptr for all
 * @param flags spooling flags, see `sge_spool_flags_t`
 * @param error_text if not nullptr, receives the reason of a failure
 *
 * @return 0 on success, else the error of the first array task that failed
 */
static int job_write_ja_task_part(const ocs::tom::Element<ocs::tom::JB> job, const uint32_t ja_task_id,
                                  const char *pe_task_id, sge_spool_flags_t flags, std::string *error_text) {
   DENTER(TOP_LAYER);

   int ret = 0;
   const uint32_t job_id = job.get<JB_job_number>();
   const auto ja_tasks = job.get<JB_ja_tasks>();
   auto next_ja_task = ja_task_id != 0 ? ja_tasks.find_first<JAT_task_number>(ja_task_id) : ja_tasks.front();
   while (const auto ja_task = next_ja_task) {
      if (ja_task_id != 0) {
         next_ja_task = nullptr;
      } else {
         next_ja_task = ja_task.next();
      }

      if (ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD) ||
         job_is_enrolled(job, ja_task.get<JAT_task_number>())) {
         const auto pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();
         if (job_might_be_tight_parallel(job, pe_list)) {
            flags = (sge_spool_flags_t)((int)flags | SPOOL_HANDLE_PARALLEL_TASKS);
         }

         ret = ja_task_write_to_disk(ja_task, job_id, pe_task_id, flags, error_text);
         if (ret) {
            DTRACE;
            break;
         }
      }
   }
   DRETURN(ret);
}

/**
 * @brief Write the part of a job that all of its array tasks share
 *
 * The array tasks are taken out of the job while it is written and put back
 * afterwards.
 *
 * @param job the job
 * @param ja_task_id the array task the write was triggered by
 * @param flags spooling flags, see `sge_spool_flags_t`
 * @param error_text if not nullptr, receives the reason of a failure
 *
 * @return 0 on success, else 1
 */
int job_write_common_part(const ocs::tom::Element<ocs::tom::JB> job, const uint32_t ja_task_id,
                          const sge_spool_flags_t flags, std::string *error_text) {
   DENTER(TOP_LAYER);

   int ret = 0;

   const uint32_t job_id = job.get<JB_job_number>();
   const auto spool_dir = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id, nullptr);
   sge_mkdir(spool_dir.c_str(), 0755, false, false);
   const auto spoolpath_common = sge_get_file_path(JOB_SPOOL_FILE, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                                   nullptr);
   const auto tmp_spoolpath_common = sge_get_file_path(JOB_SPOOL_FILE, FORMAT_DOT_FILENAME, flags, job_id,
                                                       ja_task_id, nullptr);

   auto ja_tasks = job.exchange<JB_ja_tasks>(nullptr);
   ret = ocs::spool::classic::ocs_spool_write_elem<ocs::tom::JB>(job, tmp_spoolpath_common.c_str(), nullptr, "job",
                                                                 error_text);
   static_cast<void>(job.exchange<JB_ja_tasks>(std::move(ja_tasks)));

   if (!ret && (rename(tmp_spoolpath_common.c_str(), spoolpath_common.c_str()) == -1)) {
      rename_failed(error_text, tmp_spoolpath_common, spoolpath_common);
      DTRACE;
      ret = 1;
   }
   if (ret != 0) {
      // do not leave the temporary file behind
      unlink(tmp_spoolpath_common.c_str());
   }

   DRETURN(ret);
}

/**
 * @brief Write an array task and, for a tightly integrated parallel job, its parallel tasks
 *
 * With `SPOOL_HANDLE_PARALLEL_TASKS` the array task is written without its
 * parallel tasks into the `common` file of its directory, and each parallel
 * task (or the one given by @p pe_task_id) into a file of its own. Otherwise
 * the array task is written as one file.
 *
 * @param ja_task the array task
 * @param job_id the job
 * @param pe_task_id the parallel task to write, or nullptr for all
 * @param flags spooling flags, see `sge_spool_flags_t`
 * @param error_text if not nullptr, receives the reason of a failure
 *
 * @return 0 on success, else != 0
 */
static int ja_task_write_to_disk(const ocs::tom::Element<ocs::tom::JAT> ja_task, const uint32_t job_id,
                                 const char *pe_task_id, const sge_spool_flags_t flags, std::string *error_text) {
   DENTER(TOP_LAYER);

   const bool handle_pe_tasks = ocs::uti::has_all(flags, SPOOL_HANDLE_PARALLEL_TASKS);
   int ret = 0;
   /* this is a tightly integrated parallel job */
   if (handle_pe_tasks) {
      const uint32_t ja_task_id = ja_task.get<JAT_task_number>();

      const auto task_spool_dir = sge_get_file_path(TASK_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                                    nullptr);
      const auto task_spool_file = sge_get_file_path(TASK_SPOOL_FILE, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                                     nullptr);
      const auto tmp_task_spool_file = sge_get_file_path(TASK_SPOOL_FILE, FORMAT_DOT_FILENAME, flags, job_id,
                                                         ja_task_id, nullptr);

      /* create task spool directory if necessary */
      if (ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD) || old_task_spool_dir != task_spool_dir) {
         old_task_spool_dir = task_spool_dir;
         sge_mkdir(task_spool_dir.c_str(), 0755, false, false);
      }

      /* spool ja_task */
      if (!ocs::uti::has_all(flags, SPOOL_ONLY_PETASK)) {
         /* we do *not* want to spool the pe_tasks together with the ja_task */
         auto tmp_task_list = ja_task.exchange<JAT_task_list>(nullptr);
         /* spool ja_task to temporary file */
         ret = ocs::spool::classic::ocs_spool_write_elem<ocs::tom::JAT>(ja_task, tmp_task_spool_file.c_str(),
                                                                        nullptr, "ja_task", error_text);
         static_cast<void>(ja_task.exchange<JAT_task_list>(std::move(tmp_task_list)));
         /* make spooling permanent = COMMIT */
         if (!ret && (rename(tmp_task_spool_file.c_str(), task_spool_file.c_str()) == -1)) {
            rename_failed(error_text, tmp_task_spool_file, task_spool_file);
            DTRACE;
            ret = 1;    // the task is not spooled: report it (CS-3120)
            goto error;
         }
         if (ret) {
            // a failed write must not be hidden by the pe tasks written after it (CS-3120)
            goto error;
         }
      }

      /* spool pe_task(s) */
      if (!ocs::uti::has_all(flags, SPOOL_ONLY_JATASK)) {
         const auto pe_task_list = ja_task.get<JAT_task_list>();
         auto next_pe_task = pe_task_id != nullptr ? pe_task_list.find_first<PET_id>(pe_task_id)
                                                   : pe_task_list.front();
         while (const auto pe_task = next_pe_task) {
            const char* pe_task_id_string = pe_task.get<PET_id>();

            if (pe_task_id != nullptr) {
               next_pe_task = nullptr;
            } else {
               next_pe_task = pe_task.next();
            }

            const auto pe_task_spool_file = sge_get_file_path(PE_TASK_SPOOL_FILE, FORMAT_DEFAULT, flags, job_id,
                                                              ja_task_id, pe_task_id_string);
            const auto tmp_pe_task_spool_file = sge_get_file_path(PE_TASK_SPOOL_FILE, FORMAT_DOT_FILENAME, flags,
                                                                  job_id, ja_task_id, pe_task_id_string);

            /* spool pe_task to temporary file */
            ret = ocs::spool::classic::ocs_spool_write_elem<ocs::tom::PET>(pe_task, tmp_pe_task_spool_file.c_str(),
                                                                           nullptr, "pe_task", error_text);
            /* make spooling permanent = COMMIT */
            if (!ret && (rename(tmp_pe_task_spool_file.c_str(), pe_task_spool_file.c_str()) == -1)) {
               rename_failed(error_text, tmp_pe_task_spool_file, pe_task_spool_file);
               DTRACE;
               ret = 1;    // the pe task is not spooled: report it (CS-3120)
               goto error;
            }
            if (ret) {
               // a failed write must not be hidden by the next pe task (CS-3120)
               goto error;
            }

            DTRACE;
         }
      }
   } else {
      /* this is a non tightly parallel array task */
      const uint32_t ja_task_id = ja_task.get<JAT_task_number>();

      const auto task_spool_dir = sge_get_file_path(TASKS_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id,
                                                    nullptr);
      const auto task_spool_file = sge_get_file_path(TASK_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, flags, job_id,
                                                     ja_task_id, nullptr);
      const auto tmp_task_spool_file = sge_get_file_path(TASK_SPOOL_DIR_AS_FILE, FORMAT_DOT_FILENAME, flags, job_id,
                                                         ja_task_id, nullptr);

      /* create task spool directory if necessary */
      if (ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD) || old_task_spool_dir != task_spool_dir) {
         old_task_spool_dir = task_spool_dir;
         sge_mkdir(task_spool_dir.c_str(), 0755, false, false);
      }

      /* spool ja_task to temporary file */
      ret = ocs::spool::classic::ocs_spool_write_elem<ocs::tom::JAT>(ja_task, tmp_task_spool_file.c_str(), nullptr,
                                                                     "ja_task", error_text);
      /* make spooling permanent = COMMIT */
      if (!ret && (rename(tmp_task_spool_file.c_str(), task_spool_file.c_str()) == -1)) {
         rename_failed(error_text, tmp_task_spool_file, task_spool_file);
         DTRACE;
         ret = 1;    // the task is not spooled: report it (CS-3120)
         goto error;
      }
   }

error:
   DRETURN(ret);
}

/**
 * @brief Remove the spool file of a job, an array task or a parallel task
 *
 * Which of the three is removed depends on how much of the id is given: a
 * `pe_task_id` removes one parallel task, a non-zero `ja_taskid` without it
 * removes one array task, and neither removes the whole job directory.
 *
 * @param jobid the job
 * @param ja_taskid the array task, or 0 for the whole job
 * @param pe_task_id the parallel task, or nullptr
 * @param flags spooling flags, see `sge_spool_flags_t`
 *
 * @return 0 on success, else 1
 */
int job_remove_spool_file(uint32_t jobid, uint32_t ja_taskid,
                          const char *pe_task_id,
                          sge_spool_flags_t flags) {
   DENTER(TOP_LAYER);

   const bool within_execd = ocs::uti::has_all(flags, SPOOL_WITHIN_EXECD);
   int one_file;
   const auto job = ocs::DataStore::master_list<SGE_TYPE_JOB>()
                       .find_first<JB_job_number>(jobid);
   std::string error_msg;

   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();
   one_file = job_is_spooled_as_one_file(job, jobid, ja_taskid, master_pe_list, flags);
   if (ja_taskid != 0 && pe_task_id != nullptr && !one_file) {
       const auto pe_task_spool_file = sge_get_file_path(PE_TASK_SPOOL_FILE, FORMAT_DEFAULT, flags, jobid,
                                                         ja_taskid, pe_task_id);

       DPRINTF("try to remove (1) " SFN "\n", pe_task_spool_file.c_str());
       if (sge_is_file(pe_task_spool_file.c_str()) && !sge_unlink(nullptr, pe_task_spool_file.c_str())) {
          ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_PE_TASK_SPOOL_FILE, pe_task_spool_file.c_str());
      }
   }

   if (ja_taskid != 0 && pe_task_id == nullptr && !one_file) {
      int remove_task_spool_file = 0;

      const auto task_spool_dir = sge_get_file_path(TASKS_SPOOL_DIR, FORMAT_DEFAULT, flags, jobid, ja_taskid,
                                                    nullptr);
      const auto task_spool_file = sge_get_file_path(TASK_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, flags, jobid,
                                                     ja_taskid, nullptr);

      if (within_execd) {
         remove_task_spool_file = 1;
      } else {
         remove_task_spool_file = job_is_enrolled(job, ja_taskid);
      }
      DPRINTF("remove_task_spool_file = %d\n", remove_task_spool_file);;

      if (remove_task_spool_file) {
         DPRINTF("removing " SFN "\n", task_spool_file.c_str());
         if (sge_is_directory(task_spool_file.c_str())) {
            if (ocs_rmdir(task_spool_file.c_str(), error_msg)) {
               ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_TASK_SPOOL_FILE, error_msg.c_str());
            } 
         } else {
            if (!sge_unlink(nullptr, task_spool_file.c_str())) {
               ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_TASK_SPOOL_FILE, task_spool_file.c_str());
            }
         }

         /*
          * The following ocs_rmdir() call may fail. We can ignore this error.
          * This is only an indicator that another task is running that has
          * been spooled in the directory.
          */  
         DPRINTF("try to remove (2) " SFN "\n", task_spool_dir.c_str());
         if (ocs_rmdir(task_spool_dir.c_str(), error_msg, false, true) != 0) {
            ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_TASK_SPOOL_FILE, error_msg.c_str());
         } 

         /* 
          * a task spool directory has been removed: reinit 
          * old_task_spool_dir to ensure mkdir() is performed 
          */
         old_task_spool_dir.clear();
      }
   }

   ocs_job_remove_spool_dir(jobid, ja_taskid, flags, one_file != 0);

   DRETURN(0);
}

/**
 * @brief Remove the spool file or the spool directory of a job or an array task, and the empty directories above
 *
 * The part of job_remove_spool_file() that does not need the job itself: whether the job is spooled as one file is
 * given, so that the removal can be deferred while the job is not in the master job list (CS-3623).
 *
 * @param jobid the job
 * @param ja_taskid the array task, or 0 for the whole job
 * @param flags spooling flags, see `sge_spool_flags_t`
 * @param one_file whether the job is spooled as one file, see job_is_spooled_as_one_file()
 */
static void
ocs_job_remove_spool_dir(const uint32_t jobid, const uint32_t ja_taskid, const sge_spool_flags_t flags,
                         const bool one_file) {
   DENTER(TOP_LAYER);

   std::string error_msg;
   int try_to_remove_sub_dirs = 0;
   const auto spool_dir = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_DEFAULT, flags, jobid, ja_taskid, nullptr);
   const auto spool_dir_third = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_THIRD_PART, flags, jobid, ja_taskid, nullptr);
   const auto spool_dir_second = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_SECOND_PART, flags, jobid, ja_taskid,
                                                   nullptr);
   const auto spoolpath_common = sge_get_file_path(JOB_SPOOL_FILE, FORMAT_DEFAULT, flags, jobid, ja_taskid, nullptr);
   if (!one_file) {
      if (ja_taskid == 0) { 
         DPRINTF("removing " SFN "\n", spoolpath_common.c_str());
         if (!sge_unlink(nullptr, spoolpath_common.c_str())) {
            ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_JOB_SPOOL_FILE, spoolpath_common.c_str());
         }
         DPRINTF("removing " SFN "\n", spool_dir.c_str());
         if (ocs_rmdir(spool_dir.c_str())) {
            ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_JOB_SPOOL_DIRECTORY, spool_dir.c_str());
         }
         try_to_remove_sub_dirs = 1;
      }
   } else {
      DPRINTF("removing " SFN "\n", spool_dir.c_str());
      if (!sge_unlink(nullptr, spool_dir.c_str())) {
         ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_JOB_SPOOL_FILE, spool_dir.c_str());
      }
      try_to_remove_sub_dirs = 1;
   }

   /*
    * The following ocs_rmdir() calls may fail. We can ignore these errors.
    * This is only an indicator that another job is running that has been
    * spooled in the same directory.
    */
   if (try_to_remove_sub_dirs) {
      DPRINTF("try to remove (3) " SFN "\n", spool_dir_third.c_str());
      // the error text, not the empty buffer of the former code, which passed no buffer to the removal
      if (ocs_rmdir(spool_dir_third.c_str(), error_msg, false, true) != 0) {
         ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_JOB_SPOOL_DIRECTORY, error_msg.c_str());
      } else {
         DPRINTF("try to remove (4) " SFN "\n", spool_dir_second.c_str());
         if (ocs_rmdir(spool_dir_second.c_str(), error_msg, false, true) != 0) {
            ERROR(MSG_JOB_CANNOT_REMOVE_SS, MSG_JOB_JOB_SPOOL_DIRECTORY, error_msg.c_str());
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Remove the script file of a job that could not be read from the spool area
 *
 * @param job_id the job
 *
 * @return 0 on success or if the file does not exist, else 1
 */
static int job_remove_script_file(const uint32_t job_id) {
   DENTER(TOP_LAYER);

   int ret = 0;
   PROF_START_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   const auto script_file = sge_get_file_path(JOB_SCRIPT_FILE, FORMAT_DEFAULT, SPOOL_DEFAULT, job_id, 0, nullptr);
   if (sge_unlink(nullptr, script_file.c_str())) {
      if (errno!=ENOENT) {
         ERROR(MSG_CONFIG_FAILEDREMOVINGSCRIPT_SS, ocs_strerror(errno), script_file.c_str());
         DTRACE;
         ret = 1;
      }
   } else {
      INFO(MSG_CONFIG_REMOVEDSCRIPTOFBADJOBFILEX_S, script_file.c_str());
   }
   PROF_STOP_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   DRETURN(ret);
}

/**
 * @brief Read every spooled job back from the spool directory
 *
 * Walks the three level job directory structure and rebuilds the job list
 * with its array tasks and parallel tasks.
 *
 * The job list and the callback stay untyped: the list is the caller's job
 * list (JB), created through the pointer if it does not exist yet, and
 * the callback is a function pointer.
 *
 * The files of a job that cannot be used - unreadable, without its script, or under a name that is not its number -
 * are removed. At the startup of sge_qmaster, while it has not verified that it may start, the removal is handed to
 * ocs::spool::startup_defer() and runs only with the startup commit (CS-3623).
 *
 * @param job_list receives the jobs
 * @param list_name the name to give the list
 * @param check verify each job after reading it
 * @param flags spooling flags, see `sge_spool_flags_t`
 * @param init_function called for each job that was read, may be nullptr
 *
 * @return 0 on success, else 1
 */
int job_list_read_from_disk(ocs::tom::ListData **job_list, const char *list_name, int check, sge_spool_flags_t flags,
                            int (*init_function)(ocs::tom::ElementData *)) {
   DENTER(TOP_LAYER); 

   // the path of the directory level being checked, reused for every entry
   std::string str_path;

   // the directory entries (ST) of the three directory levels; each list is freed when its level is done
   const auto first_dir = sge_get_file_path(JOBS_SPOOL_DIR, FORMAT_FIRST_PART, flags, 0, 0, nullptr);
   const auto first_direnties = ocs_get_dirents(first_dir.c_str());

   if (first_direnties && !sge_silent_get()) {
      printf(MSG_CONFIG_READINGIN_S, list_name);
      printf("\n");
   }

   sge_status_set_type(STATUS_DOTS);
   for (const ocs::tom::ConstElement<ocs::tom::ST> first_direntry : *first_direnties) {
      const char *first_entry_string = first_direntry.get<ST_name>();

      str_path.clear();
      ocs::uti::sprintf_append(str_path, "%s/%s", first_dir.c_str(), first_entry_string);
      if (!sge_is_directory(str_path.c_str())) {
         ERROR(MSG_CONFIG_NODIRECTORY_S, str_path.c_str());
         break;
      }
   
      std::string second_dir;
      ocs::uti::sprintf_assign(second_dir, SFN "/" SFN, first_dir.c_str(), first_entry_string);
      const auto second_direnties = ocs_get_dirents(second_dir.c_str());
      for (const ocs::tom::ConstElement<ocs::tom::ST> second_direntry : *second_direnties) {
         const char *second_entry_string = second_direntry.get<ST_name>();

         str_path.clear();
         ocs::uti::sprintf_append(str_path, "%s/%s/%s", first_dir.c_str(), first_entry_string, second_entry_string);
         if (!sge_is_directory(str_path.c_str())) {
            ERROR(MSG_CONFIG_NODIRECTORY_S, str_path.c_str());
            break;
         } 

         std::string third_dir;
         ocs::uti::sprintf_assign(third_dir, SFN "/" SFN, second_dir.c_str(), second_entry_string);
         const auto third_direnties = ocs_get_dirents(third_dir.c_str());
         for (const ocs::tom::ConstElement<ocs::tom::ST> third_direntry : *third_direnties) {
            std::string fourth_dir;
            std::string job_id_string;
            uint32_t job_id, ja_task_id;
            int all_finished;

            sge_status_next_turn();
            // the startup progress of sge_qmaster counts every job directory (CS-3623)
            ocs_startup_progress_tick();
            ocs::uti::sprintf_assign(fourth_dir, SFN "/" SFN, third_dir.c_str(), third_direntry.get<ST_name>());
            ocs::uti::sprintf_assign(job_id_string, SFN SFN SFN, first_direntry.get<ST_name>(),
                                     second_direntry.get<ST_name>(), third_direntry.get<ST_name>());
            // the array task id follows the job id after a '.'
            // strict (CS-3464): an entry whose job id part is no number is skipped with a warning; strtol() made it
            // job 0 or cut an overflow to another job's id, and from_chars() took "5x" as task 5 - such an entry
            // was skipped further down only because its name differed from the job's directory
            ocs::uti::Tokenizer tok{job_id_string, "."};
            const auto job_id_token = tok.next();
            job_id = 0;
            if (!job_id_token || !ocs::uti::parse_number(*job_id_token, job_id)) {
               WARNING(MSG_SPOOLCLASSIC_NOJOBDIR_S, fourth_dir.c_str());
               continue;
            }
            ja_task_id = 0;
            if (const auto ja_task_id_token = tok.next()) {
               // a task id that is no number stays 0, the entry then differs from the job's directory below
               std::ignore = ocs::uti::parse_number(*ja_task_id_token, ja_task_id);
            }
            const auto job_dir = sge_get_file_path(JOB_SPOOL_DIR, FORMAT_DEFAULT, flags, job_id, ja_task_id, nullptr);

            /* check directory name */
            if (fourth_dir != job_dir) {
               fprintf(stderr, "%s %s\n", fourth_dir.c_str(), job_dir.c_str());
               DPRINTF("Invalid directory " SFN "\n", fourth_dir.c_str());
               continue;
            }

            /* read job; it is handed over to a job list below */
            auto job = job_create_from_file(job_id, ja_task_id, flags);
            if (!job) {
               // at the startup of sge_qmaster the removal waits until it has verified that it may start (CS-3623)
               if (!ocs::spool::startup_defer([job_id] { job_remove_script_file(job_id); })) {
                  job_remove_script_file(job_id);
               }
               continue;
            }

            /* check for scriptfile before adding job */
            all_finished = 1;
            for (const ocs::tom::ConstElement<ocs::tom::JAT> ja_task : job->get<JB_ja_tasks>()) {
               if (ja_task.get<JAT_status>() != JFINISHED) {
                  all_finished = 0;
                  break;
               }
            }
            if (check && !all_finished && job->get<JB_script_file>()) {
               SGE_STRUCT_STAT stat_buffer;

               const auto script_file = sge_get_file_path(JOB_SCRIPT_FILE, FORMAT_DEFAULT, flags, job_id, 0, nullptr);
               if (SGE_STAT(script_file.c_str(), &stat_buffer)) {
                  ERROR(MSG_CONFIG_CANTFINDSCRIPTFILE_U, job->get<JB_job_number>());
                  // whether the job is spooled as one file needs the job, the removal itself does not; at the startup
                  // of sge_qmaster it waits until the qmaster has verified that it may start (CS-3623)
                  const bool one_file = job_is_spooled_as_one_file(job.get(), job_id, 0,
                                                                   ocs::DataStore::master_list<SGE_TYPE_PE>(),
                                                                   SPOOL_DEFAULT) != 0;
                  if (!ocs::spool::startup_defer([job_id, one_file] {
                         ocs_job_remove_spool_dir(job_id, 0, SPOOL_DEFAULT, one_file);
                      })) {
                     ocs_job_remove_spool_dir(job_id, 0, SPOOL_DEFAULT, one_file);
                  }
                  continue;
               }
            }  
 
            /* check if filename has same name which is stored job id */
            if (job->get<JB_job_number>() != job_id) {
               ERROR(MSG_CONFIG_JOBFILEXHASWRONGFILENAMEDELETING_U, job_id);
               // no job with this number is in the master job list, as job_remove_spool_file() would find; at the
               // startup of sge_qmaster the removal waits until it has verified that it may start (CS-3623)
               const bool one_file = job_is_spooled_as_one_file(ocs::tom::ConstElement<ocs::tom::JB>{}, job_id, 0,
                                                                ocs::DataStore::master_list<SGE_TYPE_PE>(),
                                                                flags) != 0;
               if (!ocs::spool::startup_defer([job_id, one_file, flags] {
                      ocs_job_remove_spool_dir(job_id, 0, flags, one_file);
                   })) {
                  ocs_job_remove_spool_dir(job_id, 0, flags, one_file);
               }
               /* 
                * script is not deleted here, 
                * since it may belong to a valid job 
                */
            } 

            if (init_function) {
               init_function(job.get());
            }

            job->set<JB_jid_successor_list>(nullptr);
            // the job counters are set by qmaster after reading all jobs (CS-3174)
            job_list_add_job(job_list, list_name, ocs::tom::Element<ocs::tom::JB>::from_typed(job.release()), 0);
         }
      }
   } 

   if (*job_list) {
      sge_status_end_turn();
   }      

   DRETURN(0);
}
