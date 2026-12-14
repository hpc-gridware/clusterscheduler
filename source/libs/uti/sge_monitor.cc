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
 *   Copyright: 2003 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Implementation of thread monitoring
 */

#include <cstdlib>
#include <cstring>
#include <string>
#include <pthread.h>
#include <dlfcn.h>

#include <rapidjson/writer.h>

#if defined(LINUX) || defined(SOLARIS)

#  include <malloc.h>

#endif

#include "uti/msg_utilib.h"
#include "uti/ocs_JsonUtil.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_monitor.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_Alloc.h"


/*************************************************
 * 
 * structure definition to hand the threading 
 * information over to the comlib
 *
 **************************************************/

/** @brief One line of the qping output, belonging to one monitored thread */
typedef struct {
   const char *name;                ///< thread name
   struct timeval last_wait_time;   ///< when this thread last completed a loop
   long warning_timeout;            ///< seconds without progress before a warning is shown
   long error_timeout;              ///< seconds without progress before an error is shown
   time_t update_time;              ///< when #output was last refreshed
   std::string *output;             ///< the info line of this thread
   pthread_mutex_t Output_Mutex;    ///< guards this line
} Output_t;

/// largest number of threads that can be monitored at the same time
#define MAX_OUTPUT_LINES 512
static bool Output_initialized = false;
static Output_t Output[MAX_OUTPUT_LINES];

/* global mutex used for mallinfo initialisation and also serialising sge_monitor_status() */
static pthread_mutex_t global_mutex = PTHREAD_MUTEX_INITIALIZER;

/* mallinfo related data */
#if defined(LINUX) || defined(SOLARIS)
static bool mallinfo_initialized = false;
static void *mallinfo_shlib_handle = nullptr;

static struct mallinfo (*mallinfo_func_pointer)() = nullptr;

#endif

/***********************************************
 * static function def. for special extensions
 ***********************************************/

static void ext_gdi_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer);

static void ext_lis_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer);

static void ext_edt_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer);

static void ext_tet_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer);

static void ext_sch_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer);

/************************************************
 * implementation
 ************************************************/


/**
 * @brief Release the extension counters of a monitor
 *
 * The counters are stored type-erased in #monitoring_t::ext_data; the extension type tells which
 * struct sge_monitor_init() created.
 *
 * @param monitor monitoring structure, ext_data is nullptr afterwards
 */
static void
monitor_destroy_ext_data(monitoring_t *monitor) {
   DENTER(GDI_LAYER);

   switch (monitor->ext_type) {
      case SCH_EXT: {
         auto *data = static_cast<m_sch_t *>(monitor->ext_data);
         ocs::uti::destroy(data);
         break;
      }
      case GDI_EXT: {
         auto *data = static_cast<m_gdi_t *>(monitor->ext_data);
         ocs::uti::destroy(data);
         break;
      }
      case LIS_EXT: {
         auto *data = static_cast<m_lis_t *>(monitor->ext_data);
         ocs::uti::destroy(data);
         break;
      }
      case EMAT_EXT: {
         auto *data = static_cast<m_edt_t *>(monitor->ext_data);
         ocs::uti::destroy(data);
         break;
      }
      case TET_EXT: {
         auto *data = static_cast<m_tet_t *>(monitor->ext_data);
         ocs::uti::destroy(data);
         break;
      }
      default:
         // NONE_EXT and unsupported types have no counters, sge_monitor_init() left ext_data nullptr
         break;
   }
   monitor->ext_data = nullptr;

   DRETURN_VOID;
}

/**
 * @brief Frees the monitoring data structure
 *
 * Removes the line for the commlib output, and frees memory in the monitoring structure. The output
 * line is unhooked from the shared output table before its strings are released, because
 * sge_monitor_status() of another thread reads them under the table's mutex.
 *
 * @param monitor monitoring structure
 * @return nothing
 *
 * @note MT-NOTE: sge_monitor_free() is MT safe
 */
void sge_monitor_free(monitoring_t *monitor) {
   DENTER(GDI_LAYER);

   if (monitor->pos != -1) {
      ocs::uti::ScopedMutex output_guard("sge_monitor_init", &(Output[monitor->pos].Output_Mutex));

      Output[monitor->pos].output = nullptr;
      Output[monitor->pos].name = nullptr;
      Output[monitor->pos].warning_timeout = NO_WARNING;
      Output[monitor->pos].error_timeout = NO_ERROR;

      output_guard.unlock();
   }

   ocs::uti::destroy(monitor->output_line1);
   ocs::uti::destroy(monitor->output_line2);
   monitor_destroy_ext_data(monitor);

   monitor->ext_data_size = 0;
   monitor->ext_output = nullptr;
   monitor->ext_type = NONE_EXT;
   monitor->monitor_time = 0;
   monitor->pos = -1;
   monitor->output = false;
   monitor->work_line = nullptr;
   monitor->thread_name = nullptr;

#if defined(LINUX) || defined(SOLARIS)
   ocs::uti::ScopedMutex global_guard("sge_monitor_status", &global_mutex);
   if (mallinfo_shlib_handle != nullptr) {
      dlclose(mallinfo_shlib_handle);
      mallinfo_shlib_handle = nullptr;
   }
   global_guard.unlock();
#endif

   DRETURN_VOID;
}

/**
 * @brief Init the monitoring structure
 *
 * Sets the default values and inits the structure, finds the line pos
 * for the comlib output
 *
 * @param monitor monitoring structure to initialise
 * @param thread_name name of the thread, shown in the output
 * @param ext which extension counters to attach, see #extension_t
 * @param warning_timeout seconds without progress before a warning is shown
 * @param error_timeout seconds without progress before an error is shown
 * @param json_output where to send the JSON document, or nullptr
 * @return nothing
 *
 * @note MT-NOTE: sge_monitor_init() is MT safe
 */
void
sge_monitor_init(monitoring_t *monitor, const char *thread_name, extension_t ext, long warning_timeout,
                 long error_timeout, json_output_func json_output) {
   DENTER(GDI_LAYER);

   ocs::uti::ScopedMutex global_guard("sge_monitor_status", &global_mutex);
   if (!Output_initialized) {
      Output_initialized = true;
      for (int i = 0; i < MAX_OUTPUT_LINES; i++) {
         memset(&Output[i], 0, sizeof(Output_t));
         Output[i].Output_Mutex = PTHREAD_MUTEX_INITIALIZER;
      }
   }
   global_guard.unlock();

   /*
    * initialize the mallinfo function pointer if it is available
    */
#if defined(LINUX) || defined(SOLARIS)
   ocs::uti::ScopedMutex mallinfo_guard("sge_monitor_status", &global_mutex);
   if (!mallinfo_initialized) {
      const char *function_name = "mallinfo";

      mallinfo_initialized = true;
#  ifdef RTLD_NODELETE
      mallinfo_shlib_handle = dlopen(nullptr, RTLD_LAZY | RTLD_NODELETE);
#  else
      mallinfo_shlib_handle = dlopen(nullptr, RTLD_LAZY );
#  endif /* RTLD_NODELETE */

      if (mallinfo_shlib_handle != nullptr) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
         mallinfo_func_pointer = (struct mallinfo (*)()) dlsym(mallinfo_shlib_handle, function_name);
#pragma GCC diagnostic pop
      }
   }
   mallinfo_guard.unlock();
#endif

   monitor->thread_name = thread_name;

   monitor->output_line1 = ocs::uti::create<std::string>();
   monitor->output_line2 = ocs::uti::create<std::string>();

   if (thread_name != nullptr) {
      monitor->output_line1->append(thread_name);
   }
   monitor->output_line1->append(MSG_UTI_MONITOR_NODATA);
   monitor->work_line = monitor->output_line2;
   monitor->json_output = json_output;

   switch (ext) {
      case SCH_EXT :
         monitor->ext_data = ocs::uti::create<m_sch_t>();
         monitor->ext_type = SCH_EXT;
         monitor->ext_data_size = sizeof(m_sch_t);
         monitor->ext_output = &ext_sch_output;
         break;

      case GDI_EXT :
         monitor->ext_data = ocs::uti::create<m_gdi_t>();
         monitor->ext_type = GDI_EXT;
         monitor->ext_data_size = sizeof(m_gdi_t);
         monitor->ext_output = &ext_gdi_output;
         break;

      case LIS_EXT :
         monitor->ext_data = ocs::uti::create<m_lis_t>();
         monitor->ext_type = LIS_EXT;
         monitor->ext_data_size = sizeof(m_lis_t);
         monitor->ext_output = &ext_lis_output;
         break;

      case EMAT_EXT :
         monitor->ext_data = ocs::uti::create<m_edt_t>();
         monitor->ext_type = EMAT_EXT;
         monitor->ext_data_size = sizeof(m_edt_t);
         monitor->ext_output = &ext_edt_output;
         break;

      case TET_EXT :
         monitor->ext_data = ocs::uti::create<m_tet_t>();
         monitor->ext_type = TET_EXT;
         monitor->ext_data_size = sizeof(m_tet_t);
         monitor->ext_output = &ext_tet_output;
         break;

      case NONE_EXT :
         monitor->ext_type = NONE_EXT;
         break;

      default :
         monitor->ext_type = NONE_EXT;
         ERROR(MSG_UTI_MONITOR_UNSUPPORTEDEXT_D, ext);
   }

   if (monitor->ext_type == NONE_EXT) {
      monitor->ext_data_size = 0;
      monitor->ext_data = nullptr;
      monitor->ext_output = nullptr;
   }

   sge_monitor_reset(monitor);

   {
      int i;
      struct timeval time{};
      monitor->pos = -1;

      gettimeofday(&time, nullptr);

      for (i = 0; i < MAX_OUTPUT_LINES; i++) {
         ocs::uti::ScopedMutex output_guard("sge_monitor_init", &(Output[i].Output_Mutex));
         if (Output[i].name == nullptr) {
            monitor->pos = i;
            Output[i].output = monitor->output_line1;
            Output[i].name = thread_name;
            Output[i].warning_timeout = warning_timeout;
            Output[i].error_timeout = error_timeout;
            Output[i].update_time = time.tv_sec;
            output_guard.unlock();
            break;
         }
         output_guard.unlock();
      }

      sge_set_last_wait_time(monitor, time);
   }

   if (monitor->pos == -1) {
      ERROR(MSG_UTI_MONITOR_NOLINES_S, monitor->thread_name);
   }

   DRETURN_VOID;
}


/**
 * @brief Generates the status for qping / commlib
 *
 * This method creates the health monitoring output and returns the monitoring
 * info to the commlib.
 *
 * @param info_message receives the status text, replacing what it held
 * @param monitor_time the configured monitoring interval
 * @param appendix text the caller adds after the thread lines when monitoring is on,
 *        e.g. the phase timing of the stored procedures of qmaster (CS-3331)
 *
 * @return 0 : everything is okay 1 : warning 2 : error 3 : init problems
 *
 * @note MT-NOTE: sge_monitor_status() is MT safe
 */
uint32_t sge_monitor_status(std::string *info_message, uint32_t monitor_time, const std::string_view appendix) {
   DENTER(GDI_LAYER);

   uint32_t ret = 0;

   if (info_message == nullptr) {
      DRETURN(3);
   }

   ocs::uti::ScopedMutex global_guard("sge_monitor_status", &global_mutex);

   std::string &info_line = *info_message;
   info_line.clear();

   {/* this is the qping info section, it checks if each thread is still alive */
      int i;
      int error_count = 0;
      int warning_count = 0;
      struct timeval now{};
      gettimeofday(&now, nullptr);

      for (i = 0; i < MAX_OUTPUT_LINES; i++) {

         ocs::uti::ScopedMutex output_guard("sge_monitor_status", &(Output[i].Output_Mutex));
         if (Output[i].name != nullptr) {
            char state = 'R';
            double time = now.tv_usec - Output[i].last_wait_time.tv_usec;

            time = now.tv_sec - Output[i].last_wait_time.tv_sec + (time / 1000000);
            if (Output[i].error_timeout != NO_ERROR && Output[i].error_timeout < time) {
               state = 'E';
               error_count++;
            } else if (Output[i].warning_timeout != NO_WARNING && Output[i].warning_timeout < time) {
               state = 'W';
               warning_count++;
            }
            ocs::uti::sprintf_append(info_line, MSG_UTI_MONITOR_INFO_SCF, Output[i].name, state, time);
         }
         output_guard.unlock();
      }

      if (error_count > 0) {
         info_line.append(MSG_UTI_MONITOR_ERROR);
         ret = 2;
      } else if (warning_count > 0) {
         info_line.append(MSG_UTI_MONITOR_WARNING);
         ret = 1;
      } else {
         info_line.append(MSG_UTI_MONITOR_OK);
      }
      info_line.append("\n");
   }

#if defined(LINUX) || defined(SOLARIS)
   if (mallinfo_func_pointer != nullptr) {
      struct mallinfo mallinfo_data = mallinfo_func_pointer();

      ocs::uti::sprintf_append(info_line, MSG_UTI_MONITOR_SCHEXT_UUUUUUUUUU,
                               mallinfo_data.arena,
                               mallinfo_data.ordblks,
                               mallinfo_data.smblks,
                               mallinfo_data.hblks,
                               mallinfo_data.hblkhd,
                               mallinfo_data.usmblks,
                               mallinfo_data.fsmblks,
                               mallinfo_data.uordblks,
                               mallinfo_data.fordblks,
                               mallinfo_data.keepcost);
      info_line.append("\n");
   }
#endif


   if (monitor_time != 0) { /* generates the output monitoring output data */
      int i;
      info_line.append(MSG_UTI_MONITOR_COLON);
      info_line.append("\n");

      std::string time_str;
      for (i = 0; i < MAX_OUTPUT_LINES; i++) {
         ocs::uti::ScopedMutex output_guard("sge_monitor_status", &(Output[i].Output_Mutex));
         if (Output[i].name != nullptr) {
            time_str.clear();
            info_line.append(ocs_time_append(time_str, Output[i].update_time, false));
            info_line.append(" | ");
            if (Output[i].output != nullptr) {
               info_line.append(*Output[i].output);
            }
            info_line.append("\n");
         }
         output_guard.unlock();
      }
      if (!appendix.empty()) {
         info_line.append(appendix);
      }
   } else {
      info_line.append(MSG_UTI_MONITOR_DISABLED);
      info_line.append("\n");
   }

   global_guard.unlock();
   DRETURN(ret);
}


/**
 * @brief Updates the last wait time (health monitoring)
 *
 * Updates the last wait time, which is used for the health monitoring to
 * determine if a thread has a problem or not.
 *
 * @param monitor monitoring structure
 * @param wait_time current time
 *
 * @note MT-NOTE: sge_set_last_wait_time() is MT safe
 */
void sge_set_last_wait_time(monitoring_t *monitor, struct timeval wait_time) {
   DENTER(GDI_LAYER);

   if (monitor->pos != -1) {
      ocs::uti::ScopedMutex output_guard("sge_monitor_init", &(Output[monitor->pos].Output_Mutex));

      Output[monitor->pos].last_wait_time = wait_time;

      output_guard.unlock();
   }
   DRETURN_VOID;
}

// @todo move into a separate file, ocs_monitor_json.cc?
/**
 * @brief Write the common part of the JSON monitoring record of a thread
 *
 * @param writer the JSON writer, the record object is already started
 * @param monitor the monitoring data of the thread
 * @param start begin of the measuring interval
 * @param end end of the measuring interval
 * @return nothing
 */
static void sge_monitor_json_output(rapidjson::Writer<rapidjson::StringBuffer> *writer, monitoring_t *monitor, struct timeval &start, struct timeval &end) {
   // common part
   uint64_t start_time = start.tv_sec * 1000000 + start.tv_usec;
   uint64_t now = end.tv_sec * 1000000 + end.tv_usec;
   uint64_t duration = now - start_time;
   double duration_s = sge_gmt64_to_gmt32_double(duration);

   write_json(*writer, "time", now);
   const char *thread_name = component_get_thread_name();
   std::string text;
   ocs::uti::sprintf_append(text, "%s-thread", thread_name);
   write_json(*writer, "type", text.c_str());
   write_json(*writer, "version", "1");

   // thread monitoring specific data
   // listener: runs: 0.58r/s (in (g:0.00 a:0.00 e:0.00 r:0.11)/s GDI (g:0.00,t:0.00,p:0.00)/s) out: 0.00m/s APT: 0.0000s/m idle: 100.00% wait: 0.00% time: 3600.77s
   writer->Key("data");
   writer->StartObject();
   write_json(*writer, "start_time", start_time);
   write_json(*writer, "end_time", now);
   text.clear();
   ocs::uti::sprintf_append(text, "%s-%02d", thread_name, component_get_thread_id());
   write_json(*writer, "name", text.c_str());
   write_json(*writer, "hostname", component_get_qualified_hostname());
   write_json(*writer, "duration", duration);
   write_json(*writer, "idle", monitor->idle / duration_s * 100.0);
   write_json(*writer, "wait", monitor->wait / duration_s * 100.0);
   write_json(*writer, "busy", (duration_s - monitor->wait - monitor->idle) / duration_s * 100.0);
   write_json(*writer, "requests_in", monitor->message_in_count);
   write_json(*writer, "answers_out", monitor->message_out_count);
   write_json(*writer, "runs", monitor->message_in_count);
   // the EndObject for data and for the whole json object must be done later, as we optionally add extensions here
}

/**
 * @brief Outputs the result into the message file
 *
 * This function computes the output line from the gathered statistics.
 * The output is only generated, when the the output flag in the
 * monitoring structure is set.
 *
 * The monitoring line is printed to the message file in the profiling
 * class and it made available for the qping -f output. For the qping
 * output, it stores the the generation time, though that qping can
 * show, when the message was generated.
 *
 * If an extension is set, it calls the appropriate output function for
 * it.
 *
 * @param monitor the monitoring info
 * @return nothing
 *
 * @note MT-NOTE: sge_monitor_output() is MT safe
 */
void sge_monitor_output(monitoring_t *monitor) {
   DENTER(GDI_LAYER);

   if ((monitor != nullptr) && monitor->output) {
      struct timeval after{};
      double time;
      gettimeofday(&after, nullptr);
      time = after.tv_usec - monitor->now.tv_usec;
      time = after.tv_sec - monitor->now.tv_sec + (time / 1000000);

      // clear our output buffers
      std::string &work_line = *monitor->work_line;
      work_line.clear();

      ocs::uti::sprintf_append(work_line, MSG_UTI_MONITOR_DEFLINE_SF, monitor->thread_name,
                               monitor->message_in_count / time);

      rapidjson::StringBuffer *json_buffer = nullptr;
      rapidjson::Writer<rapidjson::StringBuffer> *json_writer = nullptr;
      if (monitor->log_monitor_json) {
         json_buffer = new rapidjson::StringBuffer();
         json_writer = new rapidjson::Writer<rapidjson::StringBuffer>(*json_buffer);
         json_writer->StartObject();
         sge_monitor_json_output(json_writer, monitor, monitor->now, after);
      }

      if (monitor->ext_type != NONE_EXT) {
         work_line.append(" (");
         monitor->ext_output(work_line, monitor->ext_data, time, json_writer);
         work_line.append(")");
      }

      ocs::uti::sprintf_append(work_line, MSG_UTI_MONITOR_DEFLINE_FFFFF,
                               monitor->message_out_count / time,
                               monitor->message_in_count ? (time - monitor->idle) / monitor->message_in_count : 0,
                               monitor->idle / time * 100, monitor->wait / time * 100, time);

      /* only log into the message file, if the user wants it */
      if (monitor->log_monitor_mes) {
         sge_log(LOG_PROF, work_line.c_str(), __FILE__, __LINE__);
      }

      // log to the monitoring file if a callback function was set
      if (monitor->log_monitor_json) {
         if (monitor->json_output != nullptr) {
            json_writer->EndObject(); // end data
            json_writer->EndObject(); // end json object
            monitor->json_output(json_buffer->GetString());
         }
         delete json_writer;
         delete json_buffer;
      }

      if (monitor->pos != -1) {
         ocs::uti::ScopedMutex output_guard("sge_monitor_init", &(Output[monitor->pos].Output_Mutex));
         std::string *tmp = Output[monitor->pos].output;
         Output[monitor->pos].output = monitor->work_line;
         Output[monitor->pos].update_time = after.tv_sec;
         output_guard.unlock();

         monitor->work_line = tmp;
      }

      sge_monitor_reset(monitor);
   }

   DRETURN_VOID;
}


/**
 * @brief Resets the monitoring data
 *
 * Resets the data structure including the extension. No data in the
 * extension is preserved.
 *
 * @param monitor monitoring structure
 *
 * @note MT-NOTE: sge_monitor_reset() is MT safe
 */
void sge_monitor_reset(monitoring_t *monitor) {
   DENTER(GDI_LAYER);

   monitor->monitor_time = 0;
   monitor->now.tv_sec = 0;
   monitor->now.tv_usec = 0;
   monitor->output = false;
   monitor->message_in_count = 0;
   monitor->message_out_count = 0;
   monitor->idle = 0.0;
   monitor->wait = 0.0;

   if (monitor->ext_type != NONE_EXT) {
      memset(monitor->ext_data, 0, monitor->ext_data_size);
   }

   DRETURN_VOID;
}

/****************************************
 * implementation section for extensions
 ****************************************/

/**
 * @brief Generates a string from the scheduler extension
 *
 * generates a string from the extension and returns it.
 *
 * @param message the output line, the text is appended
 * @param monitoring_extension the extension structure
 * @param time length of the measurement interval
 * @param writer the JSON writer of the record, nullptr without JSON output
 * @return nothing
 *
 * @note MT-NOTE: ext_sch_output() is MT safe
 */
static void ext_sch_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer) {
   // no extensions
}

/**
 * @brief Generates a string from the GDI extension
 *
 * generates a string from the extension and returns it.
 *
 * @param message the output line, the text is appended
 * @param monitoring_extension the extension structure
 * @param time length of the measurement interval
 * @param writer the JSON writer of the record, nullptr without JSON output
 * @return nothing
 *
 * @note MT-NOTE: ext_gdi_output() is MT safe
 */
static void ext_gdi_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer) {
   auto *gdi_ext = (m_gdi_t *) monitoring_extension;

   ocs::uti::sprintf_append(message, MSG_UTI_MONITOR_GDIEXT_FFFFFFFFFFFFFFUUU,
                            gdi_ext->eload_count / time, gdi_ext->ejob_count / time,
                            gdi_ext->econf_count / time, gdi_ext->eproc_count / time,
                            gdi_ext->eack_count / time,
                            gdi_ext->gdi_add_count / time, gdi_ext->gdi_get_count / time,
                            gdi_ext->gdi_mod_count / time, gdi_ext->gdi_del_count / time,
                            gdi_ext->gdi_cp_count / time, gdi_ext->gdi_trig_count / time,
                            gdi_ext->gdi_perm_count / time,
                            gdi_ext->gdi_proc_get_count / time,
                            gdi_ext->gdi_proc_mod_count / time,
                            gdi_ext->queue_length,
                            gdi_ext->rqueue_length,
                            gdi_ext->wrqueue_length
                            );

   if (writer != nullptr) {
      writer->Key("extensions");
      writer->StartObject();

      writer->Key("execd_reports");
      writer->StartObject();
      write_json(*writer, "load_reports", gdi_ext->eload_count);
      write_json(*writer, "job_reports", gdi_ext->ejob_count);
      write_json(*writer, "conf_reports", gdi_ext->econf_count);
      write_json(*writer, "proc_reports", gdi_ext->eproc_count);
      write_json(*writer, "ack_reports", gdi_ext->eack_count);
      writer->EndObject();

      writer->Key("gdi_requests");
      writer->StartObject();
      write_json(*writer, "add_requests", gdi_ext->gdi_add_count);
      write_json(*writer, "get_requests", gdi_ext->gdi_get_count);
      write_json(*writer, "mod_requests", gdi_ext->gdi_mod_count);
      write_json(*writer, "del_requests", gdi_ext->gdi_del_count);
      write_json(*writer, "cp_requests", gdi_ext->gdi_cp_count);
      write_json(*writer, "trigger_requests", gdi_ext->gdi_trig_count);
      write_json(*writer, "permission_requests", gdi_ext->gdi_perm_count);
      write_json(*writer, "procedure_get_requests", gdi_ext->gdi_proc_get_count);
      write_json(*writer, "procedure_mod_requests", gdi_ext->gdi_proc_mod_count);
      writer->EndObject();

      writer->Key("queue_lengths");
      writer->StartObject();
      write_json(*writer, "writer", gdi_ext->queue_length);
      write_json(*writer, "reader", gdi_ext->rqueue_length);
      write_json(*writer, "reader_wait", gdi_ext->wrqueue_length);
      writer->EndObject();

      writer->EndObject();
   }
}

/**
 * @brief Generates a string from the listener extension
 *
 * generates a string from the extension and returns it.
 *
 * @param message the output line, the text is appended
 * @param monitoring_extension the extension structure
 * @param time length of the measurement interval
 * @param writer the JSON writer of the record, nullptr without JSON output
 * @return nothing
 *
 * @note MT-NOTE: ext_lis_output() is MT safe
 */
static void ext_lis_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer) {
   auto *lis_ext = (m_lis_t *) monitoring_extension;

   ocs::uti::sprintf_append(message, MSG_UTI_MONITOR_LISEXT_FFFFFFF,
                            lis_ext->inc_gdi / time,
                            lis_ext->inc_ack / time,
                            lis_ext->inc_ece / time,
                            lis_ext->inc_rep / time,
                            lis_ext->gdi_get_count / time,
                            lis_ext->gdi_trig_count / time,
                            lis_ext->gdi_perm_count / time
                            );

   if (writer != nullptr) {
      writer->Key("extensions");
      writer->StartObject();
      write_json(*writer, "incoming_gdi", lis_ext->inc_gdi);
      write_json(*writer, "incoming_ack", lis_ext->inc_ack);
      write_json(*writer, "incoming_event_client_exits", lis_ext->inc_ece);
      write_json(*writer, "incoming_report", lis_ext->inc_rep);
      write_json(*writer, "gdi_get_requests", lis_ext->gdi_get_count);
      write_json(*writer, "gdi_trigger_requests", lis_ext->gdi_trig_count);
      write_json(*writer, "gdi_permission_requests", lis_ext->gdi_perm_count);
      writer->EndObject();
   }
}


/**
 * @brief Generates a string from the event client extension
 *
 * generates a string from the extension and returns it.
 *
 * @param message the output line, the text is appended
 * @param monitoring_extension the extension structure
 * @param time length of the measurement interval
 * @param writer the JSON writer of the record, nullptr without JSON output
 * @return nothing
 *
 * @note MT-NOTE: ext_edt_output() is MT safe
 */
static void ext_edt_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer) {
   auto *edt_ext = (m_edt_t *) monitoring_extension;

   ocs::uti::sprintf_append(message, MSG_UTI_MONITOR_EDTEXT_FFFFFFFF,
                            ((double) edt_ext->client_count) / edt_ext->count,
                            edt_ext->mod_client_count / time,
                            edt_ext->ack_count / time,
                            ((double) edt_ext->blocked_client_count) / edt_ext->count,
                            ((double) edt_ext->busy_client_count) / edt_ext->count,

                            edt_ext->new_event_count / time,
                            edt_ext->added_event_count / time,
                            edt_ext->skip_event_count / time);

   if (writer != nullptr) {
      writer->Key("extensions");
      writer->StartObject();
      write_json(*writer, "avg_client_count", edt_ext->client_count / edt_ext->count);
      write_json(*writer, "mod_client_count", edt_ext->mod_client_count);
      write_json(*writer, "ack_count", edt_ext->ack_count);
      write_json(*writer, "avg_blocked_client_count", edt_ext->blocked_client_count / edt_ext->count);
      write_json(*writer, "avg_busy_client_count", edt_ext->busy_client_count / edt_ext->count);
      write_json(*writer, "new_event_count", edt_ext->new_event_count);
      write_json(*writer, "added_event_count", edt_ext->added_event_count);
      write_json(*writer, "skip_event_count", edt_ext->skip_event_count);
      writer->EndObject();
   }
}

/**
 * @brief Generates a string from the timed event thread extension
 *
 * generates a string from the extension and returns it.
 *
 * @param message the output line, the text is appended
 * @param monitoring_extension the extension structure
 * @param time length of the measurement interval
 * @param writer the JSON writer of the record, nullptr without JSON output
 * @return nothing
 *
 * @note MT-NOTE: ext_tet_output() is MT safe
 */

static void ext_tet_output(std::string &message, void *monitoring_extension, double time,
                           rapidjson::Writer<rapidjson::StringBuffer> *writer) {
   auto *tet_ext = (m_tet_t *) monitoring_extension;

   ocs::uti::sprintf_append(message, MSG_UTI_MONITOR_TETEXT_FF,
                            ((double) tet_ext->event_count) / tet_ext->count,
                            tet_ext->exec_count / time
   );

   if (writer != nullptr) {
      writer->Key("extensions");
      writer->StartObject();
      write_json(*writer, "pending_events", tet_ext->event_count);
      write_json(*writer, "executed_events", tet_ext->exec_count);
      writer->EndObject();
   }
}

