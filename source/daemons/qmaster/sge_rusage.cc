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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief One finished job, as it is written to the accounting and reporting files
 */
#include <cstring>
#include <string>

#include "uti/ocs_Pattern.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_stdlib.h"
#include "uti/sge.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_eval_expression.h"
#include "sgeobj/sge_grantedres.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_report.h"
#include "sgeobj/sge_usage.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_UA.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JR.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "tom/ocs_List.h"

#include "sched/sge_job_schedd.h"

#include "ocs_JsonUtil.h"
#include "sge_rusage.h"
#include "msg_qmaster.h"

/** @brief The field layout of one classic accounting record
 *
 * The order and count of the conversions here must match drusage field for
 * field, and must not change: `qacct` and every site's own parser read this
 * file positionally.
 */
#define ACTFILE_FPRINTF_FORMAT \
"%s%c%s%c%s%c%s%c%s%c" sge_u32 "%c%s%c" sge_u32 "%c" sge_u64 "%c" sge_u64 "%c" sge_u64 "%c" sge_u32 "%c%d%c" \
sge_u32 "%c%f%c%f%c%f%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c%f%c" \
sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c" sge_u32 "%c%s%c%s%c%s%c%d%c" sge_u32 "%c%f%c%f%c%f%c%s%c%f%c%s%c%f%c" sge_u32 "%c" sge_u64 "" \
"\n"

/** @brief Fill in a default where the job report left a string unset
 *
 * The accounting record is positional, so an absent field would shift every
 * later one; a placeholder keeps the line parseable.
 *
 * @param jr the job report
 * @param nm the field
 * @param s the default to use
 */
/**
 * @brief Return usage of a certain attribute
 *
 * Return the usage information of a certain attribute (e.g. cpu, mem, ...).
 * If already usage had been reported for the same job (ja_task, pe_task),
 * do only report the newly added usage.
 * If no usage information is available for the given attribute, a default
 * value will be returned.
 * name and rname may differ, as already reported usage is taken from job
 * online usage, e.g. attr USAGE_ATTR_CPU, whereas the final usage
 * is reported in the attr USAGE_ATTR_CPU_ACCT. When we report final usage,
 * we take the usage given by USAGE_ATTR_CPU_ACCT, but have to subtract
 * already reported usage coming from online usage USAGE_ATTR_CPU.
 *
 * @param usage_list the usage (of a ja_task or pe_task)
 * @param reported_list the already (earlier) reported usage
 * @param name the name of the attribute
 * @param rname the name of the attribute in the already reported usage
 * @param def default value
 *
 * @return the usage
 *
 * @note MT-NOTE: reporting_get_ulong_usage() is MT safe
 *
 * @see #usage_list_get_ulong_usage
 */
static uint32_t
reporting_get_ulong_usage(const ocs::tom::ConstList<ocs::tom::UA> usage_list,
                          const ocs::tom::List<ocs::tom::UA> reported_list, const char *name, const char *rname,
                          const uint32_t def) {
   DENTER(TOP_LAYER);

   /* total usage */
   uint32_t usage = usage_list_get_ulong_usage(usage_list, name, def);

   if (reported_list) {
      uint32_t reported;

      /* usage already reported */
      reported = usage_list_get_ulong_usage(reported_list, rname, def);

      /* after this action, we'll have reported the total usage */
      usage_list_set_ulong_usage(reported_list, rname, usage);

      /* in this intermediate accounting record, we'll report the usage
       * consumed since the last intermediate accounting record.
       */
      usage -= reported;
   }

   DRETURN(usage);
}

/**
 * @brief Return usage for a certain attribute
 *
 * Return the usage information of a certain attribute (e.g. cpu, mem, ...).
 * If already usage had been reported for the same job (ja_task, pe_task),
 * do only report the newly added usage.
 * If no usage information is available for the given attribute, a default
 * value will be returned.
 * If accounting_summary is true, the usage of all pe_tasks in the given
 * ja_task object will be summed up as well.
 * If reported_usage is nullptr, no usage will be booked as already reported,
 * e.g. for maximum values.
 * name and rname may differ, as already reported usage is taken from job
 * online usage, e.g. attr USAGE_ATTR_CPU, whereas the final usage
 * is reported in the attr USAGE_ATTR_CPU_ACCT. When we report final usage,
 * we take the usage given by USAGE_ATTR_CPU_ACCT, but have to subtract
 * already reported usage coming from online usage USAGE_ATTR_CPU.
 *
 * @param usage_list the usage (of a ja_task or pe_task)
 * @param reported_list the already (earlier) reported usage
 * @param accounting_summary shall we sum up pe_task usage?
 * @param ja_task ja_task having pe_tasks
 * @param name the name of the attribute
 * @param rname the name of the attribute in the already reported usage
 * @param def default value
 *
 * @return the usage
 *
 * @note MT-NOTE: reporting_get_ulong_usage_sum() is MT safe
 *
 * @see #reporting_get_ulong_usage
 */
static uint32_t
reporting_get_ulong_usage_sum(const ocs::tom::ConstList<ocs::tom::UA> usage_list,
                              const ocs::tom::List<ocs::tom::UA> reported_list, const bool accounting_summary,
                              const ocs::tom::Element<ocs::tom::JAT> ja_task, const char *name, const char *rname,
                              const uint32_t def) {
   DENTER(TOP_LAYER);

   uint32_t usage = reporting_get_ulong_usage(usage_list, reported_list, name, rname, def);

   /* when we do an accounting summary, we also have to sum up the pe task usage */
   if (accounting_summary) {
      for (const auto pe_task : ja_task.get<JAT_task_list>()) {
         ocs::tom::ConstList<ocs::tom::UA> pe_usage_list = pe_task.get<PET_scaled_usage>();

         if (pe_usage_list) {
            ocs::tom::List<ocs::tom::UA> pe_reported_list = nullptr;
            if (reported_list) {
               pe_reported_list = pe_task.get_or_create<PET_reported_usage>("reported_usage");
            }
            usage += reporting_get_ulong_usage(pe_usage_list, pe_reported_list, name, rname, def);
         }
      }
   }

   DRETURN(usage);
}

/**
 * @brief Return usage of a certain attribute
 *
 * Return the usage information of a certain attribute (e.g. cpu, mem, ...).
 * If already usage had been reported for the same job (ja_task, pe_task),
 * do only report the newly added usage.
 * If no usage information is available for the given attribute, a default
 * value will be returned.
 * name and rname may differ, as already reported usage is taken from job
 * online usage, e.g. attr USAGE_ATTR_CPU, whereas the final usage
 * is reported in the attr USAGE_ATTR_CPU_ACCT. When we report final usage,
 * we take the usage given by USAGE_ATTR_CPU_ACCT, but have to subtract
 * already reported usage coming from online usage USAGE_ATTR_CPU.
 *
 * @param usage_list the usage (of a ja_task or pe_task)
 * @param reported_list the already (earlier) reported usage
 * @param name the name of the attribute
 * @param rname the name of the attribute in the already reported usage
 * @param def default value
 *
 * @return the usage
 *
 * @note MT-NOTE: reporting_get_double_usage() is MT safe
 *
 * @see `usage_list_get_double_usage()`
 */
static double
reporting_get_double_usage(const ocs::tom::ConstList<ocs::tom::UA> usage_list,
                           const ocs::tom::List<ocs::tom::UA> reported_list, const char *name, const char *rname,
                           const double def) {
   DENTER(TOP_LAYER);

   /* total usage */
   double usage = usage_list_get_double_usage(usage_list, name, def);

   if (reported_list) {
      double reported;

      /* usage already reported */
      reported = usage_list_get_double_usage(reported_list, rname, def);

      /* after this action, we'll have reported the total usage */
      usage_list_set_double_usage(reported_list, rname, usage);

      /* in this intermediate accounting record, we'll report the usage
       * consumed since the last intermediate accounting record.
       */
      usage -= reported;
   }

   DRETURN(usage);
}

/**
 * @brief Return usage for a certain attribute
 *
 * Return the usage information of a certain attribute (e.g. cpu, mem, ...).
 * If already usage had been reported for the same job (ja_task, pe_task),
 * do only report the newly added usage.
 * If no usage information is available for the given attribute, a default
 * value will be returned.
 * If accounting_summary is true, the usage of all pe_tasks in the given
 * ja_task object will be summed up as well.
 * If reported_usage is nullptr, no usage will be booked as already reported,
 * e.g. for maximum values.
 * name and rname may differ, as already reported usage is taken from job
 * online usage, e.g. attr USAGE_ATTR_CPU, whereas the final usage
 * is reported in the attr USAGE_ATTR_CPU_ACCT. When we report final usage,
 * we take the usage given by USAGE_ATTR_CPU_ACCT, but have to subtract
 * already reported usage coming from online usage USAGE_ATTR_CPU.
 *
 * @param usage_list the usage (of a ja_task or pe_task)
 * @param reported_list the already (earlier) reported usage
 * @param accounting_summary shall we sum up pe_task usage?
 * @param ja_task ja_task having pe_tasks
 * @param name the name of the attribute
 * @param rname the name of the attribute in the already reported usage
 * @param def default value
 *
 * @return the usage
 *
 * @note MT-NOTE: reporting_get_double_usage_sum() is MT safe
 *
 * @see #reporting_get_double_usage
 */
static double
reporting_get_double_usage_sum(const ocs::tom::ConstList<ocs::tom::UA> usage_list,
                               const ocs::tom::List<ocs::tom::UA> reported_list, const bool accounting_summary,
                               const ocs::tom::Element<ocs::tom::JAT> ja_task, const char *name, const char *rname,
                               const double def) {
   DENTER(TOP_LAYER);

   double usage = reporting_get_double_usage(usage_list, reported_list, name, rname, def);

   /* when we do an accounting summary, we also have to sum up the pe task usage */
   if (accounting_summary) {
      for (const auto pe_task : ja_task.get<JAT_task_list>()) {
         ocs::tom::ConstList<ocs::tom::UA> pe_usage_list = pe_task.get<PET_scaled_usage>();

         if (pe_usage_list) {
            ocs::tom::List<ocs::tom::UA> pe_reported_list = nullptr;
            if (reported_list) {
               pe_reported_list = pe_task.get_or_create<PET_reported_usage>("reported_usage");
            }
            usage += reporting_get_double_usage(pe_usage_list, pe_reported_list, name, rname, def);
         }
      }
   }

   DRETURN(usage);
}

/**
 * @brief Write the devices of the granted RSMAP ids to a JSON acct record
 *
 * Writes the key granted_devices: for each host of the record the devices sge_execd allows the
 * job there, see gru_list_get_devices(), with the access mode of each device. The hosts of a
 * record are its own host, or all hosts of the job for the summary record of a parallel job
 * (accounting_summary). Nothing is written when the record's hosts have no devices.
 *
 * @param writer          the JSON writer of the record
 * @param ja_task         the array task the record is written for
 * @param hostname        the host of the record
 * @param summary_record  true: the record is the summary record of a parallel job
 */
static void
write_granted_devices(rapidjson::Writer<rapidjson::StringBuffer> &writer,
                      const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                      const std::string &hostname, const bool summary_record) {
   DENTER(TOP_LAYER);

   std::vector<std::string> host_names;
   if (summary_record) {
      if (ja_task.has<JAT_granted_destin_identifier_list>()) {
         const auto gdil = ja_task.get<JAT_granted_destin_identifier_list>();
         if (const auto gdil_unique = gdil_make_host_unique(gdil)) {
            for (const ocs::tom::ConstElement<ocs::tom::JG> gdil_ep : *gdil_unique) {
               host_names.emplace_back(gdil_ep.get<JG_qhostname>());
            }
         }
      }
   } else {
      host_names.emplace_back(hostname);
   }

   const auto host_devices = gru_list_get_devices(ja_task.get<JAT_granted_resources_list>(),
                                                  host_names);
   if (!host_devices.empty()) {
      writer.Key("granted_devices");
      writer.StartArray();
      for (const auto &[host, device_modes] : host_devices) {
         writer.StartObject();
         write_json(writer, "hostname", host.c_str());
         writer.Key("devices");
         writer.StartArray();
         for (const auto &[path, mode] : device_modes) {
            writer.StartObject();
            write_json(writer, "path", path.c_str());
            write_json(writer, "access", gru_explicit_device_mode(mode).c_str());
            writer.EndObject();
         }
         writer.EndArray();
         writer.EndObject();
      }
      writer.EndArray();
   }

   DRETURN_VOID;
}

/**
 * @brief NONE_STR for an unset or empty string
 * @param str the string
 * @return @p str, or NONE_STR if it is nullptr or empty
 */

static const char *
none_string(const char *str) {
   const char *ret = str;

   if (str == nullptr || strlen(str) == 0) {
      ret = NONE_STR;
   }

   return ret;
}

/** @brief Write one job's accounting or reporting record
 *
 * The same data serves both files, so the caller says which by passing either
 * a @p buffer (the delimiter-separated accounting format) or a @p writer (the
 * JSON reporting format).
 *
 * @param buffer the classic record in delimiter-separated form is appended to it, or nullptr; a pointer
 *               and not a reference because which of @p buffer and @p writer is non-null selects the format
 * @param writer receives the record as JSON, or nullptr
 * The signature stays raw while the callers outside this module pass raw elements.
 *
 * @param raw_jr the job report the execution host sent (`JR`)
 * @param raw_job the job (`JB`)
 * @param raw_ja_task the array task (`JAT`)
 * @param category_str the job's scheduling category
 * @param usage_patterns which of the reported usage values to include
 * @param delimiter what separates the fields of the accounting format
 * @param intermediate whether this is an intermediate record for a still running job
 * @param is_reporting whether the record is for the reporting file rather than accounting
 * @return true on success
 */
bool
sge_write_rusage(std::string *buffer, rapidjson::Writer<rapidjson::StringBuffer> *writer, ocs::tom::ElementData *raw_jr,
                 ocs::tom::ElementData *raw_job, ocs::tom::ElementData *raw_ja_task, const char *category_str,
                 std::vector<std::pair<std::string, std::string>> *usage_patterns, const char delimiter,
                 const bool intermediate, const bool is_reporting) {
   DENTER(TOP_LAYER);

   // the callers pass a job report, a job and an array task, checked here once
   const ocs::tom::Element<ocs::tom::JR> jr(raw_jr);
   const ocs::tom::Element<ocs::tom::JB> job(raw_job);
   const ocs::tom::Element<ocs::tom::JAT> ja_task(raw_ja_task);

   ocs::tom::ConstList<ocs::tom::UA> usage_list = nullptr; /* usage list of ja_task or pe_task */
   ocs::tom::List<ocs::tom::UA> reported_list = nullptr; /* already reported usage of ja_task or pe_task */
   ocs::tom::Element<ocs::tom::PET> pe_task = nullptr;
   uint64_t submission_time = 0;
   uint64_t start_time = 0;
   uint64_t end_time = 0;
   uint64_t now = sge_get_gmt64();
   uint32_t ar_id = 0;
   ocs::tom::ConstElement<ocs::tom::AR> ar;
   int exit_status = 0;
   bool do_accounting_summary = false;
   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();
   const auto master_ar_list = ocs::DataStore::master_list<SGE_TYPE_AR>();

   if (!jr || !job || !ja_task) {
      DRETURN(false);
   }

   /* we expect either string buffer or json writer to be set */
   if ((buffer == nullptr && writer == nullptr) ||
       (buffer != nullptr && writer != nullptr)) {
      DRETURN(false);
   }

   /*
    * Figure out if it is a parallel job,
    * and if we shall write individual accounting entries or a summary.
    */
   const char *granted_pe = ja_task.get<JAT_granted_pe>();
   if (granted_pe != nullptr) {
      const auto pe = master_pe_list.find_first<PE_name>(granted_pe);
      do_accounting_summary = pe_do_accounting_summary(pe);
   }

   /*
    * Now figure out the usage lists:
    * - the pe task usage list for pe tasks
    * - the ja_task list for ja tasks
    */
   uint32_t job_id = job.get<JB_job_number>();
   uint32_t ja_task_id = job_is_array(job) ? ja_task.get<JAT_task_number>() : 0;
   const char *pe_task_id = jr.get<JR_pe_task_id_str>();
   if (pe_task_id != nullptr) {
      /* nothing to be done for pe task, if summary is requested */
      if (do_accounting_summary) {
         DRETURN(false);
      }

      /* try to find the pe_task */
      pe_task = ja_task.get<JAT_task_list>().find_first<PET_id>(pe_task_id);
      if (!pe_task) {
         ERROR(MSG_GOTUSAGEREPORTFORUNKNOWNPETASK_S, ocs_job_id_string(job_id, ja_task_id, pe_task_id).c_str());
         DRETURN(false);
      }

      /* we output pe_task usage */
      usage_list = pe_task.get<PET_scaled_usage>();
   } else {
      /* we output ja_task usage */
      usage_list = ja_task.get<JAT_scaled_usage_list>();
   }

   /*
    * For intermediate records, we store the reported usage in
    * ja_task or pe_task reported_list.
    */
   if (intermediate) {
      if (pe_task) {
         reported_list = pe_task.get_or_create<PET_reported_usage>("reported_usage");
      } else {
         reported_list = ja_task.get_or_create<JAT_reported_usage_list>("reported_usage");
      }

      /*
       * The LAST_INTERMEDIATE timestamp of the previous intermediate
       * record is the start_time of the current interval.
       */
      start_time = usage_list_get_ulong64_usage(reported_list, LAST_INTERMEDIATE, 0);

      /* now set actual time as time of last intermediate usage report */
      usage_list_set_ulong64_usage(reported_list, LAST_INTERMEDIATE, now);
   }

   if (jr.get<JR_queue_name>() == nullptr) {
      jr.set<JR_queue_name>("UNKNOWN@UNKNOWN");
   }

   /* job name and account get taken from local job structure */
   if (job.get<JB_job_name>() == nullptr) {
      job.set<JB_job_name>("UNKNOWN");
   }
   if (job.get<JB_account>() == nullptr) {
      job.set<JB_account>("UNKNOWN");
   }

   /* figure out queue name and host name */
   // the static dstrings gave an empty text for a missing part and cut a part at MAX_STRING_SIZE, which no
   // queue or host name reaches
   std::string qname;
   std::string hostname;
   ocs_cqueue_name_split(jr.get<JR_queue_name>(), qname, hostname, nullptr, nullptr);

   /* get submission_time, start_time, end_time */
   end_time = usage_list_get_ulong64_usage(usage_list, "end_time", 0);
   submission_time = usage_list_get_ulong64_usage(usage_list, "submission_time", 0);

   if (intermediate) {
      /*
       * for the job, we don't have the submission time in the job report
       * before job exit
       */
      if (job && !pe_task) {
         submission_time = job.get<JB_submission_time>();
      }
      /*
       * For the first intermediate record, the start_time is the ja_task start time.
       * For consequent intermediate records, we already set the start_time to the
       * previous intermediate record's end time.
       */
      if (start_time == 0 && ja_task) {
         start_time = ja_task.get<JAT_start_time>();
      }

      /*
       * For still running jobs, the job report from execd does not yet contain
       * the end_time.
       * So this is *not* the final usage record, and we use now as end_time.
       */
      if (end_time == 0) {
         end_time = now;
      }

      /*
       * While the job is still running, we don't get an exit_status reported
       * by sge_execd.
       * In this case set exit_status to -1, meaning in ARCo: Job still running.
       * See CR 6621482.
       */
      exit_status = usage_list_get_int_usage(usage_list, "exit_status", -1);
   } else {
      start_time = usage_list_get_ulong64_usage(usage_list, "start_time", 0);
      exit_status = usage_list_get_int_usage(usage_list, "exit_status", 0);
   }

   ar_id = job.get<JB_ar>();
   if (ar_id != 0) {
      ar = master_ar_list.find_first<AR_id>(ar_id);
   }

   /*
    * Output all the usage information.
    * For cpu, mem, io, iow we have to take into account,
    * that usage might already have been reported in intermediate accounting
    * records.
    * All the ru_* attributes are only reported at process end,
    * see man page getrusage(2), so nothing to be done for intermediate
    * records.
    */
   if (buffer != nullptr) {
      ocs::uti::sprintf_append(*buffer, ACTFILE_FPRINTF_FORMAT,
                               qname.c_str(), delimiter,
                               hostname.c_str(), delimiter,
                               job.get<JB_group>(), delimiter,
                               job.get<JB_owner>(), delimiter,
                               job.get<JB_job_name>(), delimiter,
                               jr.get<JR_job_number>(), delimiter,
                               job.get<JB_account>(), delimiter,
                               usage_list_get_ulong_usage(usage_list, "priority", 0), delimiter,
                               (uint64_t)sge_gmt64_to_time_t(submission_time), delimiter,
                               (uint64_t)sge_gmt64_to_time_t(start_time), delimiter,
                               (uint64_t)sge_gmt64_to_time_t(end_time), delimiter,
                               jr.get<JR_failed>(), delimiter,
                               exit_status, delimiter,
                               usage_list_get_ulong_usage(usage_list, "ru_wallclock", 0), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              "ru_utime", "ru_utime", 0), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              "ru_stime", "ru_stime", 0), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              "ru_maxrss", "ru_maxrss", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_ixrss", "ru_ixrss", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_ismrss", "ru_ismrss", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_idrss", "ru_idrss", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_isrss", "ru_isrss", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_minflt", "ru_minflt", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_majflt", "ru_majflt", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_nswap", "ru_nswap", 0), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              "ru_inblock", "ru_inblock", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_oublock", "ru_oublock", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_msgsnd", "ru_msgsnd", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_msgrcv", "ru_msgrcv", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_nsignals", "ru_nsignals", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_nvcsw", "ru_nvcsw", 0), delimiter,
                               reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                             "ru_nivcsw", "ru_nivcsw", 0), delimiter,
                               none_string(job.get<JB_project>()), delimiter,
                               none_string(job.get<JB_department>()), delimiter,
                               none_string(granted_pe), delimiter,
                               sge_granted_slots(ja_task.get<JAT_granted_destin_identifier_list>()), delimiter,
                               job_is_array(job) ? ja_task.get<JAT_task_number>() : 0, delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              intermediate ? USAGE_ATTR_CPU : USAGE_ATTR_CPU_ACCT,
                                                              USAGE_ATTR_CPU, 0), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              intermediate ? USAGE_ATTR_MEM : USAGE_ATTR_MEM_ACCT,
                                                              USAGE_ATTR_MEM, 0), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              intermediate ? USAGE_ATTR_IO : USAGE_ATTR_IO_ACCT,
                                                              USAGE_ATTR_IO, 0), delimiter,
                               none_string(category_str), delimiter,
                               reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                              ja_task,
                                                              intermediate ? USAGE_ATTR_IOW : USAGE_ATTR_IOW_ACCT,
                                                              USAGE_ATTR_IOW, 0), delimiter,
                               none_string(pe_task_id), delimiter,
                               reporting_get_double_usage_sum(usage_list, nullptr, do_accounting_summary, ja_task,
                                                              intermediate ? USAGE_ATTR_MAXVMEM
                                                                           : USAGE_ATTR_MAXVMEM_ACCT,
                                                              USAGE_ATTR_MAXVMEM, 0), delimiter,
                               job.get<JB_ar>(), delimiter,
                               (ar) ? static_cast<uint64_t>(
                                         sge_gmt64_to_time_t(ar.get<AR_submission_time>())) : 0
      );
   } else {
      writer->StartObject();

      if (is_reporting) {
         write_json(*writer, "time", now);
         write_json(*writer, "type", "acct");
      }

      // the following attributes can be used for filtering in qacct
      write_json(*writer, "job_number", job_id);
      write_json(*writer, "task_number", ja_task_id);

      write_json(*writer, "start_time", start_time);
      write_json(*writer, "end_time", end_time);

      write_json(*writer, "owner", job.get<JB_owner>());
      write_json(*writer, "group", job.get<JB_group>());
      write_json(*writer, "account", job.get<JB_account>());

      write_json(*writer, "qname", qname.c_str());
      write_json(*writer, "hostname", hostname.c_str());

      write_json(*writer, "project", job.get<JB_project>());
      write_json(*writer, "department", job.get<JB_department>());
      write_json(*writer, "granted_pe", granted_pe);
      write_json(*writer, "slots", sge_granted_slots(ja_task.get<JAT_granted_destin_identifier_list>()));

      if (ar) {
         write_json(*writer, "arid", job.get<JB_ar>());
      }

      // further attributes
      write_json(*writer, "job_name", job.get<JB_job_name>());
      write_json(*writer, "priority", usage_list_get_ulong_usage(usage_list, "priority", 0));

      write_json(*writer, "submission_time", submission_time);
      write_json(*writer, "submit_cmd_line", job.get<JB_submission_command_line>());
      if (ar) {
         write_json(*writer, "ar_submission_time", ar.get<AR_submission_time>());
      }

      // Match the classic reporting writer (none_string(pe_task_id) above),
      // which emits the sentinel "NONE" when the record is not for a pe_task.
      // The dbwriter uses j_pe_taskid as part of the sge_job primary key and
      // user-defined SQL filters compare it against the literal 'NONE'.
      write_json(*writer, "pe_taskid", pe_task_id != nullptr ? pe_task_id : NONE_STR);
      write_json(*writer, "category", category_str);

      write_json(*writer, "failed", jr.get<JR_failed>()); // @todo only when != 0?
      write_json(*writer, "exit_status", exit_status);

      // who deleted the job: a value stored in JAT_joker (qdel, qmaster
      // master-limit enforcement, or the cause of a failed task) takes precedence
      // over the job report value (job killed by sge_execd for exceeding a limit
      // or by the OOM killer).
      // A pe task which sge_execd or the OOM killer ended itself keeps this cause,
      // the value of the ja task is only used for pe tasks without an own cause.
      const char *jr_deleted_by = jr.get<JR_deleted_by>();
      const char *deleted_by = pe_task_id != nullptr ? jr_deleted_by : nullptr;
      if (deleted_by == nullptr) {
         deleted_by = ja_task_get_deleted_by(ja_task);
      }
      if (deleted_by == nullptr) {
         deleted_by = jr_deleted_by;
      }
      if (deleted_by != nullptr) {
         write_json(*writer, "deleted_by", deleted_by);
      }

      write_granted_devices(*writer, ja_task, hostname, do_accounting_summary);

      writer->Key("usage");
      writer->StartObject();
      writer->Key("rusage");
      writer->StartObject();
      write_json(*writer, "ru_wallclock", usage_list_get_ulong_usage(usage_list, "ru_wallclock", 0));
      write_json(*writer, "ru_utime", reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                             ja_task, "ru_utime", "ru_utime", 0));
      write_json(*writer, "ru_stime", reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary,
                                             ja_task, "ru_stime", "ru_stime", 0));
      write_json(*writer, "ru_maxrss", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_maxrss", "ru_maxrss", 0));
      write_json(*writer, "ru_ixrss", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                   ja_task, "ru_ixrss", "ru_ixrss", 0));
      write_json(*writer, "ru_ismrss", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_ismrss", "ru_ismrss", 0));
      write_json(*writer, "ru_idrss", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                   ja_task, "ru_idrss", "ru_idrss", 0));
      write_json(*writer, "ru_isrss", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                   ja_task, "ru_isrss", "ru_isrss", 0));
      write_json(*writer, "ru_minflt", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_minflt", "ru_minflt", 0));
      write_json(*writer, "ru_majflt", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_majflt", "ru_majflt", 0));
      write_json(*writer, "ru_nswap", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                   ja_task, "ru_nswap", "ru_nswap", 0));
      write_json(*writer, "ru_inblock", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                      ja_task, "ru_inblock", "ru_inblock", 0));
      write_json(*writer, "ru_oublock", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                     ja_task, "ru_oublock", "ru_oublock", 0));
      write_json(*writer, "ru_msgsnd", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_msgsnd", "ru_msgsnd", 0));
      write_json(*writer, "ru_msgrcv", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_msgrcv", "ru_msgrcv", 0));
      write_json(*writer, "ru_nsignals", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                      ja_task, "ru_nsignals", "ru_nsignals", 0));
      write_json(*writer, "ru_nvcsw", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                   ja_task, "ru_nvcsw", "ru_nvcsw", 0));
      write_json(*writer, "ru_nivcsw", reporting_get_ulong_usage_sum(usage_list, reported_list, do_accounting_summary,
                                                                    ja_task, "ru_nivcsw", "ru_nivcsw", 0));
      writer->EndObject();

      writer->Key("eusage");
      writer->StartObject();
      // wallclock is elapsed time, not a consumable: the pe tasks of a job run
      // concurrently, so summing their wallclock over the slots of an
      // accounting_summary parallel environment would report slot seconds
      // instead of the time the job ran. ru_wallclock above is not summed either.
      write_json(*writer, USAGE_ATTR_WALLCLOCK, reporting_get_double_usage(usage_list, reported_list,
                                                                        USAGE_ATTR_WALLCLOCK, USAGE_ATTR_WALLCLOCK, 0));
      write_json(*writer, USAGE_ATTR_CPU, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_CPU : USAGE_ATTR_CPU_ACCT, USAGE_ATTR_CPU, 0));
      write_json(*writer, USAGE_ATTR_MEM, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_MEM : USAGE_ATTR_MEM_ACCT, USAGE_ATTR_MEM, 0));
      write_json(*writer, USAGE_ATTR_IO, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_IO : USAGE_ATTR_IO_ACCT, USAGE_ATTR_IO, 0));
      write_json(*writer, USAGE_ATTR_IOOPS, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_IOOPS : USAGE_ATTR_IOOPS_ACCT, USAGE_ATTR_IOOPS, 0));
      write_json(*writer, USAGE_ATTR_IOW, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_IOW : USAGE_ATTR_IOW_ACCT, USAGE_ATTR_IOW, 0));
      write_json(*writer, USAGE_ATTR_MAXVMEM, reporting_get_double_usage_sum(usage_list, nullptr, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_MAXVMEM : USAGE_ATTR_MAXVMEM_ACCT, USAGE_ATTR_MAXVMEM, 0));
      write_json(*writer, USAGE_ATTR_MAXRSS, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                     intermediate ? USAGE_ATTR_MAXRSS : USAGE_ATTR_MAXRSS_ACCT, USAGE_ATTR_MAXRSS, 0));

      // If additional memory values were reported (execd_params ENABLE_MEM_DETAILS=TRUE)
      // then we want to see the maxpss in accounting.
      if (usage_list.find_first<UA_name>(USAGE_ATTR_MAXPSS)) {
         write_json(*writer, USAGE_ATTR_MAXPSS, reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                        intermediate ? USAGE_ATTR_MAXPSS : USAGE_ATTR_MAXPSS_ACCT, USAGE_ATTR_MAXPSS, 0));
      }

      writer->EndObject();

      // based on usage_patterns
      if (usage_patterns != nullptr) {
         for (const std::pair<std::string, std::string> &ppair : *usage_patterns) {
            std::string pattern_name = ppair.first;
            std::string pattern = ppair.second;
            const bool pattern_is_expression = ocs::is_expression(pattern.c_str());

            writer->Key(pattern_name.c_str());
            writer->StartObject();

            for (ocs::tom::ConstElement<ocs::tom::UA> ep : usage_list) {
               const char *name = ep.get<UA_name>();
               if (sge_eval_expression(ocs::CEntry::Type::STR, pattern.c_str(), name, nullptr, true, pattern_is_expression) == 0) {
                  // CS-849: branch on presence of UA_svalue. String custom
                  // usage values are emitted as native JSON strings (no
                  // wrapper). For do_accounting_summary=true the numeric path
                  // aggregates across pe_tasks; strings have no defined
                  // aggregation semantic, so string elements are silently
                  // skipped in summary mode. Silent (DPRINTF-only, not
                  // WARNING) because large PE jobs with per-pe_task string
                  // custom usage would otherwise flood the messages file.
                  // See usage_patterns note in sge_conf(5).
                  const char *svalue = ep.get<UA_svalue>();
                  if (svalue != nullptr) {
                     if (do_accounting_summary) {
                        DPRINTF("string custom usage '%s' skipped from accounting_summary output for job " sge_u32 "\n",
                                name, jr.get<JR_job_number>());
                     } else {
                        write_json(*writer, name, svalue);
                     }
                  } else {
                     write_json(*writer, name,
                                reporting_get_double_usage_sum(usage_list, reported_list, do_accounting_summary, ja_task,
                                                               name, name, 0));
                  }
               }
            }

            writer->EndObject();
         }
      }

      writer->EndObject(); // usage
      writer->EndObject();
   }

   DRETURN(true);
}

