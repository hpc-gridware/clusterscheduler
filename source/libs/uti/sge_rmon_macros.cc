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
 * @brief Implementation of the RMON debug tracing layer
 */

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fnmatch.h>
#include <pthread.h>
#include <sstream>
#include <string_view>
#include <thread>

#include "uti/msg_utilib.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_DebugParam.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_Alloc.h"

#include <sge_time.h>

#include "uti/sge_rmon_monitoring_level.h"
#include "uti/ocs_strerror.h"

/// default monitoring type compiled into this translation unit
#define DEBUG RMON_LOCAL

/** @brief Buffer sizing */
enum {
    RMON_BUF_SIZE = 5120 ///< size of the buffer used for monitoring messages
};

/// currently enabled debug classes per layer
monitoring_level RMON_DEBUG_ON = {{0L, 0L, 0L, 0L, 0L, 0L, 0L, 0L}};
/// saved copy of #RMON_DEBUG_ON, used while tracing is temporarily suppressed
monitoring_level RMON_DEBUG_ON_STORAGE = {{0L, 0L, 0L, 0L, 0L, 0L, 0L, 0L}};

static constexpr char empty[] = "    ";

u_long rmon_mtype = RMON_NONE;
static FILE *rmon_fp;
/// receives the messages of DPRINTF_LAYER instead of the trace output, see rmon_set_message_hook()
static std::atomic<rmon_message_hook_t> rmon_message_hook{nullptr};

static void mwrite(char *message, const char *thread_name, int thread_id);

static int set_debug_level_from_env();

static int set_debug_target_from_env();

static void rmon_mprintf_va(const char *fmt, va_list args);

static pthread_key_t rmon_helper_key;
static pthread_once_t rmon_helper_key_once = PTHREAD_ONCE_INIT;

static void rmon_helper_key_init();

static void rmon_helper_key_destroy(void *ctx);

/** @brief Thread local helper holding the thread name and id for trace output
 *
 * @return the calling thread's helper, allocated on first use
 */
rmon_helper_t *rmon_get_helper() {
    pthread_once(&rmon_helper_key_once, rmon_helper_key_init);
    auto *helper = (rmon_helper_t *) pthread_getspecific(rmon_helper_key);
    if (helper == nullptr) {
        helper = ocs::uti::create<rmon_helper_t>();
        pthread_setspecific(rmon_helper_key, helper);
    }
    return helper;
}

/** @brief Create the thread specific key of the trace helpers; runs once per process */
static void rmon_helper_key_init() {
    pthread_key_create(&rmon_helper_key, rmon_helper_key_destroy);
}

/**
 * @brief Destroy the trace helper of an exiting thread
 *
 * Registered with `pthread_key_create()`; the helper was made with ocs::uti::create() in rmon_get_helper().
 *
 * @param ctx the thread's rmon_helper_t
 */
static void rmon_helper_key_destroy(void *ctx) {
    auto *helper = static_cast<rmon_helper_t *>(ctx);
    ocs::uti::destroy(helper);
}

/**
 * @brief The RMON library is a set of functions, which do allow monitoring of
 *
 * The RMON library is a set of functions, which do allow monitoring of
 * of application execution. The functions provided, however, should not
 * be used directly. Rather the RMON functions are utilized by a set of
 * monitoring macros, like 'DENTER' or 'DRETURN'/'DRETURN_VOID'.
 *
 * If monitoring is active, the RMON functions do get called very frequently.
 * Hence, the overhead caused by monitoring needs to be minimal. For this
 * reason, access to external global and static global variables is NOT
 * synchronized through a mutex! Not using a lock of type 'pthread_mutex_t'
 * also means that the RMON functions are async-signal safe.
 *
 * To use RMON library in a multi threaded environment, some restrictions
 * must be followed strictly! It is of utmost importance, that the function
 * 'rmon_mopen()' is ONLY invoked from exactly one thread. The thread which
 * is calling 'rmon_mopen()' must be the ONLY thread at this point in time.
 * 'DENTER_MAIN' is the only macro from which 'rmon_mopen()' is called. The
 * macro 'DENTER_MAIN' is used at the beginning of a main function. At this
 * point in time, the so called main-thread is the only thread.
 *
 * It is safe to call the remaining RMON functions, like 'rmon_menter()' or
 * 'rmon_mexit()', from within multiple threads. 'rmon_mopen()' is the only
 * RMON function which does change the critical global variables 'rmon_fp' and
 * 'RMON_DEBUG_ON'; 'rmon_mtype' is also switched by 'rmon_disable()' and
 * 'rmon_enable()'. Both globals are read without a lock by the inline
 * 'rmon_condition()'. 'rmon_menter()' and 'rmon_mexit()' are called through
 * ocs::uti::TraceScope, which the macro 'DENTER' creates: its constructor
 * writes the entry, its destructor the exit. 'DRETURN'/'DRETURN_VOID' only
 * store their line in the scope, so the exit names the return point.
 */

// rmon_condition() is inline in sge_rmon_monitoring_level.h

/**
 * @brief Write the entry of a function, labelled with the calling thread
 *
 * What DENTER wrote inline before CS-3533.
 *
 * @param name name of the function or program
 * @param with_thread true to look up the component's thread name and id, false to write none
 */
void
ocs::uti::TraceScope::write_enter(const char *const name, const bool with_thread) {
   const char *thread_name = with_thread ? component_get_thread_name() : nullptr;
   rmon_menter(name, thread_name, thread_name != nullptr ? component_get_thread_id() : -1);
}

/**
 * @brief Write the exit of a function, labelled with the calling thread
 *
 * What DRETURN wrote inline before CS-3533. The thread name is looked up again, it may have been set since the
 * entry. Called from the destructor of TraceScope, also while an exception unwinds the stack, so nothing may
 * escape: an exception thrown while writing (e.g. std::bad_alloc) drops the exit record instead of terminating
 * the process.
 *
 * @param func name of the function
 * @param file source file of the DENTER
 * @param line line of the DRETURN that left the function, else that of the DENTER
 * @param with_thread true to look up the component's thread name and id, false to write none
 */
void
ocs::uti::TraceScope::write_exit(const char *const func, const char *const file, const int line,
                                 const bool with_thread) {
   try {
      const char *thread_name = with_thread ? component_get_thread_name() : nullptr;
      rmon_mexit(func, file, line, thread_name, thread_name != nullptr ? component_get_thread_id() : -1);
   } catch (...) {
      // a trace record is not worth a std::terminate() from a destructor
   }
}

/**
 * @brief Check if monitoring is enabled
 *
 * Check if monitoring is enabled. Note that even if monitoring is enabled
 * no actual monitoring output may be generated. Generation of monitoring
 * output is controlled by 'rmon_condition()'.
 *
 * @return 1 when monitoring is enabled, 0 when it is disabled
 *
 * @note MT-NOTE: 'rmon_is_enabled()' is MT safe with exceptions. See introduction!
 */
int rmon_is_enabled() {
    return ((rmon_mtype == RMON_LOCAL) ? 1 : 0);
}

/** @brief Switch monitoring off for this process */
void rmon_disable() {
   rmon_mtype = RMON_NONE;
}

/** @brief Switch monitoring on for this process */
void rmon_enable() {
   rmon_mtype = RMON_LOCAL;
}


/**
 * @brief Open, i.e. initialize monitoring
 *
 * Initialize monitoring. Clear all monitoring levels. Set monitoring levels
 * according to 'SGE_DEBUG_LEVEL' environment variable. Set monitoring
 * target (i.e. output stream) according to 'SGE_DEBUG_TARGET' environment
 * variable. Enable monitoring.
 *
 * @note The function used to take `argc` and `argv` to discourage calling it
 *       outside a main function. Those parameters are gone; the convention
 *       that only `DENTER_MAIN` calls it remains.
 *
 *
 * @note MT-NOTE: 'rmon_mopen()' is NOT MT safe. See introduction!
 */
void rmon_mopen() {
    rmon_mlclr(&RMON_DEBUG_ON);
    rmon_fp = stderr;

    (void) set_debug_level_from_env();
    int ret = set_debug_target_from_env();

    if (ret != 0) {
        exit(-1);
    }
    rmon_mtype = RMON_LOCAL;
}

/**
 * @brief Monitor function entry
 *
 * Monitor function entry. Generate function entry message.
 *
 * @param func name of the function being entered
 * @param thread_name name of the calling thread
 * @param thread_id id of the calling thread
 *
 * @note MT-NOTE: 'rmon_menter()' is MT safe with exceptions. See introduction!
 */

void rmon_menter(const char *func, const char *thread_name, int thread_id) {
    char msgbuf[RMON_BUF_SIZE];
    snprintf(msgbuf, sizeof(msgbuf), "--> %s() {\n", func);
    mwrite(msgbuf, thread_name ? thread_name : "NA", thread_id);
}

/**
 * @brief Monitor function exit
 *
 * Monitor function exit. Generate function exit message.
 *
 * @param func name of the function
 * @param file source file the function is defined in
 * @param line source line of the call
 * @param thread_name name of the calling thread
 * @param thread_id id of the calling thread
 *
 * @note MT-NOTE: 'rmon_mexit()' is MT safe with exceptions. See introduction!
 */
void rmon_mexit(const char *func, const char *file, int line, const char *thread_name, int thread_id) {
    char msgbuf[RMON_BUF_SIZE];
    snprintf(msgbuf, sizeof(msgbuf), "<-- %s() %s %d }\n", func, file, line);
    mwrite(msgbuf, thread_name, thread_id);
}

/**
 * @brief Monitor function progress
 *
 * Monitor function progress. Generate function trace message.
 *
 * @param func name of the function
 * @param file source file the function is defined in
 * @param line source line of the call
 * @param thread_name name of the calling thread
 * @param thread_id id of the calling thread
 * @return nothing
 *
 * @note MT-NOTE: 'rmon_mtrace()' is MT safe with exceptions. See introduction!
 */
void rmon_mtrace(const char *func, const char *file, int line, const char *thread_name, int thread_id) {
    char msgbuf[RMON_BUF_SIZE];
    memcpy(msgbuf, empty, sizeof(empty));
    snprintf(&msgbuf[4], sizeof(msgbuf) - 4, "%s:%s:%d\n", func, file, line);
    mwrite(msgbuf, thread_name, thread_id);
}

/**
 * @brief Print formatted monitoring message
 *
 * Print formatted monitoring message.
 *
 * @param fmt printf style format string, followed by its arguments
 *
 * @note MT-NOTE: 'rmon_mprintf()' is MT safe with exceptions. See introduction!
 */
void rmon_mprintf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    rmon_mprintf_va(fmt, args);
    va_end(args);
}

/**
 * @brief Write a debug message of a given layer, the function behind DPRINTF_LAYER
 *
 * The caller has checked rmon_condition() for @p layer already. The message is formatted into a fixed buffer
 * and handed to the hook of rmon_set_message_hook() if one is set; otherwise it is written with the name of
 * @p func in front and labelled with the calling thread, followed by a newline unless it ends in one.
 * Writing takes only the lock of the output stream, so it can be called while locks of the caller are held,
 * as long as nothing called here waits for them.
 *
 * @param layer the layer of the message, one of the `*_LAYER` constants
 * @param func name of the calling function
 * @param fmt printf style format string, followed by its arguments
 *
 * @note MT-NOTE: rmon_mprintf_layer() is MT safe with exceptions, see the introduction
 */
void rmon_mprintf_layer(const int layer, const char *const func, const char *const fmt, ...) {
   char text[RMON_BUF_SIZE];
   va_list args;
   va_start(args, fmt);
   vsnprintf(text, sizeof(text), fmt, args);
   va_end(args);

   if (const rmon_message_hook_t hook = rmon_message_hook.load(std::memory_order_acquire); hook != nullptr) {
      hook(layer, text);
      return;
   }

   const size_t length = strlen(text);
   const char *const newline = length > 0 && text[length - 1] == '\n' ? "" : "\n";
   char msgbuf[RMON_BUF_SIZE];
   // bounded precisions keep the line within the buffer
   snprintf(msgbuf, sizeof(msgbuf), "%s%.200s: %.4800s%s", empty, func, text, newline);
   const char *thread_name = component_get_thread_name();
   mwrite(msgbuf, thread_name, thread_name != nullptr ? component_get_thread_id() : -1);
}

/**
 * @brief Send the messages of DPRINTF_LAYER to a function instead of the trace output
 *
 * For a program whose trace output has to go elsewhere, e.g. the shepherd, and for module tests that check
 * what was written. Only the messages of DPRINTF_LAYER are passed, and only those of layers that have
 * INFOPRINT enabled.
 *
 * @param hook the function, called in the thread that writes the message and possibly while that thread holds
 *             locks of the communication library, so it must not call into it; nullptr writes the trace output
 *             again
 *
 * @note MT-NOTE: rmon_set_message_hook() is MT safe
 */
void rmon_set_message_hook(const rmon_message_hook_t hook) {
   rmon_message_hook.store(hook, std::memory_order_release);
}

/**
 * @brief Switch on debug classes for a layer and monitoring for the process
 *
 * For programs that turn on the debug output of a layer themselves, e.g. through `SGE_COMMLIB_DEBUG`. Without a
 * preceding rmon_mopen() the output goes to stderr.
 *
 * @param layer the layer, one of the `*_LAYER` constants
 * @param debug_classes the classes to add, e.g. #INFOPRINT
 *
 * @note MT-NOTE: rmon_enable_layer() is not MT safe, like rmon_mopen() it is meant for the start of a program
 */
void rmon_enable_layer(const int layer, const u_long debug_classes) {
   if (layer < 0 || layer >= N_LAYER) {
      return;
   }
   RMON_DEBUG_ON.ml[layer] |= debug_classes;
   RMON_DEBUG_ON_STORAGE.ml[layer] |= debug_classes;
   if (rmon_fp == nullptr) {
      rmon_fp = stderr;
   }
   rmon_mtype = RMON_LOCAL;
}

/**
 * @brief Format a monitoring message and write it, labelled with the thread name of the helper if one is set
 *
 * @param fmt printf style format string
 * @param args the arguments of @p fmt
 * @return nothing
 */
static void rmon_mprintf_va(const char *fmt, va_list args) {
   char msgbuf[RMON_BUF_SIZE];
   const rmon_helper_t *helper = rmon_get_helper();
   memcpy(msgbuf, empty, sizeof(empty));
   vsnprintf(&msgbuf[4], (RMON_BUF_SIZE) -10, fmt, args);
   if (helper != nullptr && strlen(helper->thread_name) > 0) {
      mwrite(msgbuf, helper->thread_name, helper->thread_id);
   } else {
      mwrite(msgbuf, nullptr, -1);
   }
}

/**
 * @brief Write monitoring message
 *
 * Write monitoring message. The message is written to the output stream
 * associated with 'rmon_fp'. The output stream is flushed immediately.
 *
 * A prefix is added to 'message'. It does consist of a trace sequence number,
 * the PID and the thread ID of the calling thread.
 *
 * The time stamp is formatted into a fixed stack buffer, tracing must not allocate.
 *
 * @param message monitoring message
 * @param thread_name name of the calling thread, or nullptr to print the thread id of the caller instead
 * @param thread_id component thread id of the calling thread, -1 if unknown
 *
 * @note MT-NOTE: 'mwrite()' is MT safe with exceptions. See introduction!
 *       MT-NOTE:
 *       MT-NOTE: It is guaranteed that the output of different threads is not
 *       MT-NOTE: mingled.
 * @return nothing
 */
static void
mwrite(char *message, const char *thread_name, int thread_id) {

   // filter by thread name pattern
   if (const char *thread_name_pattern = ocs::DebugParam::get_thread_name_pattern();
       thread_name_pattern != nullptr && thread_name != nullptr &&
       fnmatch(thread_name_pattern, thread_name, 0) != 0) {
      return;
   }

   flockfile(rmon_fp);
   // tracing runs in every thread and must not allocate: format the time into a fixed buffer
   char time_buf[32];
   ocs_ctime64_to(time_buf, sizeof(time_buf), sge_get_gmt64());
   if (thread_name != nullptr) {
      fprintf(rmon_fp, "%-27s %16.16s %02d ", time_buf, thread_name, thread_id);
   } else {
      std::ostringstream oss_thread_id;
      oss_thread_id << std::this_thread::get_id();
      fprintf(rmon_fp, "%-27s %16.16s %02d ", time_buf, oss_thread_id.str().c_str(), thread_id);
   }
   fprintf(rmon_fp, "%s", message);
   fflush(rmon_fp);
   funlockfile(rmon_fp);
}

/**
 * @brief Set debug level from environment variable
 *
 * Set debug level. Read environment variable "SGE_DEBUG_LEVEL" and use it
 * to initialize debug levels. It must hold exactly one integer per layer, separated by whitespace; since
 * CS-3423 a word that is not an integer, a value out of range or a word after the last layer is an error
 * (with sscanf(), "2x 0 ..." and extra words were taken).
 *
 * @return 0 on success, ENOENT if the environment variable is not set, EINVAL for an unexpected format
 *
 * @note MT-NOTE: 'set_debug_level_from_env()' is MT safe with exceptions.
 *       MT-NOTE:  See introduction!
 */
static int set_debug_level_from_env() {
    const char *env = getenv("SGE_DEBUG_LEVEL");
    if (env == nullptr) {
        return ENOENT;
    }

    int l[N_LAYER];
    int i = 0;
    std::string_view rest{env};
    while (true) {
        const size_t start = rest.find_first_not_of(" \t\n\r\f\v");
        if (start == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(start);
        const size_t end = std::min(rest.find_first_of(" \t\n\r\f\v"), rest.size());
        if (i == N_LAYER || !ocs::uti::parse_number(rest.substr(0, end), l[i])) {
            printf("%s\n", MSG_RMON_ILLEGALDBUGLEVELFORMAT);
            return EINVAL;
        }
        i++;
        rest.remove_prefix(end);
    }
    if (i != N_LAYER) {
        printf("%s\n", MSG_RMON_ILLEGALDBUGLEVELFORMAT);
        return EINVAL;
    }

    for (i = 0; i < N_LAYER; i++) {
        rmon_mlputl(&RMON_DEBUG_ON, i, l[i]);
        rmon_mlputl(&RMON_DEBUG_ON_STORAGE, i, l[i]);
    }

    return 0;
}

/**
 * @brief Set debug target from environment variable
 *
 * Set debug target. Read environment variable "SGE_DEBUG_TARGET" and use it
 * to initialize debug output target.
 *
 * 'SGE_DEBUG_TARGET' may either be 'stdout', 'stderr' or a fully qualified
 * file name (that is file name and path). If a file name is given an
 * already existing file with the same name will be overwritten.
 *
 * @return 0 on success, EINVAL if the file name is invalid or the file cannot be opened
 *
 * @note MT-NOTE: 'set_debug_target_from_env()' is MT safe with exceptions.
 *       MT-NOTE: See introduction!
 */
static int set_debug_target_from_env() {
    const char *env = getenv("SGE_DEBUG_TARGET");
    if (env == nullptr) {
        return 0;
    }

    const char *s = env;
    if (strcmp(s, "stdout") == 0) {
        rmon_fp = stdout;
    } else if (strcmp(s, "stderr") == 0) {
        rmon_fp = stderr;
    } else if ((rmon_fp = fopen(s, "w")) == nullptr) {
        rmon_fp = stderr;
        fprintf(rmon_fp, MSG_RMON_UNABLETOOPENXFORWRITING_S, s);
        fprintf(rmon_fp, MSG_RMON_ERRNOXY_DS, errno, ocs_strerror(errno));
        return EINVAL;
    }

    return 0;
}
