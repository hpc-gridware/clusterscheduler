#pragma once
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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief RMON debug tracing macros: DENTER, DRETURN, DPRINTF
 */

#include <cstring>
#include <cstdarg>
#include <sys/types.h>

#include "uti/sge_rmon_monitoring_level.h"
#include "uti/ocs_TraceScope.h"
#include "uti/sge_component.h"

#include "comm/cl_commlib.h"

#ifndef NO_SGE_COMPILE_DEBUG

#if defined(SOLARIS)
#  include <note.h>
#endif

/** @brief Open monitoring and trace entry into a program's main function
 *
 * Opens monitoring with rmon_mopen() and then works like #DENTER, with @p program as the name in the entry.
 *
 * @param layer debug layer this translation unit belongs to
 * @param program name used in the trace output
 */
#define DENTER_MAIN(layer, program) \
   static const char *SGE_FUNC = program; \
   static const int xaybzc = layer; \
   rmon_mopen(); \
   ocs::uti::TraceScope ocs_trace_scope_(xaybzc, SGE_FUNC, __func__, __FILE__, __LINE__, true)

/** @brief Trace entry into a function, and its exit when the function is left
 *
 * Must be the first statement of the function. It creates an ocs::uti::TraceScope, which writes the entry if
 * #TRACE is switched on for the layer and the matching exit when the function is left in any way. #DRETURN and
 * #DRETURN_VOID are therefore optional: they record their own line for the exit, a plain return leaves the line
 * of the DENTER in it.
 *
 * @param layer debug layer this translation unit belongs to
 */
#define DENTER(layer) \
   static const int xaybzc = layer; \
   ocs::uti::TraceScope ocs_trace_scope_(xaybzc, __func__, __func__, __FILE__, __LINE__, true)

/** @brief As #DENTER, but without the thread name in the output
 *
 * For functions that the thread name lookup calls itself.
 *
 * @param layer debug layer this translation unit belongs to
 */
#define DENTER_(layer) \
   static const int xaybzc = layer; \
   ocs::uti::TraceScope ocs_trace_scope_(xaybzc, __func__, __func__, __FILE__, __LINE__, false)

/** @brief Return @p ret and record this line as the return point for the trace exit
 *
 * Optional since CS-3533: the TraceScope of #DENTER writes the exit on every way out of the function. DRETURN
 * stores its line in the scope, without a condition, so the exit names the return point; a plain return leaves
 * the line of the DENTER in the exit. Needs a #DENTER in the function, so the pair is enforced by the compiler.
 * Expands to one statement, also usable as the body of an `if` without braces.
 *
 * @param ret the value to return
 */
#define DRETURN(ret) \
   do { \
      ocs_trace_scope_.exit_line = __LINE__; \
      return ret; \
   } while (0)

/** @brief As #DRETURN, for a function that began with #DENTER_
 *
 * @param ret the value to return
 */
#define DRETURN_(ret) DRETURN(ret)

/** @brief Return from a void function and record this line as the return point for the trace exit
 *
 * Optional like #DRETURN; needs a #DENTER in the function.
 */
#define DRETURN_VOID \
   do { \
      ocs_trace_scope_.exit_line = __LINE__; \
      return; \
   } while (0)

/** @brief As #DRETURN_VOID, for a function that began with #DENTER_
 */
#define DRETURN_VOID_ DRETURN_VOID

/** @brief Trace that execution reached this point
 */
#define DTRACE \
   if (rmon_condition(xaybzc, TRACE)) { \
      const char *__thread_name = component_get_thread_name(); \
      int __thread_id = component_get_thread_id(); \
      if (__thread_name != nullptr) { \
         rmon_mtrace(__func__, __FILE__, __LINE__, __thread_name, __thread_id); \
      } else { \
         rmon_mtrace(__func__, __FILE__, __LINE__, nullptr, -1); \
      } \
   } \
   void()

/** @brief As #DTRACE, but without opening a trace level
 */
#define DTRACE_                                                                  \
   if (rmon_condition(xaybzc, TRACE)) {                                          \
      rmon_mtrace(__func__, __FILE__, __LINE__, nullptr, -1);                    \
   }

/** @brief True when #DPRINTF output would actually be written
 */
#define DPRINTF_IS_ACTIVE rmon_condition(xaybzc, INFOPRINT)

/** @brief Write a printf style debug message, if the layer has INFOPRINT enabled
 */
#define DPRINTF(...) \
   if (rmon_condition(xaybzc, INFOPRINT)) { \
      rmon_helper_t *helper = rmon_get_helper(); \
      if (helper != nullptr) { \
         const char *__thread_name = component_get_thread_name(); \
         int __thread_id = component_get_thread_id(); \
         if (__thread_name != nullptr) { \
            const size_t __len = strnlen(__thread_name, sizeof(helper->thread_name) - 1); \
            memcpy(helper->thread_name, __thread_name, __len); \
            helper->thread_name[__len] = '\0'; \
            helper->thread_id = __thread_id; \
         } \
      } \
      rmon_mprintf(__VA_ARGS__); \
      if (helper != nullptr) { \
         helper->thread_name[0] = '\0'; \
         helper->thread_id = -1; \
      } \
   } \
   void()

/** @brief As #DPRINTF, but without the trace level prefix
 */
#define DPRINTF_(...) \
   if (rmon_condition(xaybzc, INFOPRINT)) { \
      rmon_mprintf(__VA_ARGS__); \
   }

/** @brief Write a printf style debug message on a given layer, if that layer has INFOPRINT enabled
 *
 * For code without #DENTER, which #DPRINTF needs for its layer, e.g. the communication library. The line
 * names the calling function and the thread; a newline is appended unless the message ends in one. The
 * arguments are evaluated only when the message is written, and while INFOPRINT is off for the layer the
 * macro costs one inline check of the bitmask. A single statement, also usable as the body of an `if`
 * without braces.
 *
 * Wrap a `%s` argument that may be a nullptr in ocs::uti::or_null(), pass a std::string as c_str().
 *
 * @param layer debug layer of the message, one of the `*_LAYER` constants
 * @param ... the printf format, a literal, and its arguments
 */
#define DPRINTF_LAYER(layer, ...) \
   do { \
      if (rmon_condition((layer), INFOPRINT)) { \
         rmon_mprintf_layer((layer), __func__, __VA_ARGS__); \
      } \
   } while (0)

/** @brief True when tracing is enabled for this translation unit's layer
 */
#define ISTRACE (rmon_condition(xaybzc, TRACE))

/** @brief True when monitoring is enabled and at least one layer is traced
 */
#define TRACEON  (rmon_is_enabled() && !rmon_mliszero(&RMON_DEBUG_ON))

#else /* NO_SGE_COMPILE_DEBUG */

#define DENTER_MAIN(layer, program) void()
#define DENTER(layer) void()
#define DENTER_(layer) void()
#define DRETURN(x) return x
#define DRETURN_(x) return x
#define DRETURN_VOID return
#define DRETURN_VOID_ return
#define DTRACE void()
#define DTRACE_ void()
#define DPRINTF(...) void()
#define DPRINTF_(...) void()
#define DPRINTF_LAYER(layer, ...) \
   do { \
      if (false) { \
         rmon_mprintf_layer((layer), __func__, __VA_ARGS__); \
      } \
   } while (0)
#define DPRINTF_IS_ACTIVE 0
#define TRACEON 0
#define ISTRACE 0

#endif /* NO_SGE_COMPILE_DEBUG */

// RMON_DEBUG_ON and the inline rmon_condition() are declared in sge_rmon_monitoring_level.h

int rmon_is_enabled();
/// switch monitoring off for this process
void rmon_disable();
/// switch monitoring on for this process
void rmon_enable();

void rmon_mopen();

void rmon_menter(const char *func, const char *thread_name, int thread_id);

void rmon_mtrace(const char *func, const char *file, int line, const char *thread_name, int thread_id);

void rmon_mexit(const char *func, const char *file, int line, const char *thread_name, int thread_id);

[[gnu::format(printf, 1, 2)]] void rmon_mprintf(const char *fmt, ...);

[[gnu::format(printf, 3, 4)]] void rmon_mprintf_layer(int layer, const char *func, const char *fmt, ...);

/** @brief Receives the debug messages of #DPRINTF_LAYER instead of the trace output
 *
 * @param layer the layer of the message
 * @param message the formatted message, without the function name and the thread prefix
 */
using rmon_message_hook_t = void (*)(int layer, const char *message);

void rmon_set_message_hook(rmon_message_hook_t hook);

void rmon_enable_layer(int layer, u_long debug_classes);

/** @brief Thread local data used to label trace output */
struct rmon_helper_t {
    char thread_name[32];   ///< name of the thread, truncated to 31 characters
    int thread_id;          ///< id of the thread
};

/// helper of the calling thread, allocated on first use
rmon_helper_t *rmon_get_helper();
