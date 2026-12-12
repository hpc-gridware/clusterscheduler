/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Writing job scripts before the global lock is taken (CS-3388)
 */

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <unordered_set>
#include <vector>

#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_STU.h"

#include "spool/sge_dirent.h"
#include "spool/sge_spooling.h"

#include "ocs_JobScriptPrewrite.h"
#include "sge_job_qmaster.h"
#include "msg_qmaster.h"

/** @brief The prefix of the spooling key of a job script, as ocs_jobscript_key_append() builds it */
static constexpr const char *JOBSCRIPT_KEY_PREFIX = "JOBSCRIPT:";

/**
 * @brief Read a job number from a string of decimal digits
 *
 * @param str the string, e.g. a file name in `job_scripts` or the part of a spooling key after the prefix
 * @param job_number receives the number on success
 * @return true if the string is a job number: digits only, not empty, greater than 0 and within 32 bit
 */
static bool
ocs_parse_job_number(const char *str, uint32_t *job_number) {
   DENTER(TOP_LAYER);

   if (str == nullptr || *str == '\0') {
      DRETURN(false);
   }
   for (const char *c = str; *c != '\0'; ++c) {
      if (!isdigit(static_cast<unsigned char>(*c))) {
         DRETURN(false);
      }
   }
   // strict (CS-3464): unified on parse_number(), same result as strtoull() with the errno and range check
   uint32_t value = 0;
   if (!ocs::uti::parse_number(str, value) || value == 0) {
      DRETURN(false);
   }
   *job_number = value;
   DRETURN(true);
}

/**
 * @brief The script file name qmaster gives the script of a job, `job_scripts/<job number>`
 *
 * The same name sge_job_verify_adjust() sets as `JB_exec_file`.
 *
 * @param job_number the job number
 * @return the file name
 */
static std::string
ocs_job_script_file_name(const uint32_t job_number) {
   return std::string(EXEC_DIR) + "/" + std::to_string(job_number);
}

/**
 * @brief Write the scripts of the jobs a request submits, before the global lock is taken
 *
 * Walks the ADD tasks of jobs in the packet. For every job that qualifies (see is_candidate()) it hands out a job
 * number and writes the script under that number in a spooling transaction of its own, and records both with the
 * task. The job itself keeps job number 0 and gets its number under the lock from claim(). A number is recorded
 * also when its script cannot be written, so that the job gets it all the same; a number that no job gets is given
 * back by remove_unused().
 *
 * After the job numbers started over with 1 for the first time since qmaster start, no script is written before the
 * lock any more until the next qmaster start: a job that is still there may hold a number then, and its script would
 * be overwritten before the lock could tell. No number is handed out then (ocs_get_fresh_job_number()), the numbers
 * and the scripts come from the add under the lock.
 *
 * @param packet the request; only GDI requests are looked at
 */
void
ocs::JobScriptPrewrite::write(ocs::gdi::Packet *packet) {
   DENTER(TOP_LAYER);

   if (packet == nullptr || packet->request_type != PACKET_GDI_REQUEST) {
      DRETURN_VOID;
   }

   // this runs outside the exception net of the GDI tasks: an exception stops the writing, the jobs left are
   // handled under the lock, the scripts written so far are removed after the request unless their jobs are added
   try {
      for (auto *task : packet->tasks) {
         if (task->command != ocs::gdi::Command::ADD || task->target != ocs::gdi::Target::JB_LIST ||
             task->data_list == nullptr) {
            continue;
         }

         // the request data is structure checked by the listener (CS-3125): a JB_LIST add carries JB
         for (const auto job : ocs::tom::List<ocs::tom::JB>(task->data_list)) {
            if (!is_candidate(job)) {
               continue;
            }

            // a number no job can hold, or none at all once the numbers started over
            const uint32_t job_number = ocs_get_fresh_job_number();
            if (job_number == 0) {
               DPRINTF("job numbers started over, job scripts are written under the global lock\n");
               DRETURN_VOID;
            }

            // recorded before the writing: should it fail or throw, the job gets the number all the same
            task->prewritten_scripts.push_back({job.raw(), job_number,
                                                ocs::gdi::PrewrittenScript::State::UNWRITTEN});
            if (write_script(job, job_number)) {
               task->prewritten_scripts.back().state = ocs::gdi::PrewrittenScript::State::WRITTEN;
            } else {
               WARNING(MSG_JOB_PREWRITESCRIPTFAILED_U, job_number);
            }
         }
      }
   } catch (const std::exception &e) {
      ERROR(MSG_JOB_PREWRITEEXCEPTION_S, e.what());
   }

   DRETURN_VOID;
}

/**
 * @brief Hand the job number of a script written before the lock to its job
 *
 * Called under the global lock by sge_job_verify_adjust() for a job that has no number yet. A number found in the
 * master job list cannot occur (see write()); should it, the script was overwritten already and is not removed,
 * because it now stands for that job, and the submitted job gets another number and its script is written under
 * the lock. A number whose script could not be written is handed to the job as well; its script is then written
 * under the lock.
 *
 * @param task the task that submits the job, may be nullptr
 * @param job the job as it was submitted (`JB`), identified by its element
 * @param master_job_list the master job list
 * @return the job number, 0 if no number was handed out for this job before the lock
 */
uint32_t
ocs::JobScriptPrewrite::claim(ocs::gdi::Task *task, const ocs::tom::ConstElement<ocs::tom::JB> job,
                              const ocs::tom::ConstList<ocs::tom::JB> master_job_list) {
   DENTER(TOP_LAYER);

   if (task == nullptr || !job) {
      DRETURN(0);
   }

   for (auto &script : task->prewritten_scripts) {
      const bool written = script.state == ocs::gdi::PrewrittenScript::State::WRITTEN;
      if ((!written && script.state != ocs::gdi::PrewrittenScript::State::UNWRITTEN) || script.job != job.raw()) {
         continue;
      }
      if (master_job_list.find_first<JB_job_number>(script.job_number)) {
         CRITICAL(MSG_JOB_PREWRITTENNUMBERINUSE_U, script.job_number);
         script.state = ocs::gdi::PrewrittenScript::State::KEPT;
         DRETURN(0);
      }
      script.state = written ? ocs::gdi::PrewrittenScript::State::CLAIMED
                             : ocs::gdi::PrewrittenScript::State::NUMBER_ONLY;
      DRETURN(script.job_number);
   }

   DRETURN(0);
}

/**
 * @brief Whether the script of a job was written before the lock and handed to the job
 *
 * @param task the task that submits the job, may be nullptr
 * @param job_number the job number
 * @return true if the job add must not write the script again
 */
bool
ocs::JobScriptPrewrite::is_claimed(const ocs::gdi::Task *task, const uint32_t job_number) {
   DENTER(TOP_LAYER);

   if (task == nullptr || job_number == 0) {
      DRETURN(false);
   }
   for (const auto &script : task->prewritten_scripts) {
      if (script.state == ocs::gdi::PrewrittenScript::State::CLAIMED && script.job_number == job_number) {
         DRETURN(true);
      }
   }
   DRETURN(false);
}

/**
 * @brief Record that the job of a script written before the lock was added, so the script stays
 *
 * @param task the task that submits the job, may be nullptr
 * @param job_number the job number
 */
void
ocs::JobScriptPrewrite::set_added(ocs::gdi::Task *task, const uint32_t job_number) {
   DENTER(TOP_LAYER);

   if (task == nullptr || job_number == 0) {
      DRETURN_VOID;
   }
   for (auto &script : task->prewritten_scripts) {
      if (script.state == ocs::gdi::PrewrittenScript::State::CLAIMED && script.job_number == job_number) {
         script.state = ocs::gdi::PrewrittenScript::State::ADDED;
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Remove the scripts written before the lock whose jobs were not added, give back unused numbers
 *
 * Called by the worker thread after it released the global lock. A script whose job got no number (refused before
 * that, e.g. by the structure check or the verification) or got it and was not added after all (refused by the
 * verification or by JSV, turned into a binary job by JSV, not spooled) is removed, each in a spooling transaction
 * of its own. The records of all tasks are emptied.
 *
 * A number that no job got is given back with ocs_release_job_number(), the last one handed out first, so that the
 * numbers stay without a gap as long as no other request drew one meanwhile. Before CS-3388 such a job did not
 * consume a number. A number a job got and kept although the job was refused is not given back, as before CS-3388.
 * The number of a script that cannot be removed is not given back either, the next job would overwrite the script.
 *
 * @param packet the request
 */
void
ocs::JobScriptPrewrite::remove_unused(ocs::gdi::Packet *packet) {
   DENTER(TOP_LAYER);

   if (packet == nullptr || packet->request_type != PACKET_GDI_REQUEST) {
      DRETURN_VOID;
   }

   // newest number first, so that each number given back is the last one handed out
   for (auto task_it = packet->tasks.rbegin(); task_it != packet->tasks.rend(); ++task_it) {
      auto *task = *task_it;
      for (auto script_it = task->prewritten_scripts.rbegin(); script_it != task->prewritten_scripts.rend();
           ++script_it) {
         const auto &script = *script_it;
         // this runs outside the exception net of the GDI tasks; a script that cannot be removed now is removed at
         // the next qmaster start
         try {
            bool unused_number = script.state == ocs::gdi::PrewrittenScript::State::UNWRITTEN;
            if (script.state == ocs::gdi::PrewrittenScript::State::WRITTEN ||
                script.state == ocs::gdi::PrewrittenScript::State::CLAIMED) {
               DPRINTF("removing the script of job " sge_u32 " which was not added\n", script.job_number);
               if (delete_script(script.job_number, true)) {
                  unused_number = script.state == ocs::gdi::PrewrittenScript::State::WRITTEN;
               } else {
                  ERROR(MSG_JOB_PREWRITTENSCRIPTNOTREMOVED_U, script.job_number);
               }
            }
            if (unused_number && ocs_release_job_number(script.job_number)) {
               DPRINTF("job number " sge_u32 " which no job got is given back\n", script.job_number);
            }
         } catch (const std::exception &e) {
            ERROR(MSG_JOB_PREWRITEEXCEPTION_S, e.what());
         }
      }
      task->prewritten_scripts.clear();
   }

   DRETURN_VOID;
}

/**
 * @brief Remove the job scripts that belong to no job, at qmaster start
 *
 * A qmaster that ends between writing the script of a job and spooling the job leaves the script behind. This was
 * possible with classic spooling before, and with every spooling method since the script is written before the
 * lock. Called once at start, after the jobs were read and before the worker threads run.
 *
 * The scripts of classic spooling are the files in `job_scripts`, those of the other methods the spooling keys
 * `JOBSCRIPT:<job number>`.
 */
void
ocs::JobScriptPrewrite::remove_orphans() {
   DENTER(TOP_LAYER);

   // the numbers of the jobs that are there
   std::unordered_set<uint32_t> job_numbers;
   {
      ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_READ);
      for (const auto job : ocs::DataStore::master_list<SGE_TYPE_JOB>()) {
         job_numbers.insert(job.get<JB_job_number>());
      }
   }

   // the numbers of the scripts that are there
   std::vector<uint32_t> script_numbers;
   const char *method = ocs::Bootstrap::get_spooling_method();
   if (method != nullptr && strcmp(method, "classic") == 0) {
      const auto entries = ocs_get_dirents(EXEC_DIR);
      if (entries) {
         for (const auto entry : *entries) {
            uint32_t job_number;
            if (ocs_parse_job_number(entry.get<ST_name>(), &job_number)) {
               script_numbers.push_back(job_number);
            }
         }
      }
   } else {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      ocs::tom::ListData *raw_keys = nullptr;
      const bool read = spool_read_keys(&answer_list, spool_get_default_context(), &raw_keys, JOBSCRIPT_KEY_PREFIX);
      const auto keys = ocs::tom::ListPtr<ocs::tom::STU>::from_typed(raw_keys);
      if (!read) {
         answer_list_output(&answer_list);
         DRETURN_VOID;
      }
      if (keys) {
         const size_t prefix_length = strlen(JOBSCRIPT_KEY_PREFIX);
         for (const auto key : *keys) {
            const char *name = key.get<STU_name>();
            uint32_t job_number;
            if (name != nullptr && strncmp(name, JOBSCRIPT_KEY_PREFIX, prefix_length) == 0 &&
                ocs_parse_job_number(name + prefix_length, &job_number)) {
               script_numbers.push_back(job_number);
            }
         }
      }
   }

   // remove those without a job
   uint32_t removed = 0;
   for (const uint32_t job_number : script_numbers) {
      if (job_numbers.find(job_number) != job_numbers.end()) {
         continue;
      }
      DPRINTF("removing the script of job " sge_u32 " which belongs to no job\n", job_number);
      if (delete_script(job_number, true)) {
         ++removed;
      } else {
         ERROR(MSG_QMASTER_ORPHANSCRIPTNOTREMOVED_U, job_number);
      }
   }
   if (removed > 0) {
      INFO(MSG_QMASTER_ORPHANSCRIPTS_U, removed);
   }

   DRETURN_VOID;
}

/**
 * @brief Whether the script of a submitted job is written before the lock
 *
 * The job must pass the structure check of submitted jobs first, the one the job add makes under the lock: among
 * others it makes sure that the script size is the length of the script, which classic spooling writes, and that
 * the job carries no job number - a number a client sent is never used, such a job is refused under the lock. The
 * job must carry a script (not `-b y`) and must not be a `qsub -w v|p` verification, which adds no job. A job that
 * lacks one of the fields read here (a reduced descriptor) is left to the lock as well.
 *
 * @param job the submitted job (`JB`)
 * @return true if its script is written before the lock
 */
bool
ocs::JobScriptPrewrite::is_candidate(const ocs::tom::Element<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);

   if (!job || !job.has<JB_job_number>() || !job.has<JB_type>() || !job.has<JB_script_file>() ||
       !job.has<JB_script_ptr>() || !job.has<JB_script_size>() || !job.has<JB_exec_file>() ||
       !job.has<JB_verify_suitable_queues>()) {
      DRETURN(false);
   }
   if (job.get<JB_job_number>() != 0) {
      DRETURN(false);
   }
   // nothing a client sent reaches the spooling before the structure check; its messages come again under the lock
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   if (!job_verify_submitted_job(job, &answer_list)) {
      DRETURN(false);
   }
   if (job.get<JB_script_file>() == nullptr || job.get<JB_script_ptr>() == nullptr ||
       JOB_TYPE_IS_BINARY(job.get<JB_type>())) {
      DRETURN(false);
   }
   const uint32_t verify = job.get<JB_verify_suitable_queues>();
   if (verify == JUST_VERIFY || verify == POKE_VERIFY) {
      DRETURN(false);
   }
   DRETURN(true);
}

/**
 * @brief Write the script of a job under a job number, in a spooling transaction of its own
 *
 * The job carries the number and the script file name only while the script is written and gets job number 0 and
 * no file name back afterwards, also when the writing throws. A script that was written in part is removed again.
 *
 * @param job the submitted job (`JB`)
 * @param job_number the job number to write the script under
 * @return true if the script is written
 */
bool
ocs::JobScriptPrewrite::write_script(const ocs::tom::Element<ocs::tom::JB> job, const uint32_t job_number) {
   DENTER(TOP_LAYER);

   const std::string exec_file = ocs_job_script_file_name(job_number);
   job.set<JB_job_number>(job_number);
   job.set<JB_exec_file>(exec_file.c_str());

   // the spooling messages go to the messages file only, as in sge_gdi_add_job()
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   const auto context = spool_get_default_context();
   bool ret = spool_transaction(&answer_list, context, STC_begin);
   if (ret) {
      bool written = false;
      try {
         written = spool_write_script(&answer_list, job_number, job);
      } catch (...) {
         // the job must not keep the number, it would be refused under the lock as one a client sent
         job.set<JB_job_number>(0);
         job.set<JB_exec_file>(nullptr);
         spool_transaction(&answer_list, context, STC_rollback);
         delete_script(job_number, false);
         throw;
      }
      const bool ended = spool_transaction(&answer_list, context, written ? STC_commit : STC_rollback);
      ret = written && ended;
   }
   if (!ret) {
      answer_list_output(&answer_list);
   }

   job.set<JB_job_number>(0);
   job.set<JB_exec_file>(nullptr);

   // a partly written script file of classic spooling is not undone by a rollback; there may be nothing to remove
   if (!ret) {
      delete_script(job_number, false);
   }

   DRETURN(ret);
}

/**
 * @brief Remove the script of a job, in a spooling transaction of its own
 *
 * @param job_number the job number
 * @param report whether a failure is logged
 * @return true if the script is removed
 */
bool
ocs::JobScriptPrewrite::delete_script(const uint32_t job_number, const bool report) {
   DENTER(TOP_LAYER);

   // spool_delete_script() builds the spooling key from the job number and the script file name
   const std::string exec_file = ocs_job_script_file_name(job_number);
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(job_number);
   job->set<JB_exec_file>(exec_file.c_str());

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   const auto context = spool_get_default_context();
   bool ret = spool_transaction(&answer_list, context, STC_begin);
   if (ret) {
      const bool deleted = spool_delete_script(&answer_list, job_number, job.get());
      const bool ended = spool_transaction(&answer_list, context, deleted ? STC_commit : STC_rollback);
      ret = deleted && ended;
   }
   if (!ret && report) {
      answer_list_output(&answer_list);
   }

   DRETURN(ret);
}
