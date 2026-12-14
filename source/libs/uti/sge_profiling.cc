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
 * @brief Implementation of runtime profiling, see @ref uti_profiling
 */

#include <cstdarg>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/times.h>
#include <unistd.h>
#include <pthread.h>

#include "uti/msg_utilib.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_profiling.h"
#include "uti/sge_log.h"
#include "uti/sge_lock_fifo.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_Alloc.h"

/** @brief Maps a thread id to its name, and remembers whether it profiles
 *
 * One entry per thread in the process wide profiling array.
 */
typedef struct {
   const char *thrd_name;   ///< name of the thread
   pthread_t thrd_id;       ///< id of the thread
   bool prof_is_active;     ///< true while this thread collects profiling data
   int is_terminated;       ///< non-zero once the thread has ended, so the slot can be reused
} sge_thread_info_t;

static int sge_prof_array_initialized = 0;

static void prof_info_init(prof_level level, pthread_t thread_id);

static void prof_info_level_init(prof_level i, int thread_num);

static void prof_reset_thread(int thread_num, prof_level level);

static void init_array(pthread_t num);

static void init_array_first();

static void init_thread_info();

static int get_prof_info_thread_id(pthread_t thread_num);

static void sge_prof_cleanup();

static sge_prof_info_t **theInfo = nullptr;
static sge_thread_info_t *thrdInfo = nullptr;

static pthread_mutex_t thrdInfo_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t thread_id_key;

static bool profiling_enabled = true;

static pthread_once_t prof_once = PTHREAD_ONCE_INIT;

/// size of the profiling array, i.e. the largest number of threads that can profile
constexpr int MAX_THREAD_NUM = MAX_TOTAL_COMPONENT_THREADS;

/**
 * @brief Enables/disables profiling
 *
 * Enables/disables profiling completely.  Profiling is enabled by
 * default.  This method is the fix to Issue 1471.
 *
 * @param enabled true to enable profiling, false to disable it
 *
 * @note MT-NOTE: sge_prof_set_enabled() is MT safe only if called before any other
 *       profiling calls
 */
void sge_prof_set_enabled(bool enabled) {
   profiling_enabled = enabled;
}

/**
 * @brief Inititalizes the profiling array
 *
 * Initializes the profiling array.
 *
 * @note MT-NOTE: prof_thread_local_once_init() is MT safe only if called before any other
 *       profiling calls other than sge_prof_set_enabled()
 */
static void prof_thread_local_once_init() {
   if (!profiling_enabled) {
      return;
   }

   init_thread_info();
   init_array_first();
   init_array(pthread_self());
}

static void
prof_mt_init() {
   pthread_once(&prof_once, prof_thread_local_once_init);
}

/** @brief Runs `prof_mt_init()` once per thread, from its constructor
 *
 * A thread local instance makes the per thread profiling setup happen on first
 * use, without every thread having to remember to call it.
 */
class ProfThreadInit {
public:
   ProfThreadInit() {
      prof_mt_init();
   }
   ~ProfThreadInit() {
      sge_prof_cleanup();
   }
};

// although not used the constructor call has the side effect to initialize the pthread_key => do not delete
static ProfThreadInit prof_obj{};


/**
 * @brief Append a formatted error message to the caller's error text, if the caller wants one
 *
 * Only called on an error, so a measurement that succeeds never touches a string.
 *
 * @param error the caller's error text, the message is appended to it; nullptr discards the message
 * @param format printf format of the message, usually a `MSG_PROF_...` text
 * @param ... the arguments of @p format
 * @return nothing
 */
static void
append_error(std::string *error, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void
append_error(std::string *error, const char *format, ...) {
   if (error != nullptr) {
      va_list ap;
      va_start(ap, format);
      ocs::uti::vsprintf_append(*error, format, ap);
      va_end(ap);
   }
}

/**
 * @brief Implementation of both forms of prof_set_level_name()
 *
 * @param level level to edit
 * @param name new name for the level
 * @param error error messages are appended here; nullptr discards them
 * @return true on success, false on error
 */
static bool
prof_set_level_name_intern(prof_level level, const char *name, std::string *error) {
   bool ret = true;

   if (level >= SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_set_level_name", level);
      ret = false;
   } else if (name == nullptr) {
      append_error(error, MSG_PROF_NULLLEVELNAME_S, "prof_set_level_name");
      ret = false;
   } else {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         ret = false;
      } else {
         theInfo[thread_num][level].name = name;
      }
   }

   return ret;
}

/**
 * @brief Set name of a custom level
 *
 * Set the name of a custom profiling level.
 *
 * @param level level to edit
 * @param name new name for level; it is stored, not copied, and must outlive the profiling of the thread
 * @param error error messages are appended here, its content is kept
 * @return true on success, else false and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_set_level_name() is MT safe
 */
bool
prof_set_level_name(prof_level level, const char *name, std::string &error) {
   return prof_set_level_name_intern(level, name, &error);
}

/**
 * @brief Set name of a custom level, without an error text
 *
 * @param level level to edit
 * @param name new name for level; it is stored, not copied, and must outlive the profiling of the thread
 * @return true on success, else false
 *
 * @note MT-NOTE: prof_set_level_name() is MT safe
 */
bool
prof_set_level_name(prof_level level, const char *name) {
   return prof_set_level_name_intern(level, name, nullptr);
}

/**
 * @brief Is profiling active?
 *
 * Returns true, if profiling is active, else false.
 *
 * @param level the level to query, see @ref uti_profiling_levels
 *
 * @return true when profiling is active for @p level
 *
 * @note MT-NOTE: prof_is_active() is MT safe
 *
 * @see #prof_stop
 */
bool prof_is_active(prof_level level) {
   int thread_num;
   pthread_t thread_id;
   bool ret = false;

   if (profiling_enabled && (level <= SGE_PROF_ALL)) {
      thread_id = pthread_self();

      thread_num = get_prof_info_thread_id(thread_id);
      if ((thread_num >= 0) && (thread_num < MAX_THREAD_NUM)) {
         ret = theInfo[thread_num][level].prof_is_started;
      }
   }

   return ret;
}

static bool prof_reset_intern(prof_level level, std::string *error);

static bool prof_start_measurement_intern(prof_level level, std::string *error);

static bool prof_stop_measurement_intern(prof_level level, std::string *error);

/**
 * @brief Implementation of both forms of prof_start()
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here; nullptr discards them
 * @return true on success, false on error
 */
static bool
prof_start_intern(prof_level level, std::string *error) {
   bool ret = true;

   if (level > SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_start", level);
      ret = false;
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_start");
         ret = false;
      } else if (theInfo[thread_num][level].prof_is_started) {
         append_error(error, MSG_PROF_ALREADYACTIVE_S, "prof_start");
         ret = false;
      } else {
         struct tms tms_buffer{};
         const clock_t start_time = times(&tms_buffer);

         if (level == SGE_PROF_ALL) {
            for (int i = SGE_PROF_OTHER; i <= SGE_PROF_ALL; i++) {
               /* get start time */
               theInfo[thread_num][i].start_clock = start_time;

               /* initialize names and reset all data */
               ret = prof_reset_intern(static_cast<prof_level>(i), error);

               theInfo[thread_num][i].prof_is_started = true;

               theInfo[thread_num][i].ever_started = true;
            }
         } else {
            /* get start time */
            theInfo[thread_num][level].start_clock = start_time;

            /* initialize names and reset all data */
            ret = prof_reset_intern(level, error);

            theInfo[thread_num][level].prof_is_started = true;
            // SGE_PROF_ALL marks that some level of the thread is active, which is what
            // thread_output_profiling() asks; prof_stop() clears it with the last level (CS-3056)
            theInfo[thread_num][SGE_PROF_ALL].prof_is_started = true;

            theInfo[thread_num][level].ever_started = true;
         }

         /* we have no actual profiling level */
         theInfo[thread_num][SGE_PROF_ALL].akt_level = SGE_PROF_NONE;

         /* implicitly start the OTHER level */
         prof_start_measurement_intern(SGE_PROF_OTHER, error);
      }
   }

   return ret;
}

/**
 * @brief Start profiling
 *
 * Enables profiling. All internal variables are reset to 0.
 * Performance measurement has to be started and stopped by
 * calling prof_start_measurement() or prof_stop_measurement().
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here, its content is kept
 * @return true on success, else false and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_start() is MT safe
 *
 * @see #prof_stop, #prof_start_measurement, #prof_stop_measurement
 */
bool
prof_start(prof_level level, std::string &error) {
   return prof_start_intern(level, &error);
}

/**
 * @brief Start profiling, without an error text
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @return true on success, else false
 *
 * @note MT-NOTE: prof_start() is MT safe
 */
bool
prof_start(prof_level level) {
   return prof_start_intern(level, nullptr);
}

/**
 * @brief Implementation of both forms of prof_stop()
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here; nullptr discards them
 * @return true on success, false on error
 */
static bool
prof_stop_intern(prof_level level, std::string *error) {
   bool ret = true;

   if (level > SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_stop", level);
      ret = false;
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_stop");
         ret = false;
      } else if (!theInfo[thread_num][level].prof_is_started) {
         append_error(error, MSG_PROF_NOTACTIVE_S, "prof_stop");
         ret = false;
      } else {
         prof_stop_measurement_intern(SGE_PROF_OTHER, error);

         if (level == SGE_PROF_ALL) {
            for (int i = SGE_PROF_OTHER; i <= SGE_PROF_ALL; i++) {
               theInfo[thread_num][i].prof_is_started = false;
            }
         } else {
            theInfo[thread_num][level].prof_is_started = false;

            // the thread is no longer active once its last level stops (CS-3056)
            bool any_started = false;
            for (int i = SGE_PROF_OTHER; i < SGE_PROF_ALL; i++) {
               any_started = any_started || theInfo[thread_num][i].prof_is_started;
            }
            if (!any_started) {
               theInfo[thread_num][SGE_PROF_ALL].prof_is_started = false;
            }
         }
      }
   }

   return ret;
}

/**
 * @brief Stop profiling
 *
 * Profiling is disabled.
 *
 * Subsequent calls to prof_start_measurement() or
 * prof_stop_measurement() will have no effect.
 *
 * Profiling can be re-enabled by calling prof_start().
 *
 * Stopping a single level also marks the thread inactive (SGE_PROF_ALL) when
 * no other level of the thread is started any more, so that its profiling
 * summary is no longer written.
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here, its content is kept
 * @return true on success, else false and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_stop() is MT safe
 *
 * @see #prof_start, #prof_start_measurement, #prof_stop_measurement
 */
bool
prof_stop(prof_level level, std::string &error) {
   return prof_stop_intern(level, &error);
}

/**
 * @brief Stop profiling, without an error text
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @return true on success, else false
 *
 * @note MT-NOTE: prof_stop() is MT safe
 */
bool
prof_stop(prof_level level) {
   return prof_stop_intern(level, nullptr);
}

/**
 * @brief Start or stop profiling of a level, see #prof_start and #prof_stop
 *
 * @param level the level to start or stop, see @ref uti_profiling_levels
 * @param error error messages are appended here, its content is kept
 * @param do_start true to start profiling, false to stop it
 * @return nothing
 */
void
prof_start_stop(prof_level level, std::string &error, bool do_start) {
   if (do_start) {
      prof_start_intern(level, &error);
   } else {
      prof_stop_intern(level, &error);
   }
}

/**
 * @brief Start or stop profiling of a level, without an error text
 *
 * @param level the level to start or stop, see @ref uti_profiling_levels
 * @param do_start true to start profiling, false to stop it
 * @return nothing
 */
void
prof_start_stop(prof_level level, bool do_start) {
   if (do_start) {
      prof_start_intern(level, nullptr);
   } else {
      prof_stop_intern(level, nullptr);
   }
}

/**
 * @brief Implementation of both forms of prof_start_measurement()
 *
 * On the hot path: without an error no string is touched.
 *
 * @param level level to process
 * @param error error messages are appended here; nullptr discards them
 * @return true on success, false on error
 */
static bool
prof_start_measurement_intern(prof_level level, std::string *error) {
   bool ret = true;

   if (level >= SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_start_measurement", level);
      ret = false;
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_start_measurement");
         ret = false;
      } else if (!theInfo[thread_num][level].prof_is_started) {
         append_error(error, MSG_PROF_NOTACTIVE_S, "prof_start_measurement");
         ret = false;
      } else if (theInfo[thread_num][SGE_PROF_ALL].akt_level == level) {
         /* multiple start_measurement calls within one level are allowed */
         theInfo[thread_num][level].nested_calls++;
      } else if (theInfo[thread_num][level].pre != SGE_PROF_NONE) {
         /* we cannot yet handle cyclic measurements between multiple levels
          * produce an error and stop profiling
          */
         append_error(error, MSG_PROF_CYCLICNOTALLOWED_SD, "prof_start_measurement", level);
         prof_stop_intern(level, error);
         ret = false;
      } else {
         theInfo[thread_num][level].pre = theInfo[thread_num][SGE_PROF_ALL].akt_level;
         theInfo[thread_num][SGE_PROF_ALL].akt_level = level;

         theInfo[thread_num][level].start = times(&(theInfo[thread_num][level].tms_start));
         /* when we start a level, we have no sub usage */
         theInfo[thread_num][level].sub = 0;
         theInfo[thread_num][level].sub_utime = 0;
         theInfo[thread_num][level].sub_stime = 0;
      }
   }

   return ret;
}

/**
 * @brief Start measurement
 *
 * Starts measurement of performance data.
 * Retrieves and stores current time and usage information.
 *
 * @param level level to process
 * @param error error messages are appended here, its content is kept
 * @return true on success, else false and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_start_measurement() is MT safe
 *
 * @see #prof_stop_measurement
 */
bool
prof_start_measurement(prof_level level, std::string &error) {
   return prof_start_measurement_intern(level, &error);
}

/**
 * @brief Start measurement, without an error text; what #PROF_START_MEASUREMENT calls
 *
 * @param level level to process
 * @return true on success, else false
 *
 * @note MT-NOTE: prof_start_measurement() is MT safe
 */
bool
prof_start_measurement(prof_level level) {
   return prof_start_measurement_intern(level, nullptr);
}

/**
 * @brief Implementation of both forms of prof_stop_measurement()
 *
 * On the hot path: without an error no string is touched.
 *
 * @param level level to process
 * @param error error messages are appended here; nullptr discards them
 * @return true on success, false on error
 */
static bool
prof_stop_measurement_intern(prof_level level, std::string *error) {
   bool ret = true;

   if (level >= SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_stop_measurement", level);
      ret = false;
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_stop_measurement");
         ret = false;
      } else if (!theInfo[thread_num][level].prof_is_started) {
         append_error(error, MSG_PROF_NOTACTIVE_S, "prof_stop_measurement");
         ret = false;
      } else {
         if (theInfo[thread_num][level].nested_calls > 0) {
            theInfo[thread_num][level].nested_calls--;
         } else {
            theInfo[thread_num][level].end = times(&(theInfo[thread_num][level].tms_end));
            const clock_t time = theInfo[thread_num][level].end - theInfo[thread_num][level].start;
            const clock_t utime =
               theInfo[thread_num][level].tms_end.tms_utime - theInfo[thread_num][level].tms_start.tms_utime;
            const clock_t stime =
               theInfo[thread_num][level].tms_end.tms_stime - theInfo[thread_num][level].tms_start.tms_stime;

#if 0
            if (time < (utime + stime)) {
               DPRINTF("---> utime + stime > time, difference is %d clock ticks\n", (utime + stime) - time);
            }
#endif
            theInfo[thread_num][level].total += time;
            theInfo[thread_num][level].total_utime += utime;
            theInfo[thread_num][level].total_stime += stime;


            if (theInfo[thread_num][level].pre != SGE_PROF_NONE) {
               prof_level pre = theInfo[thread_num][level].pre;

               theInfo[thread_num][pre].sub += time;
               theInfo[thread_num][pre].sub_utime += utime;
               theInfo[thread_num][pre].sub_stime += stime;

               theInfo[thread_num][pre].sub_total += time;
               theInfo[thread_num][pre].sub_total_utime += utime;
               theInfo[thread_num][pre].sub_total_stime += stime;

               theInfo[thread_num][SGE_PROF_ALL].akt_level = theInfo[thread_num][level].pre;
               theInfo[thread_num][level].pre = SGE_PROF_NONE;
            } else {
               theInfo[thread_num][SGE_PROF_ALL].akt_level = SGE_PROF_NONE;
            }
         }
      }
   }

   return ret;
}

/**
 * @brief Stop measurement
 *
 * Stops measurement for a certain code block.
 * Retrieves and stores current time and usage information.
 * Sums up global usage information.
 *
 * @param level level to process
 * @param error error messages are appended here, its content is kept
 * @return true on success, else false and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_stop_measurement() is MT safe
 *
 * @see #prof_start_measurement
 */
bool
prof_stop_measurement(prof_level level, std::string &error) {
   return prof_stop_measurement_intern(level, &error);
}

/**
 * @brief Stop measurement, without an error text; what #PROF_STOP_MEASUREMENT calls
 *
 * @param level level to process
 * @return true on success, else false
 *
 * @note MT-NOTE: prof_stop_measurement() is MT safe
 */
bool
prof_stop_measurement(prof_level level) {
   return prof_stop_measurement_intern(level, nullptr);
}

/**
 * @brief Implementation of both forms of prof_reset()
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here; nullptr discards them
 * @return true on success, false on error
 */
static bool
prof_reset_intern(prof_level level, std::string *error) {
   bool ret = true;

   if (level > SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_reset", level);
      ret = false;
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_reset");
         ret = false;
      } else if (theInfo[thread_num][SGE_PROF_ALL].akt_level > SGE_PROF_OTHER) {
         append_error(error, MSG_PROF_RESETWHILEMEASUREMENT_S, "prof_reset");
         ret = false;
      } else {
         if (theInfo[thread_num][level].prof_is_started) {
            ret = prof_stop_measurement_intern(SGE_PROF_OTHER, error);
         }
         if (level == SGE_PROF_ALL) {
            for (int c = SGE_PROF_OTHER; c <= SGE_PROF_ALL; c++) {
               prof_reset_thread(thread_num, static_cast<prof_level>(c));
            }
         } else {
            prof_reset_thread(thread_num, level);
         }

         if (theInfo[thread_num][level].prof_is_started) {
            ret = prof_start_measurement_intern(SGE_PROF_OTHER, error);
         }
      }
   }

   return ret;
}

/**
 * @brief Reset usage information
 *
 * Reset usage and timing information to 0.
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here, its content is kept
 * @return true on success, else false and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_reset() is MT safe
 */
bool
prof_reset(prof_level level, std::string &error) {
   return prof_reset_intern(level, &error);
}

/**
 * @brief Reset usage information, without an error text
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @return true on success, else false
 *
 * @note MT-NOTE: prof_reset() is MT safe
 */
bool
prof_reset(prof_level level) {
   return prof_reset_intern(level, nullptr);
}

/**
 * @brief Reset usage information
 *
 * Reset usage and timing information for a single thread and level to 0.
 *
 * @param thread_num slot of the thread in the profiling array
 * @param level the single level to reset
 * @return nothing
 *
 * @note MT-NOTE: prof_reset_thread() is MT safe
 */
static void prof_reset_thread(int thread_num, prof_level level) {
   struct tms tms_buffer{};

   theInfo[thread_num][level].start = 0;
   theInfo[thread_num][level].end = 0;
   theInfo[thread_num][level].tms_start.tms_utime = 0;
   theInfo[thread_num][level].tms_start.tms_stime = 0;
   theInfo[thread_num][level].tms_start.tms_cutime = 0;
   theInfo[thread_num][level].tms_start.tms_cstime = 0;
   theInfo[thread_num][level].tms_end.tms_utime = 0;
   theInfo[thread_num][level].tms_end.tms_stime = 0;
   theInfo[thread_num][level].tms_end.tms_cutime = 0;
   theInfo[thread_num][level].tms_end.tms_cstime = 0;
   theInfo[thread_num][level].total = 0;
   theInfo[thread_num][level].total_utime = 0;
   theInfo[thread_num][level].total_stime = 0;

   theInfo[thread_num][level].pre = SGE_PROF_NONE;
   theInfo[thread_num][level].sub = 0;
   theInfo[thread_num][level].sub_utime = 0;
   theInfo[thread_num][level].sub_stime = 0;
   theInfo[thread_num][level].sub_total = 0;
   theInfo[thread_num][level].sub_total_utime = 0;
   theInfo[thread_num][level].sub_total_stime = 0;

   theInfo[thread_num][level].start_clock = times(&tms_buffer);
}

/** @brief Which time of the last measurement prof_measurement_intern() reads */
enum class MeasurementTime {
   WALLCLOCK,   ///< wallclock time
   UTIME,       ///< user CPU time
   STIME        ///< system CPU time
};

/**
 * @brief Implementation of the prof_get_measurement_*() functions
 *
 * @param function name of the public function, for the error messages
 * @param what which time to read
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here; nullptr discards them
 * @return the time in seconds, 0 on error
 */
static double
prof_measurement_intern(const char *function, MeasurementTime what, prof_level level, bool with_sub,
                        std::string *error) {
   double ret = 0.0;

   if (level >= SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, function, level);
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());
      clock_t clock = 0;

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, function);
      } else {
         const sge_prof_info_t &info = theInfo[thread_num][level];
         switch (what) {
            case MeasurementTime::WALLCLOCK:
               clock = info.end - info.start;
               if (!with_sub) {
                  clock -= info.sub;
               }
               break;
            case MeasurementTime::UTIME:
               clock = info.tms_end.tms_utime - info.tms_start.tms_utime;
               if (!with_sub) {
                  clock -= info.sub_utime;
               }
               break;
            case MeasurementTime::STIME:
               clock = info.tms_end.tms_stime - info.tms_start.tms_stime;
               if (!with_sub) {
                  clock -= info.sub_stime;
               }
               break;
         }
      }

      ret = clock * 1.0 / sysconf(_SC_CLK_TCK);
   }

   return ret;
}

/**
 * @brief Return wallclock of a measurement
 *
 * Returns the wallclock of the last measurement in seconds.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the wallclock time of the last measurement; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_measurement_wallclock() is MT safe
 */
double
prof_get_measurement_wallclock(prof_level level, bool with_sub, std::string &error) {
   return prof_measurement_intern("prof_get_measurement_wallclock", MeasurementTime::WALLCLOCK, level, with_sub,
                                  &error);
}

/**
 * @brief Return wallclock of a measurement, without an error text
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @return the wallclock time of the last measurement in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_measurement_wallclock() is MT safe
 */
double
prof_get_measurement_wallclock(prof_level level, bool with_sub) {
   return prof_measurement_intern("prof_get_measurement_wallclock", MeasurementTime::WALLCLOCK, level, with_sub,
                                  nullptr);
}

/**
 * @brief Return user cpu time of measurement
 *
 * Returns the user cpu time of the last measurement in seconds.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the user cpu time of the last measurement; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_measurement_utime() is MT safe
 */
double
prof_get_measurement_utime(prof_level level, bool with_sub, std::string &error) {
   return prof_measurement_intern("prof_get_measurement_utime", MeasurementTime::UTIME, level, with_sub, &error);
}

/**
 * @brief Return user cpu time of measurement, without an error text
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @return the user cpu time of the last measurement in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_measurement_utime() is MT safe
 */
double
prof_get_measurement_utime(prof_level level, bool with_sub) {
   return prof_measurement_intern("prof_get_measurement_utime", MeasurementTime::UTIME, level, with_sub, nullptr);
}

/**
 * @brief Return system cpu time of measurement
 *
 * Returns the system cpu time of the last measurement in seconds.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the system cpu time of the last measurement; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_measurement_stime() is MT safe
 */
double
prof_get_measurement_stime(prof_level level, bool with_sub, std::string &error) {
   return prof_measurement_intern("prof_get_measurement_stime", MeasurementTime::STIME, level, with_sub, &error);
}

/**
 * @brief Return system cpu time of measurement, without an error text
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @return the system cpu time of the last measurement in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_measurement_stime() is MT safe
 */
double
prof_get_measurement_stime(prof_level level, bool with_sub) {
   return prof_measurement_intern("prof_get_measurement_stime", MeasurementTime::STIME, level, with_sub, nullptr);
}

/**
 * @brief Implementation of both forms of prof_get_total_wallclock()
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here; nullptr discards them
 * @return the total wallclock time in seconds, 0 on error
 */
static double
prof_get_total_wallclock_intern(prof_level level, std::string *error) {
   double ret = 0.0;

   if (level >= SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_get_total_wallclock", level);
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_get_total_wallclock");
      } else if (!theInfo[thread_num][level].prof_is_started) {
         append_error(error, MSG_PROF_NOTACTIVE_S, "prof_get_total_wallclock");
      } else {
         struct tms tms_buffer{};
         const clock_t now = times(&tms_buffer);

         ret = (now - theInfo[thread_num][level].start_clock) * 1.0 / sysconf(_SC_CLK_TCK);
      }
   }

   return ret;
}

/**
 * @brief Get total wallclock time
 *
 * Returns the wallclock time since profiling was enabled in seconds.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @param error error messages are appended here, its content is kept
 * @return the total wallclock time of the profiling run; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_total_wallclock() is MT safe
 */
double
prof_get_total_wallclock(prof_level level, std::string &error) {
   return prof_get_total_wallclock_intern(level, &error);
}

/**
 * @brief Get total wallclock time, without an error text
 *
 * @param level the level to operate on, see @ref uti_profiling_levels
 * @return the total wallclock time of the profiling run in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_total_wallclock() is MT safe
 */
double
prof_get_total_wallclock(prof_level level) {
   return prof_get_total_wallclock_intern(level, nullptr);
}

/** @brief Which accumulated time prof_total_intern() reads */
enum class TotalTime {
   BUSY,    ///< busy time: wallclock time while a measurement was running
   UTIME,   ///< user CPU time
   STIME    ///< system CPU time
};

/**
 * @brief Accumulated time of one level of the calling thread
 *
 * The caller has checked @p level and the slot of the thread.
 *
 * @param what which time to read
 * @param thread_num slot of the calling thread in the profiling array
 * @param level a single level, not #SGE_PROF_ALL
 * @param with_sub include usage of subordinated measurements?
 * @return the time in seconds
 */
static double
level_total(TotalTime what, int thread_num, prof_level level, bool with_sub) {
   const sge_prof_info_t &info = theInfo[thread_num][level];
   clock_t clock = 0;

   switch (what) {
      case TotalTime::BUSY:
         clock = with_sub ? info.total : info.total - info.sub_total;
         break;
      case TotalTime::UTIME:
         clock = with_sub ? info.total_utime : info.total_utime - info.sub_total_utime;
         break;
      case TotalTime::STIME:
         clock = with_sub ? info.total_stime : info.total_stime - info.sub_total_stime;
         break;
   }

   return clock * 1.0 / sysconf(_SC_CLK_TCK);
}

/**
 * @brief Implementation of prof_get_total_busy(), prof_get_total_utime() and prof_get_total_stime()
 *
 * @param function name of the public function, for the error messages
 * @param what which time to read
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here; nullptr discards them
 * @return the time in seconds, 0 on error
 */
static double
prof_total_intern(const char *function, TotalTime what, prof_level level, bool with_sub, std::string *error) {
   double ret = 0.0;

   if (level > SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, function, level);
   } else if (profiling_enabled) {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, function);
      } else if (level == SGE_PROF_ALL) {
         for (int i = SGE_PROF_OTHER; i < SGE_PROF_ALL; i++) {
            ret += level_total(what, thread_num, static_cast<prof_level>(i), with_sub);
         }
      } else {
         ret = level_total(what, thread_num, level, with_sub);
      }
   }

   return ret;
}

/**
 * @brief Return total busy time
 *
 * Returns the total busy time since profiling was enabled in seconds.
 * Busy time is the time between starting and stopping a measurement, summed over every measurement.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the total busy time of the profiling run; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_total_busy() is MT safe
 */
double
prof_get_total_busy(prof_level level, bool with_sub, std::string &error) {
   return prof_total_intern("prof_get_total_busy", TotalTime::BUSY, level, with_sub, &error);
}

/**
 * @brief Return total busy time, without an error text
 *
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @return the total busy time of the profiling run in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_total_busy() is MT safe
 */
double
prof_get_total_busy(prof_level level, bool with_sub) {
   return prof_total_intern("prof_get_total_busy", TotalTime::BUSY, level, with_sub, nullptr);
}

/**
 * @brief Get total user cpu time
 *
 * Returns the user cpu time since profiling was enabled in seconds.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the total user cpu time of the profiling run; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_total_utime() is MT safe
 */
double
prof_get_total_utime(prof_level level, bool with_sub, std::string &error) {
   return prof_total_intern("prof_get_total_utime", TotalTime::UTIME, level, with_sub, &error);
}

/**
 * @brief Get total user cpu time, without an error text
 *
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @return the total user cpu time of the profiling run in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_total_utime() is MT safe
 */
double
prof_get_total_utime(prof_level level, bool with_sub) {
   return prof_total_intern("prof_get_total_utime", TotalTime::UTIME, level, with_sub, nullptr);
}

/**
 * @brief Get total system cpu time
 *
 * Returns the total system cpu time since profiling was enabled in seconds.
 * Resolution is clock ticks (_SC_CLK_TCK).
 *
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the total system cpu time of the profiling run; on error 0 and an error message is appended to @p error
 *
 * @note MT-NOTE: prof_get_total_stime() is MT safe
 */
double
prof_get_total_stime(prof_level level, bool with_sub, std::string &error) {
   return prof_total_intern("prof_get_total_stime", TotalTime::STIME, level, with_sub, &error);
}

/**
 * @brief Get total system cpu time, without an error text
 *
 * @param level level to process; #SGE_PROF_ALL sums up all levels
 * @param with_sub include usage of subordinated measurements?
 * @return the total system cpu time of the profiling run in seconds, 0 on error
 *
 * @note MT-NOTE: prof_get_total_stime() is MT safe
 */
double
prof_get_total_stime(prof_level level, bool with_sub) {
   return prof_total_intern("prof_get_total_stime", TotalTime::STIME, level, with_sub, nullptr);
}

/// format of one line of prof_get_info_string(): name, busy, utime, stime, utilization
#define PROF_GET_INFO_FORMAT "%-15.15s: wc = %10.3fs, utime = %10.3fs, stime = %10.3fs, utilization = %3.0f%%\n"

/**
 * @brief Append the summary line of one level to an info string
 *
 * @param level the level to report; its name must not be nullptr
 * @param info_string the line is appended here
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here; nullptr discards them
 * @return nothing
 */
static void
append_level_info(prof_level level, std::string &info_string, bool with_sub, std::string *error) {
   const int thread_num = get_prof_info_thread_id(pthread_self());

   const double busy = prof_total_intern("prof_get_total_busy", TotalTime::BUSY, level, with_sub, error);
   const double utime = prof_total_intern("prof_get_total_utime", TotalTime::UTIME, level, with_sub, error);
   const double stime = prof_total_intern("prof_get_total_stime", TotalTime::STIME, level, with_sub, error);
   const double utilization = busy > 0 ? (utime + stime) / busy * 100 : 0;

   ocs::uti::sprintf_append(info_string, PROF_GET_INFO_FORMAT, theInfo[thread_num][level].name, busy, utime, stime,
                            utilization);
}

/**
 * @brief Implementation of both forms of prof_get_info_string()
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here; nullptr discards them
 * @return the summary, valid until the next call for the same thread and level; for an invalid level the
 *         text of @p error, or nullptr when @p error is nullptr; nullptr on other errors
 */
static const char *
prof_get_info_string_intern(prof_level level, bool with_sub, std::string *error) {
   const char *ret = nullptr;

   if (level > SGE_PROF_ALL) {
      append_error(error, MSG_PROF_INVALIDLEVEL_SD, "prof_get_info_string", level);
      // as with the sge_dstring buffer before: the caller's error text is returned, nullptr when the caller has none
      if (error != nullptr) {
         ret = error->c_str();
      }
   } else if (!profiling_enabled) {
      ret = "Profiling disabled";
   } else {
      const int thread_num = get_prof_info_thread_id(pthread_self());

      if ((thread_num < 0) || (thread_num >= MAX_THREAD_NUM)) {
         append_error(error, MSG_PROF_MAXTHREADSEXCEEDED_S, "prof_get_info_string");
      } else if (level == SGE_PROF_ALL) {
         /* total summary: one line for each level, one line for summary */
         for (int i = SGE_PROF_OTHER; i <= SGE_PROF_ALL; i++) {
            /* clear previous contents, the capacity is kept for the next call */
            theInfo[thread_num][i].info_string.clear();
         }

         prof_stop_measurement_intern(SGE_PROF_OTHER, error);

         const double busy = prof_total_intern("prof_get_total_busy", TotalTime::BUSY, SGE_PROF_ALL, with_sub, error);
         const double utime =
            prof_total_intern("prof_get_total_utime", TotalTime::UTIME, SGE_PROF_ALL, with_sub, error);
         const double stime =
            prof_total_intern("prof_get_total_stime", TotalTime::STIME, SGE_PROF_ALL, with_sub, error);
         const double utilization = busy > 0 ? (utime + stime) / busy * 100 : 0;

         std::string &info_string = theInfo[thread_num][SGE_PROF_ALL].info_string;
         for (int i = SGE_PROF_OTHER; i < SGE_PROF_ALL; i++) {
            if (theInfo[thread_num][i].name != nullptr && theInfo[thread_num][i].ever_started) {
               append_level_info(static_cast<prof_level>(i), info_string, with_sub, error);
            }
         }

         prof_start_measurement_intern(SGE_PROF_OTHER, error);

         ocs::uti::sprintf_append(info_string, PROF_GET_INFO_FORMAT, "total", busy, utime, stime, utilization);
         ret = info_string.c_str();
      } else {
         std::string &info_string = theInfo[thread_num][level].info_string;

         /* clear previous contents, the capacity is kept for the next call */
         info_string.clear();

         if (theInfo[thread_num][level].name != nullptr) {
            append_level_info(level, info_string, with_sub, error);
            ret = info_string.c_str();
         }
      }
   }

   return ret;
}

/**
 * @brief Get informational message
 *
 * Returns a string containing the most interesting data, both for the
 * last measurement and for the total runtime:
 *    - wallclock of measurement
 *    - user cpu time of measurement
 *    - system cpu time of measurement
 *    - total wallclock time (runtime)
 *    - total busys time
 *    - utilization (busy time / wallclock time) * 100 %
 *
 * @code
 * The result can look like the following:
 * "wc = 0.190s, utime = 0.120s, stime = 0.000s, runtime 9515s, busy 105s,
 * utilization 1%"
 * @endcode
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @param error error messages are appended here, its content is kept
 * @return the summary in the per thread buffer of @p level, valid until the next call of prof_get_info_string()
 *         for the same thread and level; for an invalid level the text of @p error (valid while @p error is not
 *         changed); nullptr on other errors, with a message appended to @p error
 *
 * @note MT-NOTE: prof_get_info_string() is MT safe
 */
const char *
prof_get_info_string(prof_level level, bool with_sub, std::string &error) {
   return prof_get_info_string_intern(level, with_sub, &error);
}

/**
 * @brief Get informational message, without an error text
 *
 * @param level level to process
 * @param with_sub include usage of subordinated measurements?
 * @return the summary in the per thread buffer of @p level, valid until the next call of prof_get_info_string()
 *         for the same thread and level; nullptr on error
 *
 * @note MT-NOTE: prof_get_info_string() is MT safe
 */
const char *
prof_get_info_string(prof_level level, bool with_sub) {
   return prof_get_info_string_intern(level, with_sub, nullptr);
}


/** @brief Write the profiling summary of a level to the message file
 *
 * @param level the level to report, see @ref uti_profiling_levels
 * @param with_sub include the time spent in nested measurements
 * @param info text put in front of the figures, to say what was measured
 * @return true when something was written, false when profiling is not active
 */
bool prof_output_info(prof_level level, bool with_sub, const char *info) {
   DENTER(TOP_LAYER);

   bool ret = false;

   if (profiling_enabled && (level <= SGE_PROF_ALL)) {
      int thread_num;
      pthread_t thread_id;

      thread_id = pthread_self();
      thread_num = get_prof_info_thread_id(thread_id);

      if ((thread_num >= 0) && (thread_num < MAX_THREAD_NUM) && prof_is_active(level)) {
         const char *info_message = prof_get_info_string(level, with_sub);
         PROFILING("PROF(%d): %s%s", (int) thread_num, info, "");
         // the lines point into the info string of the thread, which is only reset below
         for (const std::string_view message : ocs::uti::Tokens(info_message, "\n")) {
            PROFILING("PROF(%d): %.*s", (int) thread_num, static_cast<int>(message.size()), message.data());
         }
         prof_reset(level);

         ret = true;
      }
   }

   DRETURN(ret);
}


/**
 * @brief Initialize the sge_prof_info_t struc array with default values
 *
 * initialize the sge_prof_info_t struct array with default values
 *
 * @return initialized sge_prof_info_t array for the given profiling level
 *
 * @note MT-NOTE: prof_info_init() is MT safe
 */
static void prof_info_init(prof_level level, pthread_t thread_id) {
   int thread_num;

   thread_num = get_prof_info_thread_id(thread_id);

   if (level <= SGE_PROF_ALL) {
      if (level == SGE_PROF_ALL) {
         int i;
         for (i = SGE_PROF_OTHER; i <= SGE_PROF_ALL; i++) {
            prof_info_level_init((prof_level)i, thread_num);
         }
      } else {
         prof_info_level_init(SGE_PROF_OTHER, thread_num);
      }

      theInfo[thread_num][SGE_PROF_ALL].akt_level = SGE_PROF_NONE;
   }
}

/**
 * @brief Initialize the record of one level of one thread with default values
 *
 * Sets the default name of the level and zeroes the figures. The info string is emptied; the records are
 * constructed by create_array() in init_array(), so the string is a valid, constructed object here.
 *
 * @param i the level to initialize
 * @param thread_num slot of the thread in the profiling array
 * @return nothing
 *
 * @note MT-NOTE: prof_info_level_init() is MT safe
 */
static void prof_info_level_init(prof_level i, int thread_num) {
   switch (i) {
      case SGE_PROF_OTHER:
         theInfo[thread_num][i].name = "other";
         break;
      case SGE_PROF_COMMUNICATION:
         theInfo[thread_num][i].name = "communication";
         break;
      case SGE_PROF_PACKING:
         theInfo[thread_num][i].name = "packing";
         break;
      case SGE_PROF_EVENTCLIENT:
         theInfo[thread_num][i].name = "eventclient";
         break;
      case SGE_PROF_EVENTMASTER:
         theInfo[thread_num][i].name = "eventmaster";
         break;
      case SGE_PROF_MIRROR:
         theInfo[thread_num][i].name = "mirror";
         break;
      case SGE_PROF_SPOOLING:
         theInfo[thread_num][i].name = "spooling";
         break;
      case SGE_PROF_SPOOLINGIO:
         theInfo[thread_num][i].name = "spooling-io";
         break;
      case SGE_PROF_JOBSCRIPT:
         theInfo[thread_num][i].name = "spooling-script";
         break;
      case SGE_PROF_GDI:
         theInfo[thread_num][i].name = "gdi";
         break;
      case SGE_PROF_GDI_REQUEST:
         theInfo[thread_num][i].name = "gdi_request";
         break;
      case SGE_PROF_HT_RESIZE:
         theInfo[thread_num][i].name = "ht-resize";
         break;
      case SGE_PROF_ALL:
         theInfo[thread_num][i].name = "all";
         break;
      default:
         theInfo[thread_num][i].name = nullptr; /* "custom"*/
         break;
   }

   theInfo[thread_num][i].nested_calls = 0;
   theInfo[thread_num][i].start = 0;
   theInfo[thread_num][i].end = 0;
   theInfo[thread_num][i].tms_start.tms_utime = 0;
   theInfo[thread_num][i].tms_start.tms_stime = 0;
   theInfo[thread_num][i].tms_start.tms_cutime = 0;
   theInfo[thread_num][i].tms_start.tms_cstime = 0;
   theInfo[thread_num][i].tms_end.tms_utime = 0;
   theInfo[thread_num][i].tms_end.tms_stime = 0;
   theInfo[thread_num][i].tms_end.tms_cutime = 0;
   theInfo[thread_num][i].tms_end.tms_cstime = 0;
   theInfo[thread_num][i].total = 0;
   theInfo[thread_num][i].total_utime = 0;
   theInfo[thread_num][i].total_stime = 0;

   theInfo[thread_num][i].pre = SGE_PROF_NONE;
   theInfo[thread_num][i].sub = 0;
   theInfo[thread_num][i].sub_utime = 0;
   theInfo[thread_num][i].sub_stime = 0;
   theInfo[thread_num][i].sub_total = 0;
   theInfo[thread_num][i].sub_total_utime = 0;
   theInfo[thread_num][i].sub_total_stime = 0;

   theInfo[thread_num][i].prof_is_started = false;
   theInfo[thread_num][i].start_clock = 0;
   theInfo[thread_num][i].ever_started = false;

   theInfo[thread_num][i].info_string.clear();
}

/**
 * @brief Allocate the sge_prof_info_t array of a thread
 *
 * Creates the array of thread slots (MAX_THREAD_NUM) on the first call and the value-initialised level array of
 * the thread @p num if it has none yet.
 *
 * @param num id of the thread that gets an entry, unless it has one already
 * @return nothing
 *
 * @note MT-NOTE: init_array() is MT safe
 */
static void init_array(pthread_t num) {
   DENTER(TOM_LAYER);

   int i, c;

   if (sge_prof_array_initialized == 0) {
      CRITICAL("Profiling array is not initialized!\n");
      ocs::TerminationManager::trigger_abort();
   }

   ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

   for (i = 0; i < MAX_THREAD_NUM; i++) {
      if (theInfo[i] != nullptr && theInfo[i][SGE_PROF_ALL].thread_id == num) {
         break;
      } else if (theInfo[i] == nullptr) {

         theInfo[i] = ocs::uti::create_array<sge_prof_info_t>(SGE_PROF_ALL + 1);

         for (c = 0; c <= SGE_PROF_ALL; c++) {
            theInfo[i][c].thread_id = num;
         }

         /* Rather than malloc'ing space for an int that we'll have to clean up
          * later, we just store the int directly in the thread local storage.
          * In order to keep Linux from complaining, the value we store must be
          * the same size as a void pointer, i.e. a long. */
         long storage = i;
         pthread_setspecific(thread_id_key, (void *) storage);

         prof_info_init(SGE_PROF_ALL, num);

         break;
      }
   }

   guard.unlock();

   DRETURN_VOID;

}

/**
 * @brief Per process initialization of the profiling array
 *
 * Creates the thread key and the zeroed array of per-thread profiling records, MAX_THREAD_NUM
 * entries, once per process.
 *
 * @note MT-NOTE: init_array_first() is MT safe
 */
static void init_array_first() {

   if (sge_prof_array_initialized == 0) {
      ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

      if (pthread_key_create(&thread_id_key, nullptr) == 0) {
         theInfo = ocs::uti::create_array<sge_prof_info_t *>(MAX_THREAD_NUM);
         sge_prof_array_initialized = 1;
      }

      guard.unlock();
   }

}

/**
 * @brief Creates the thread_info_t array
 *
 * Creates the zeroed thread_info_t array (thread name/id mapping)
 * for the number of MAX_THREAD_NUM threads. Must be called once
 * per process.
 *
 * @note MT-NOTE: init_thread_info() is MT safe
 */
static void init_thread_info() {

   if (!profiling_enabled) {
      return;
   }

   ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

   if (thrdInfo == nullptr) {
      thrdInfo = ocs::uti::create_array<sge_thread_info_t>(MAX_THREAD_NUM);
   }

   guard.unlock();

}

/**
 * @brief Set the thread name mapped to its id
 *
 * maps the name and the id of a thread
 * set the thread profiling status to false
 *
 * @note MT-NOTE: set_thread_info() is MT safe
 *
 * @param thread_id id of the thread to name
 * @param thread_name the name to record
*/
void set_thread_name(pthread_t thread_id, const char *thread_name) {

   int thread_num;

   if (!profiling_enabled) {
      return;
   }

   init_thread_info();

   init_array(thread_id);

   thread_num = get_prof_info_thread_id(thread_id);

   if ((thread_num >= 0) && (thread_num < MAX_THREAD_NUM)) {
      ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

      thrdInfo[thread_num].thrd_id = thread_id;
      thrdInfo[thread_num].thrd_name = thread_name;
      thrdInfo[thread_num].prof_is_active = false;
      thrdInfo[thread_num].is_terminated = 0;

      guard.unlock();
   }
}


/**
 * @brief Sets the profiling status for the thread
 *
 * set the thread profiling status of the thread with the given id
 *
 * @note MT-NOTE: set_thread_prof_status_by_id() is MT safe
 *
 * @param thread_id id of the thread
 * @param prof_status true to make the thread profile
*/
void set_thread_prof_status_by_id(pthread_t thread_id, bool prof_status) {

   int thread_num;

   if (!profiling_enabled) {
      return;
   }

   init_thread_info();

   thread_num = get_prof_info_thread_id(thread_id);

   ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

   if (thrdInfo[thread_num].thrd_id == thread_id) {
      thrdInfo[thread_num].prof_is_active = prof_status;
   }

   guard.unlock();
}


/**
 * @brief Sets the profiling status for the thread
 *
 * set the thread profiling status of the thread with the given id and name
 *
 * @return 0 on success or when profiling is disabled, 1 if thread_name is nullptr
 *
 * @note MT-NOTE: set_thread_prof_status_by_name() is MT safe
 *
 * @param thread_name name of the thread
 * @param prof_status true to make the thread profile
*/
int set_thread_prof_status_by_name(const char *thread_name, bool prof_status) {

   int i;

   if (!profiling_enabled) {
      return 0;
   } else if (thread_name == nullptr) {
      return 1;
   }

   init_thread_info();

   ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

   for (i = 0; i < MAX_THREAD_NUM; i++) {
      if (thrdInfo[i].thrd_name != nullptr) {
         if (strcmp(thrdInfo[i].thrd_name, thread_name) == 0) {
            thrdInfo[i].prof_is_active = prof_status;
         }
      }
   }

   guard.unlock();

   return 0;
}

/**
 * @brief Cleanup function for profiling, releases the profiling arrays
 *
 * Do not call directly: it is called automatically after main() returns (by the destructor of the
 * static object that also initializes profiling).
 *
 * @return nothing
 */
static void sge_prof_cleanup() {

   if (!profiling_enabled) {
      return;
   }

   ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

   pthread_key_delete(thread_id_key);

   if (theInfo != nullptr) {
      // destroy_array() runs the destructors, which release the info strings of every level
      for (int c = 0; c < MAX_THREAD_NUM; c++) {
         ocs::uti::destroy_array(theInfo[c]);
      }
      ocs::uti::destroy_array(theInfo);
   }
   ocs::uti::destroy_array(thrdInfo);

   sge_prof_array_initialized = 0;

   guard.unlock();

}

/**
 * @brief Returns the status of a thread
 *
 * returns the profiling status of a thread
 *
 * @note MT-NOTE: thread_prof_active_by_id() is MT safe
 *
 * @param thread_id id of the thread
 * @return true when this thread collects profiling data
*/
bool thread_prof_active_by_id(pthread_t thread_id) {

   int thread_num;
   bool ret = false;

   if (profiling_enabled) {
      init_thread_info();

      thread_num = get_prof_info_thread_id(thread_id);

      if ((thread_num >= 0) && (thread_num < MAX_THREAD_NUM)) {
         ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

         ret = thrdInfo[thread_num].prof_is_active;

         guard.unlock();
      }
   }

   return ret;

}


/**
 * @brief Returns the status of a thread
 *
 * returns the profiling status of a thread
 *
 * @note MT-NOTE: thread_prof_active_by_name() is MT safe
 *
 * @param thread_name name of the thread
 * @return true when this thread collects profiling data
*/
bool thread_prof_active_by_name(const char *thread_name) {

   bool ret = false;

   if (profiling_enabled && (thread_name != nullptr)) {
      int c;

      init_thread_info();

      ocs::uti::ScopedMutex guard("thrdInfo_mutex", &thrdInfo_mutex);

      for (c = 0; c < MAX_THREAD_NUM; c++) {
         if (thrdInfo[c].thrd_name != nullptr && strstr(thrdInfo[c].thrd_name, thread_name)) {
            ret = thrdInfo[c].prof_is_active;
            break;
         }
      }

      guard.unlock();
   }

   return ret;
}


static int get_prof_info_thread_id(pthread_t thread_num) {
   long ret = -1;

   ret = (long) pthread_getspecific(thread_id_key);

   return (int) ret;
}

/**
 * @brief Start profiling for thread
 *
 * Checks if profiling has been enabled for the current thread.
 * If yes, starts profiling for all levels.
 * If profiling has been disabled for the current thread, profiling
 * is disabled for all levels.
 *
 * @return nothing
 *
 * @note MT-NOTE: thread_start_stop_profiling() is MT safe
 */
void
thread_start_stop_profiling() {
   if (!profiling_enabled) {
      return;
   }

   if (thread_prof_active_by_id(pthread_self())) {
      prof_start(SGE_PROF_ALL);
   } else {
      prof_stop(SGE_PROF_ALL);
   }
}

/**
 * @brief Output profiling info for thread
 *
 * Outputs profiling information for the current thread.
 * Information for all active profiling levels is dumped.
 * The first line dumped is a sort of title, that can/should be used
 * to identify the thread.
 *
 * The variable next_prof_output will be set by this function.
 * This variable should be initialized to 0 (zero) by the caller before the
 * first call of this function.
 *
 * @param title title to print as first line
 * @param next_prof_output time of next profiling output
 *
 * @note MT-NOTE: thread_output_profiling() is MT safe
 *
 * @see #prof_output_info
 */
void
thread_output_profiling(const char *title, uint64_t *next_prof_output) {
   if (prof_is_active(SGE_PROF_ALL)) {
      uint64_t now = sge_get_gmt64();

      if (*next_prof_output == 0) {
         unsigned int seed = (unsigned int)(unsigned long)(pthread_self());
         *next_prof_output = now + sge_gmt32_to_gmt64(rand_r(&seed) % 20);
      } else {
         if (now >= *next_prof_output) {
            prof_output_info(SGE_PROF_ALL, false, title);
            *next_prof_output = now + sge_gmt32_to_gmt64(60);
         }
      }
   }
}
