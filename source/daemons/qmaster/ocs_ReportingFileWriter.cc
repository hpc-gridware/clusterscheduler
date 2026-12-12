/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief The writers behind the accounting, reporting and monitoring files
 */

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <unistd.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_strerror.h"
#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/sge_usage.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "ocs_ReportingFileWriter.h"
#include "ocs_JsonAccountingFileWriter.h"
#include "ocs_JsonReportingFileWriter.h"
#include "ocs_MonitoringFileWriter.h"
#include "sge_reporting_qmaster.h"
#include "sge_rusage.h"

#include "msg_qmaster.h"
#include "msg_common.h"
#include "sge_string.h"
#include "sge_spool.h"
#include "sgeobj/sge_answer.h"

namespace ocs {
   // static attributes
   std::array<ReportingFileWriter *, ReportingFileWriter::NUM_WRITERS> ReportingFileWriter::writers;

   // configuration parameters
   std::string ReportingFileWriter::reporting_params;
   std::vector<std::pair<std::string, std::string>> ReportingFileWriter::usage_pattern_list;
   std::vector<std::string> ReportingFileWriter::online_usage_vars;
   bool ReportingFileWriter::sync_write = false;

   // Lock order (CS-3509): LOCK_GLOBAL -> writer_mutex -> buffer_mutex -> config_mutex -> LOCK_MASTER_CONF.
   // A thread may take a lock further right while holding one further left, never the other way round:
   // - Worker threads call the static create_*_records() functions while they hold LOCK_GLOBAL (often for
   //   writing), so nothing that runs under writer_mutex, buffer_mutex or config_mutex may acquire LOCK_GLOBAL.
   //   Data that needs LOCK_GLOBAL, like the share tree for the sharelog, is collected before writer_mutex is
   //   taken (see trigger_all()).
   // - The writing functions loop over all writers under writer_mutex, and the writers then lock their
   //   buffer_mutex and may read the configuration parameters under config_mutex.
   // - The mconf_get_*() functions take LOCK_MASTER_CONF; they may be called under any of the mutexes.
   // - Timed events (te_*()) must not be added or deleted under these mutexes: the timer thread calls
   //   reporting_trigger_handler() -> trigger_all(), which takes writer_mutex.

   // protecting the writers array
   pthread_mutex_t ReportingFileWriter::writer_mutex = PTHREAD_MUTEX_INITIALIZER;
   std::string ReportingFileWriter::writer_mutex_name = "reporting_writer_mutex";
   // protecting the configuration parameters
   pthread_mutex_t ReportingFileWriter::config_mutex = PTHREAD_MUTEX_INITIALIZER;
   std::string ReportingFileWriter::config_mutex_name = "reporting_config_mutex";

   /**
    * @brief initialize all configured writers and make them read their configuration from the
    * reporting params (@see ReportingFileWriter::update_config())
    */
   void ReportingFileWriter::initialize() {
      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      // create the Writers
      if (mconf_get_old_accounting()) {
         writers[CLASSIC_ACCOUNTING] = new ClassicAccountingFileWriter;
      } else {
         writers[JSON_ACCOUNTING] = new JsonAccountingFileWriter;
      }
      if (mconf_get_do_reporting()) {
         if (mconf_get_old_reporting()) {
            writers[CLASSIC_REPORTING] = new ClassicReportingFileWriter;
         } else {
            writers[JSON_REPORTING] = new JsonReportingFileWriter;
         }
      }

      if (mconf_get_do_monitoring()) {
         writers[JSON_MONITORING] = new MonitoringFileWriter;
      }
      writer_lock.unlock();

      // make Writers read their configuration
      update_config_all();
   }

   /** @brief Shut down all writers: delete every writer, which flushes and closes it */
   void ReportingFileWriter::shutdown() {
      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (int i = 0; i < NUM_WRITERS; i++) {
         if (writers[i] != nullptr) {
            delete writers[i];
            writers[i] = nullptr;
         }
      }
      writer_lock.unlock();
   }

   /**
    * @brief Flush every writer now
    *
    * Triggers flushing data to file for all configured writers;
    * the writers decide if they actually need to flush data.
    *
    * @return true when all of them succeeded, else false
    */
   bool ReportingFileWriter::flush_all() {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->flush()) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }

   /**
    * @brief Trigger the periodic actions of all configured writers
    *
    * Triggers actions of all configured writers, e.g.
    * - writing of the sharelog
    * - flushing of data
    *
    * The share tree snapshot for the sharelog needs `LOCK_GLOBAL`, which must not be acquired while
    * writer_mutex is held (CS-3509, see the lock order at the mutex definitions). So this works in three steps:
    * ask every writer under writer_mutex whether a snapshot is due, render the due snapshots without
    * writer_mutex, then hand them to the writers and run their other periodic actions under writer_mutex again.
    * A writer replaced in between gets the snapshot of its slot, which has the same format; a writer whose
    * snapshot is still due afterwards returns a trigger time in the past and is served on the next call.
    * Records that worker threads write while the snapshot is rendered may precede the sharelog lines in the
    * file, although their time stamps are later.
    *
    * @param monitor monitor is used for recording the time required for acquiring a lock
    * (for writing the sharelog)
    * @return timestamp of the next trigger operation
    */
   uint64_t ReportingFileWriter::trigger_all(monitoring_t *monitor) {
      const uint64_t now = sge_get_gmt64();

      // which writers want a share tree snapshot
      std::array<SharelogRenderer, NUM_WRITERS> renderers{};
      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (size_t i = 0; i < NUM_WRITERS; i++) {
         if (writers[i] != nullptr) {
            renderers[i] = writers[i]->get_due_sharelog_renderer(now);
         }
      }
      writer_lock.unlock();

      // render the snapshots without writer_mutex; the renderers take LOCK_GLOBAL for reading
      std::array<std::optional<std::string>, NUM_WRITERS> sharelogs{};
      for (size_t i = 0; i < NUM_WRITERS; i++) {
         if (renderers[i] != nullptr) {
            sharelogs[i] = renderers[i](monitor);
         }
      }

      // hand out the snapshots and run the other periodic actions, e.g. flushing
      uint64_t next_trigger = std::numeric_limits<uint64_t>::max();
      writer_lock.lock();
      for (size_t i = 0; i < NUM_WRITERS; i++) {
         auto *w = writers[i];
         if (w != nullptr) {
            if (sharelogs[i].has_value()) {
               w->add_sharelog(*sharelogs[i], now);
            }
            uint64_t next = w->trigger(monitor);
            if (next < next_trigger) {
               next_trigger = next;
            }
         }
      }
      writer_lock.unlock();

      return next_trigger;
   }

   /**
    * @brief Re-read the reporting configuration into every writer
    *
    * If the reporting_params were changed
    * - creates newly enabled writers
    * - removes the no longer necessary writers
    * - makes all configured writers read their configuration from the reporting_params
    */
   void ReportingFileWriter::update_config_all() {
      bool config_changed = false;
      const std::string current_reporting_params = mconf_get_reporting_params().value_or(std::string{});

      // check if the config has changed and update it
      ocs::uti::ScopedMutex config_lock(config_mutex_name.c_str(), &config_mutex);
      if (current_reporting_params != reporting_params) {
         config_changed = true;
         reporting_params = current_reporting_params;
      }
      config_lock.unlock();

      if (config_changed) {
         // if we switched accounting type, update the writers
         ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
         if (mconf_get_old_accounting()) {
            // we might have switched accounting type to classic
            if (writers[CLASSIC_ACCOUNTING] == nullptr) {
               writers[CLASSIC_ACCOUNTING] = new ClassicAccountingFileWriter;
            }
            if (writers[JSON_ACCOUNTING] != nullptr) {
               delete writers[JSON_ACCOUNTING];
               writers[JSON_ACCOUNTING] = nullptr;
            }
         } else {
            // we might have switched accounting type to json
            if (writers[JSON_ACCOUNTING] == nullptr) {
               writers[JSON_ACCOUNTING] = new JsonAccountingFileWriter;
            }
            if (writers[CLASSIC_ACCOUNTING] != nullptr) {
               delete writers[CLASSIC_ACCOUNTING];
               writers[CLASSIC_ACCOUNTING] = nullptr;
            }
         }

         if (mconf_get_do_reporting()) {
            if (mconf_get_old_reporting()) {
               if (writers[CLASSIC_REPORTING] == nullptr) {
                  // reporting has been enabled
                  writers[CLASSIC_REPORTING] = new ClassicReportingFileWriter;
               }
               if (writers[JSON_REPORTING] != nullptr) {
                  // reporting has been disabled
                  delete writers[JSON_REPORTING];
                  writers[JSON_REPORTING] = nullptr;
               }
            } else {
               if (writers[JSON_REPORTING] == nullptr) {
                  // reporting has been enabled
                  writers[JSON_REPORTING] = new JsonReportingFileWriter;
               }
               if (writers[CLASSIC_REPORTING] != nullptr) {
                  // reporting has been disabled
                  delete writers[CLASSIC_REPORTING];
                  writers[CLASSIC_REPORTING] = nullptr;
               }
            }
         } else {
            if (writers[CLASSIC_REPORTING] != nullptr) {
               // reporting has been disabled
               delete writers[CLASSIC_REPORTING];
               writers[CLASSIC_REPORTING] = nullptr;
            }
            if (writers[JSON_REPORTING] != nullptr) {
               // reporting has been disabled
               delete writers[JSON_REPORTING];
               writers[JSON_REPORTING] = nullptr;
            }
         }

         if (mconf_get_do_monitoring()) {
            if (writers[JSON_MONITORING] == nullptr) {
               writers[JSON_MONITORING] = new MonitoringFileWriter;
            }
         } else {
            if (writers[JSON_MONITORING] != nullptr) {
               delete writers[JSON_MONITORING];
               writers[JSON_MONITORING] = nullptr;
            }
         }
         writer_lock.unlock();

         // usage patterns for accounting
         std::vector<std::pair<std::string, std::string>> new_usage_pattern_list = mconf_get_usage_patterns();
         config_lock.lock();
         usage_pattern_list = std::move(new_usage_pattern_list);
         config_lock.unlock();

         // online_usage variables
         std::vector<std::string> new_online_usage_vars = mconf_get_online_usage_vars();
         config_lock.lock();
         online_usage_vars = std::move(new_online_usage_vars);
         config_lock.unlock();

         // sync_write flag - fsync accounting/reporting/monitoring files before close
         bool new_sync_write = mconf_get_reporting_sync_write();
         config_lock.lock();
         sync_write = new_sync_write;
         config_lock.unlock();

         // now configure all active Writers; under writer_mutex, as the timer thread reads their state in
         // trigger_all()
         writer_lock.lock();
         for (auto w: writers) {
            if (w != nullptr) {
               w->update_config();
            }
         }
         writer_lock.unlock();

         // delete the existing timer and set up a new immediate one
         // which will update the next trigger time
         reporting_reinitialize_timed_event();
      }
   }

   // the following static methods are wrappers calling the object methods for every writer
   /** @brief Offer a job that has just been submitted to every writer
    * @param answer_list receives error messages
    * @param job the job (`JB`)
    * @return true on success
    */
   bool
   ReportingFileWriter::create_new_job_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                               const ocs::tom::ConstElement<ocs::tom::JB> job) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_new_job_record(answer_list, job)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer a change in a job's life: submitted, started, deleted, finished
    * @param answer_list receives error messages
    * @param event_time when it happened
    * @param type which change it was
    * @param user who caused it
    * @param host the host it happened on
    * @param job_report the job report the execution host sent
    * @param job the job (`JB`)
    * @param ja_task the array task
    * @param pe_task the PE task
    * @param message a description of what happened
    * @return true on success
    */
   bool ReportingFileWriter::create_job_logs(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint64_t event_time,
                                             const job_log_t type, const char *user, const char *host,
                                             const ocs::tom::ConstElement<ocs::tom::JR> job_report,
                                             const ocs::tom::ConstElement<ocs::tom::JB> job,
                                             const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                             const ocs::tom::ConstElement<ocs::tom::PET> pe_task,
                                             const char *message) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr &&
             !w->create_job_log(answer_list, event_time, type, user, host, job_report, job, ja_task, pe_task,
                                message)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer a finished job, or an intermediate record for one still running to every writer
    * @param answer_list receives error messages
    * @param job_report the job report the execution host sent
    * @param job the job (`JB`)
    * @param ja_task the array task
    * @param intermediate whether this is an interim record for a job that is still running
    * @return true on success
    */
   bool ReportingFileWriter::create_acct_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                 const ocs::tom::Element<ocs::tom::JR> job_report,
                                                 const ocs::tom::Element<ocs::tom::JB> job,
                                                 const ocs::tom::Element<ocs::tom::JAT> ja_task,
                                                 const bool intermediate) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_acct_record(answer_list, job_report, job, ja_task, intermediate)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer the usage of a job that is still running to every writer
    *
    * Each writer decides whether to emit a record. Only the JSON reporting
    * writer overrides this virtual; the classic reporting writer and the
    * accounting writers keep the no-op default.
    *
    * `aggregate_pe_tasks` is honoured only when pe_task is null and signals
    * that the writer should sum scaled usage across the ja_task's pe_tasks
    * (the same convention `sge_write_rusage` follows for `accounting_summary`).
    *
    * @param answer_list receives error messages
    * @param job_report the job report the execution host sent (`JR`)
    * @param job the job (`JB`)
    * @param ja_task the array task (`JAT`)
    * @param pe_task the PE task (`PET`), or an empty handle
    * @param aggregate_pe_tasks whether the PE tasks are summed rather than reported individually
    * @return true on success
    *
    * @see create_online_usage_record()
    * @see is_online_usage_required()
    */
   bool
   ReportingFileWriter::create_online_usage_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                    const ocs::tom::ConstElement<ocs::tom::JR> job_report,
                                                    const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                    const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                                    const ocs::tom::ConstElement<ocs::tom::PET> pe_task,
                                                    const bool aggregate_pe_tasks) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr &&
             !w->create_online_usage_record(answer_list, job_report, job, ja_task, pe_task, aggregate_pe_tasks)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /**
    * @brief Does the configuration ask for usage of running jobs?
    *
    * True iff `reporting_params=online_usage=...` is configured with at
    * least one variable. Callers use this as a fast gate before invoking
    * the dispatcher on every job report from sge_execd, so feature-off
    * configurations pay only a single mutex'd vector-empty check per JR.
    *
    * @return true when online usage has to be collected
    * @see create_online_usage_records()
    */
   bool ReportingFileWriter::is_online_usage_required() {
      bool required;

      ocs::uti::ScopedMutex config_lock(config_mutex_name.c_str(), &config_mutex);
      required = !online_usage_vars.empty();
      config_lock.unlock();

      return required;
   }

   /** @brief Offer an execution host and its load values to every writer
    * @param answer_list receives error messages
    * @param host the host it happened on
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool ReportingFileWriter::create_host_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                 const ocs::tom::ConstElement<ocs::tom::EH> host,
                                                 const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_host_record(answer_list, host, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer the consumables a job took from a host to every writer
    * @param answer_list receives error messages
    * @param host the host it happened on
    * @param job the job (`JB`)
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool
   ReportingFileWriter::create_host_consumable_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                       const ocs::tom::ConstElement<ocs::tom::EH> host,
                                                       const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                       const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_host_consumable_record(answer_list, host, job, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer a queue instance and its state to every writer
    * @param answer_list receives error messages
    * @param queue the queue instance (`QU`)
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool ReportingFileWriter::create_queue_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                  const ocs::tom::ConstElement<ocs::tom::QU> queue,
                                                  const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_queue_record(answer_list, queue, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer the consumables a job took from a queue instance to every writer
    * @param answer_list receives error messages
    * @param host the host it happened on
    * @param queue the queue instance (`QU`)
    * @param job the job (`JB`)
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool ReportingFileWriter::create_queue_consumable_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                             const ocs::tom::ConstElement<ocs::tom::EH> host,
                                                             const ocs::tom::ConstElement<ocs::tom::QU> queue,
                                                             const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                             const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_queue_consumable_record(answer_list, host, queue, job, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer an advance reservation that has just been created to every writer
    * @param answer_list receives error messages
    * @param ar the advance reservation (`AR`)
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool ReportingFileWriter::create_new_ar_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                   const ocs::tom::ConstElement<ocs::tom::AR> ar,
                                                   const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_new_ar_record(answer_list, ar, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer the attributes of an advance reservation to every writer
    * @param answer_list receives error messages
    * @param ar the advance reservation (`AR`)
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool
   ReportingFileWriter::create_ar_attribute_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                    const ocs::tom::ConstElement<ocs::tom::AR> ar,
                                                    const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_ar_attribute_record(answer_list, ar, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer a change in an advance reservation's state to every writer
    * @param answer_list receives error messages
    * @param ar the advance reservation (`AR`)
    * @param state the state it moved to
    * @param ar_description a description of the change
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool ReportingFileWriter::create_ar_log_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                   const ocs::tom::ConstElement<ocs::tom::AR> ar,
                                                   const ar_state_event_t state, const char *ar_description,
                                                   const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_ar_log_record(answer_list, ar, state, ar_description, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer the accounting record of an advance reservation to every writer
    * @param answer_list receives error messages
    * @param ar the advance reservation (`AR`)
    * @param report_time the time to stamp the record with
    * @return true on success
    */
   bool ReportingFileWriter::create_ar_acct_records(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                    const ocs::tom::ConstElement<ocs::tom::AR> ar,
                                                    const uint64_t report_time) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_ar_acct_record(answer_list, ar, report_time)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }


   /** @brief Offer a monitoring snapshot to every writer
    * @param json_data the snapshot, already rendered as JSON
    * @return true on success
    */
   bool ReportingFileWriter::create_monitoring_records(const char *json_data) {
      bool ret = true;

      ocs::uti::ScopedMutex writer_lock(writer_mutex_name.c_str(), &writer_mutex);
      for (auto w: writers) {
         if (w != nullptr && !w->create_monitoring_record(json_data)) {
            ret = false;
         }
      }
      writer_lock.unlock();

      return ret;
   }

   // object methods

   /**
    * @brief Checks if it is necessary to write an intermediate accounting record for the given ja_task or pe_task
    *
    * An intermediate accounting record is written
    *    - reporting is activated at all.
    *    - when the first usage record for a job is received after midnight.
    *    - the job hasn't just started some seconds before midnight.
    *      This is an optimization to limit the number of intermediate
    *      accounting records in throughput clusters with short job runtimes.
    *      The minimum runtime required for an intermediate record to be written
    *      is defined in INTERMEDIATE_MIN_RUNTIME.
    *
    * A further optimization has been done: To reduce the overhead caused by
    * this function (called with every job report), the check will only be done
    * in a time window starting at midnight. The length of the time window is
    * defined in INTERMEDIATE_ACCT_WINDOW.
    *
    * @note For debugging this feature set the define TEST_INTERMEDIATE_HOURLY - see below.
    *       This will write intermediate accounting records not only daily,
    *       but every hour.
    *
    * @param job the job (`JB`)
    * @param ja_task the array task (`JAT`)
    * @param pe_task the PE task (`PET`), or an empty handle for the array task itself
    * @return true, if writing of an intermediate accounting record is required, else false
    */
#if 0
#define TEST_INTERMEDIATE_HOURLY
#endif
   bool ReportingFileWriter::is_intermediate_acct_required(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                           const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                                           const ocs::tom::ConstElement<ocs::tom::PET> pe_task) {
      DENTER(TOP_LAYER);

      // Valid input data?
      if (job == nullptr || ja_task == nullptr) {
         /* @todo I18N */
         WARNING("reporting_is_intermediate_acct_required: invalid input data\n");
#if defined (ENABLE_DEBUG_CHECKS)
         abort();
#endif
         DRETURN(false);
      }

      // If reporting isn't active, we needn't write intermediate usage.
      if (!mconf_get_do_reporting()) {
         DRETURN(false);
      }

      time_t last_intermediate, now, start_time;
      struct tm tm_last_intermediate{}, tm_now{};

      // Optimization: Only do the following actions "shortly after midnight".
      now = time(nullptr);
      localtime_r(&now, &tm_now);
      if (
#if not defined(TEST_INTERMEDIATE_HOURLY) // For development and debugging: Write intermediate data every hour.
         tm_now.tm_hour != 0 ||
#endif
         tm_now.tm_min > INTERMEDIATE_ACCT_WINDOW) {
         DRETURN(false);
      }

       // Optimization: Do not write intermediate usage for jobs that just
       // "started a short time before".
      if (pe_task != nullptr) {
         start_time = sge_gmt64_to_time_t(pe_task.get<PET_start_time>());
      } else {
         start_time = sge_gmt64_to_time_t(ja_task.get<JAT_start_time>());
      }

      if ((now - start_time) < (INTERMEDIATE_MIN_RUNTIME + tm_now.tm_min * 60 + tm_now.tm_sec)) {
         DRETURN(false);
      }

       // Try to read time of an earlier intermediate report.
       // If no intermediate report has been written so far, use the job's / pe task's start time.
      if (pe_task != nullptr) {
         last_intermediate = sge_gmt64_to_time_t(
                 usage_list_get_ulong64_usage(pe_task.get<PET_reported_usage>(), LAST_INTERMEDIATE, 0));
      } else {
         last_intermediate = sge_gmt64_to_time_t(
                 usage_list_get_ulong64_usage(ja_task.get<JAT_reported_usage_list>(), LAST_INTERMEDIATE, 0));
      }
      if (last_intermediate == 0) {
         last_intermediate = start_time;
      }

      // Compare the day portion of last_intermediate vs. current time.
      // If the day (in hourly debug mode: the hour) changed, we have to write an intermediate report.
      bool ret = false;
      localtime_r(&last_intermediate, &tm_last_intermediate);
      if (
#if defined(TEST_INTERMEDIATE_HOURLY) /* for development and debugging: write intermediate data every hour */
          tm_last_intermediate.tm_hour < tm_now.tm_hour ||
#endif
          tm_last_intermediate.tm_yday < tm_now.tm_yday || tm_last_intermediate.tm_year < tm_now.tm_year) {
         char timebuffer[100];
         DSTRING_STATIC(buffer_dstring, 100);
         INFO(MSG_REPORTING_INTERMEDIATE_SS,
              job_get_key(job.get<JB_job_number>(), ja_task.get<JAT_task_number>(),
                          pe_task != nullptr ? pe_task.get<PET_id>() : nullptr, &buffer_dstring),
              asctime_r(&tm_now, timebuffer));
         ret = true;
      }

      DRETURN(ret);
   }


   /**
    * @brief Write what is buffered out to the file
    *
    * If there is data to write then flush it to file.
    * If the file does not yet exist then a comment containing the OCS version
    * is written to the head of the file.
    * If the reporting_params sub-option sync_write is enabled (CS-2411), the
    * file is fsync'd before close to prevent NFSv3 "Stale file handle" errors
    * on the closing syscall when the file is rotated/deleted by another host.
    * Possible file IO errors are logged to the messages file.
    *
    * @return true on success, false on error
    */
   bool ReportingFileWriter::flush() {
      DENTER(TOP_LAYER);

      bool ret = true;

      ocs::uti::ScopedMutex buffer_lock(typeid(*this).name(), &buffer_mutex);

      /* do we have anything to write? */
      size_t size = buffer.length();
      if (size > 0) {
         bool write_comment = false;

         /* Single non-throwing syscall avoids a race where the file could vanish between
          * an exists() check and a follow-up is_empty() call (the latter would throw and
          * terminate sge_qmaster). file_size() reports the missing-file case via ec; the
          * fopen("a") below recreates the file if needed.
          */
         std::error_code ec;
         auto size_on_disk = std::filesystem::file_size(filename, ec);
         if (ec || size_on_disk == 0) {
            if (write_comment_header) {
               write_comment = true;
            }
         }

         // snapshot the sync_write flag once per flush so the whole cycle is consistent
         ocs::uti::ScopedMutex config_lock(config_mutex_name.c_str(), &config_mutex);
         bool do_sync = sync_write;
         config_lock.unlock();

         FILE *fp = fopen(filename.c_str(), "a");
         if (fp == nullptr) {
            ERROR(MSG_ERROROPENINGFILEFORWRITING_SS, filename.c_str(), ocs_strerror(errno));
            ret = false;
         }

         /* write comment if necessary */
         if (ret && write_comment) {
            DSTRING_STATIC(version_dstring, MAX_STRING_SIZE);
            const char *version_string = feature_get_product_name(FS_VERSION, &version_dstring);
            if (sge_spoolmsg_write(fp, COMMENT_CHAR, version_string) != 0) {
               ERROR(MSG_ERRORWRITINGFILE_SS, filename.c_str(), ocs_strerror(errno));
               ret = false;
            }
         }

         /* write data */
         if (ret) {
            if (fwrite(buffer.data(), 1, size, fp) != size) {
               ERROR(MSG_ERRORWRITINGFILE_SS, filename.c_str(), ocs_strerror(errno));
               ret = false;
            }
         }

         /* push stdio buffers to the kernel before we optionally fsync */
         if (ret && fflush(fp) != 0) {
            ERROR(MSG_ERRORFLUSHINGFILE_SS, filename.c_str(), ocs_strerror(errno));
            ret = false;
         }

         /* force durability before close - avoids stale-handle errors on NFSv3
          * when the file is rotated/deleted by another host between our writes
          * and our close. See CS-2411.
          */
         if (ret && do_sync && fsync(fileno(fp)) != 0) {
            ERROR(MSG_ERRORFSYNCINGFILE_SS, filename.c_str(), ocs_strerror(errno));
            ret = false;
         }

         /* close file even on error, to avoid fd leaks */
         if (fp != nullptr && fclose(fp) != 0) {
            ERROR(MSG_ERRORCLOSINGFILE_SS, filename.c_str(), ocs_strerror(errno));
            ret = false;
         }

         /* clear the buffer. We do this regardless of the result of
          * the writing command. Otherwise, if writing the report file failed
          * over a longer time period, the reporting buffer could grow endlessly.
          */
         buffer.clear();
      }

      buffer_lock.unlock();

      DRETURN(ret);
   }

   /**
    * Trigger function of the ReportingFileWriter base class.
    * It flushes the cached accounting/reporting data to file
    * in the configured interval (reporting_params accounting_flush_time or flush_time).
    *
    * @param monitor not used here but trigger functions of derived classes need it
    * @return the timestamp of the next flush time
    */
   uint64_t ReportingFileWriter::trigger(monitoring_t *monitor) {
      // trigger for flushing the data are the same for all accounting/reporting classes
      uint64_t now = sge_get_gmt64();
      if (next_flush_time <= now) {
         flush();
         next_flush_time = now + config_flush_time;
      }

      return next_flush_time;
   }

   /** @brief Re-read the reporting configuration into this writer */
   void ReportingFileWriter::update_config() {
      // if the flush_time changed, need to re-calculate the next_flush_time
      auto new_config_flush_time = sge_gmt32_to_gmt64(mconf_get_reporting_flush_time());
      update_config_flush_time(new_config_flush_time);
   }

/** @brief Change how often this writer flushes
 * @param new_flush_time the new interval
 */
   void ReportingFileWriter::update_config_flush_time(uint64_t new_flush_time) {
      if (new_flush_time != config_flush_time) {
         if (next_flush_time != 0) {
            next_flush_time = next_flush_time - config_flush_time + new_flush_time;
         }
         config_flush_time = new_flush_time;
      }
   }
} // namespace ocs
