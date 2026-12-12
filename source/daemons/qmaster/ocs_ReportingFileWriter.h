#pragma once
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

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "cull/cull.h"

#include "sgeobj/sge_advance_reservation.h"

#include "uti/sge_bootstrap_files.h"

#include "sge_job_qmaster.h"

namespace ocs {
   /** @brief Base of the accounting, reporting and monitoring file writers
    *
    * Lock order (CS-3509): `LOCK_GLOBAL` -> #writer_mutex -> #buffer_mutex -> #config_mutex -> `LOCK_MASTER_CONF`.
    * A thread may take a lock further right while holding one further left, never the other way round.
    * Worker threads call the static `create_*_records()` functions while they hold `LOCK_GLOBAL`, so no code
    * running under one of these mutexes may acquire `LOCK_GLOBAL`. Data that is only accessible under
    * `LOCK_GLOBAL`, such as the share tree for the sharelog, is collected before #writer_mutex is taken.
    */
   class ReportingFileWriter {
      enum {
         CLASSIC_ACCOUNTING = 0,
         CLASSIC_REPORTING,
         JSON_ACCOUNTING,
         JSON_REPORTING,
         JSON_MONITORING,
         NUM_WRITERS
      };

   private:
      bool write_comment_header;
      // @todo: do we need to use a mutex for accessing all these config values?
      static std::array<ReportingFileWriter *,NUM_WRITERS> writers;
      static pthread_mutex_t writer_mutex;   ///< Guards #writers and the writers' state; see the lock order above
      static std::string writer_mutex_name;
      static std::string reporting_params;

   protected:
      std::string filename;
      std::string buffer;
      pthread_mutex_t buffer_mutex;   ///< Guards #buffer; taken after #writer_mutex, before #config_mutex
      u_long64 config_flush_time;
      u_long64 next_flush_time;
      static std::vector<std::pair<std::string, std::string>> usage_pattern_list;
      static std::vector<std::string> online_usage_vars;
      static bool sync_write;
      static pthread_mutex_t config_mutex;   ///< Guards the configuration; innermost of the writer mutexes
      static std::string config_mutex_name;

   public:
      /** @brief Renders a share tree snapshot in one writer's format
       *
       * Called without any writer mutex held; it takes `LOCK_GLOBAL` for reading itself. Returns the text to append
       * to the writer's buffer, which is empty when there is no share tree.
       */
      using SharelogRenderer = std::string (*)(monitoring_t *monitor);

      explicit ReportingFileWriter(std::string filename, bool do_write_comment_header)
              : write_comment_header(do_write_comment_header), filename(std::move(filename)),
              buffer_mutex(PTHREAD_MUTEX_INITIALIZER), config_flush_time(0), next_flush_time(0) {
      };

      virtual ~ReportingFileWriter() {
         flush();
      }

      // Class methods
      static void initialize();
      static void shutdown();
      static bool flush_all();
      static u_long64 trigger_all(monitoring_t *monitor);
      static void update_config_all();

      static bool
      create_new_job_records(lList **answer_list, const lListElem *job);

      static bool
      create_job_logs(lList **answer_list, u_long64 event_time, job_log_t, const char *user, const char *host,
                      const lListElem *job_report, const lListElem *job, const lListElem *ja_task,
                      const lListElem *pe_task, const char *message);

      static bool
      create_acct_records(lList **answer_list, lListElem *job_report, lListElem *job,
                          lListElem *ja_task, bool intermediate);

      static bool
      create_online_usage_records(lList **answer_list, lListElem *job_report, lListElem *job,
                                  lListElem *ja_task, lListElem *pe_task, bool aggregate_pe_tasks);

      static bool
      is_online_usage_required();

      static bool
      create_host_records(lList **answer_list, const lListElem *host, u_long64 report_time);

      static bool
      create_host_consumable_records(lList **answer_list, const lListElem *host, const lListElem *job,
                                     u_long64 report_time);

      static bool
      create_queue_records(lList **answer_list, const lListElem *queue, u_long64 report_time);

      static bool
      create_queue_consumable_records(lList **answer_list, const lListElem *host, const lListElem *queue,
                                      const lListElem *job, u_long64 report_time);

      static bool
      create_new_ar_records(lList **answer_list, const lListElem *ar, u_long64 report_time);

      static bool
      create_ar_attribute_records(lList **answer_list, const lListElem *ar, u_long64 report_time);

      static bool
      create_ar_log_records(lList **answer_list, const lListElem *ar, ar_state_event_t state,
                            const char *ar_description, u_long64 report_time);

      static bool
      create_ar_acct_records(lList **answer_list, const lListElem *ar, u_long64 report_time);

      static bool
      is_intermediate_acct_required(const lListElem *job, const lListElem *ja_task, const lListElem *pe_task);

      static bool
      create_monitoring_records(const char *json_data);


      // Object methods
      virtual bool flush();
      virtual u_long64 trigger(monitoring_t *monitor);

      /** @brief Tell whether this writer wants a share tree snapshot now
       *
       * Called with #writer_mutex held.
       *
       * @param now the current time
       * @return the function rendering the snapshot in this writer's format, or nullptr when none is due
       */
      [[nodiscard]] virtual SharelogRenderer
      get_due_sharelog_renderer([[maybe_unused]] u_long64 now) const { return nullptr; }

      /** @brief Take a share tree snapshot rendered by the function get_due_sharelog_renderer() returned
       *
       * Called with #writer_mutex held.
       *
       * @param data the rendered snapshot; empty when there is no share tree
       * @param now the time the snapshot was asked for; the next one falls due one interval later
       */
      virtual void
      add_sharelog([[maybe_unused]] const std::string &data, [[maybe_unused]] u_long64 now) {}

      virtual void update_config();
      void update_config_flush_time(u_long64 new_flush_time);

      virtual bool
      create_new_job_record(lList **answer_list, const lListElem *job) { return true; }

      virtual bool
      create_job_log(lList **answer_list, u_long64 event_time, const job_log_t, const char *user, const char *host,
                     const lListElem *job_report, const lListElem *job, const lListElem *ja_task,
                     const lListElem *pe_task, const char *message) { return true; }

      virtual bool
      create_acct_record(lList **answer_list, lListElem *job_report, lListElem *job,
                         lListElem *ja_task, bool intermediate) = 0;

      virtual bool
      create_online_usage_record(lList **answer_list, lListElem *job_report, lListElem *job,
                                 lListElem *ja_task, lListElem *pe_task, bool aggregate_pe_tasks) { return true; }

      virtual bool
      create_host_record(lList **answer_list, const lListElem *host, u_long64 report_time) { return true; }

      virtual bool
      create_host_consumable_record(lList **answer_list, const lListElem *host, const lListElem *job,
                                    u_long64 report_time) { return true; }

      virtual bool
      create_queue_record(lList **answer_list, const lListElem *queue, u_long64 report_time) { return true; }

      virtual bool
      create_queue_consumable_record(lList **answer_list, const lListElem *host, const lListElem *queue,
                                     const lListElem *job, u_long64 report_time) { return true; }

      virtual bool
      create_new_ar_record(lList **answer_list, const lListElem *ar, u_long64 report_time) { return true; }

      virtual bool
      create_ar_attribute_record(lList **answer_list, const lListElem *ar, u_long64 report_time) { return true; }

      virtual bool
      create_ar_log_record(lList **answer_list, const lListElem *ar, ar_state_event_t state,
                           const char *ar_description, u_long64 report_time) { return true; }

      virtual bool
      create_ar_acct_record(lList **answer_list, const lListElem *ar, u_long64 report_time) { return true; }

      virtual bool
      create_monitoring_record(const char *json_data) { return true; }
   };
}
