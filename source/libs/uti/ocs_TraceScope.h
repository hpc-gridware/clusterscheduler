#pragma once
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
 * @brief ocs::uti::TraceScope, the object behind DENTER that writes the trace entry and exit of a function
 */

#include "uti/sge_rmon_monitoring_level.h"

namespace ocs::uti {

   /**
    * @brief Writes the trace entry of a function when created and the matching exit when destroyed
    *
    * Created by #DENTER, #DENTER_ and #DENTER_MAIN as a local object, like a scoped lock. The constructor asks
    * rmon_condition() whether #TRACE is switched on for the layer and writes the entry only then; it remembers
    * that, and the destructor writes the exit only if the entry was written. So the trace stays balanced on every
    * way out of the function: each return, an exception, and a change of the debug level in between. #DRETURN
    * and its variants are therefore optional; they store their line in #exit_line, without a condition.
    *
    * While tracing is off the object costs the inline check in the constructor, one stored bool, the store of
    * #exit_line by DRETURN and a test of the bool in the destructor. The writing itself is out of line.
    * Constructor and destructor are always inlined, also in Debug builds, where a call of each would cost more
    * than the old macros did.
    *
    * The exit names the function and the line of the DRETURN that left it; after a plain return, an exception
    * or the end of the function it names the line of the DENTER. A function left through exit(), _exit() or an
    * exec writes no exit, as before.
    *
    * @note MT-NOTE: TraceScope is MT safe with the exceptions of the rmon functions, see sge_rmon_macros.cc
    */
   class TraceScope {
   public:
      /**
       * @brief Write the trace entry if #TRACE is switched on for @p layer
       *
       * @param layer debug layer of the function, one of the `*_LAYER` constants
       * @param enter_name name written into the entry; the function name, for DENTER_MAIN the program name
       * @param func name of the function, written into the exit
       * @param file source file of the DENTER
       * @param line source line of the DENTER
       * @param with_thread true to label the output with the component's thread name and id, false for
       *                    the `_` variants, which are used by functions the thread name lookup calls itself
       */
      [[gnu::always_inline]]
      TraceScope(const int layer, const char *const enter_name, const char *const func, const char *const file,
                 const int line, const bool with_thread)
         : func_{func}, file_{file}, line_{line}, with_thread_{with_thread},
           active_{rmon_condition(layer, TRACE) != 0} {
         if (active_) [[unlikely]] {
            write_enter(enter_name, with_thread_);
         }
      }

      /** @brief Write the trace exit if the constructor wrote the entry */
      [[gnu::always_inline]] ~TraceScope() {
         if (active_) [[unlikely]] {
            write_exit(func_, file_, exit_line != 0 ? exit_line : line_, with_thread_);
         }
      }

      TraceScope(const TraceScope &) = delete;
      TraceScope &operator=(const TraceScope &) = delete;
      TraceScope(TraceScope &&) = delete;
      TraceScope &operator=(TraceScope &&) = delete;

      /// line of the DRETURN that leaves the function, stored by #DRETURN; 0 for any other way out
      int exit_line{0};

   private:
      /**
       * @brief Write the entry of a function, labelled with the calling thread
       *
       * @param name name of the function or program
       * @param with_thread true to look up the component's thread name and id, false to write none
       */
      static void write_enter(const char *name, bool with_thread);

      /**
       * @brief Write the exit of a function, labelled with the calling thread
       *
       * The thread name is looked up again, it may have been set since the entry.
       *
       * @param func name of the function
       * @param file source file of the DENTER
       * @param line line of the DRETURN that left the function, else that of the DENTER
       * @param with_thread true to look up the component's thread name and id, false to write none
       */
      static void write_exit(const char *func, const char *file, int line, bool with_thread);

      const char *const func_; ///< name of the function, for the exit
      const char *const file_; ///< source file of the DENTER
      const int line_;         ///< source line of the DENTER
      const bool with_thread_; ///< label the output with the thread name and id
      const bool active_;      ///< the entry was written, so the exit has to be written too
   };

} // namespace ocs::uti
