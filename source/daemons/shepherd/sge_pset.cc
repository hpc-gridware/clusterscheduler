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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Solaris processor sets: giving the job processors of its own
 */

#include <sys/types.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>

#if defined(SOLARIS64) || defined(SOLARISAMD64)
#   include <sys/pset.h>
#endif

#if defined(LINUX)
#   include <dlfcn.h>
#endif

#include "uti/ocs_Tokenizer.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_nprocs.h"
#include "uti/config_file.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_stdio.h"

#include "sge_pset.h"
#include <cinttypes>
#include "execution_states.h"
#include "err_trace.h"

/** @name Outcome of a processor set operation
 * @{
 */
#define PROC_SET_OK            0   ///< The set was created or freed
#define PROC_SET_WARNING       1   ///< It worked, but something is worth reporting
#define PROC_SET_ERROR        -1   ///< It failed
#define PROC_SET_BUSY         -2   ///< The processors are already in another set
/** @} */

#if defined(SOLARIS64) || defined(SOLARISAMD64)
static int free_processor_set(char *err_str);
static int set_processor_range(char *crange, int proc_set_num, char *err_str, size_t err_size);
#endif

/** @brief Put the job into a processor set of its own
 *
 * Solaris only. Elsewhere core binding does the same job through hwloc.
 *
 * @return nothing
 */
void sge_pset_create_processor_set() {
#if defined(SOLARIS64) || defined(SOLARISAMD64)
   // not every error path of set_processor_range() writes it
   char err_str[2*SGE_PATH_MAX+128]{};

   /* processor set stuff */
   if (strcasecmp("UNDEFINED",get_conf_val("processors"))) {
      int ret;

      // strict (CS-3464): a job id that is no 32 bit number ends the job through get_conf_number() like the other
      // configuration values (CS-3438); strtol() made "abc" processor set 0 and "5x" 5. A job id beyond INT_MAX
      // wraps to a negative number as before - set_processor_range() replaces it by the processor set id anyway.
      const auto job_id = static_cast<int>(get_conf_number<uint32_t>("job_id"));

      sge_switch2start_user();
      if ((ret=set_processor_range(get_conf_val("processors"), job_id, err_str, sizeof(err_str))) != PROC_SET_OK) {
         sge_switch2admin_user();
         if (ret == PROC_SET_WARNING) /* not critical - e.g. not root */
            shepherd_trace("warning: processor set not set in set_processor_range");
         else { /* critical --> use err_str to indicate error */
            shepherd_trace("critical error in set_processor_range - bailing out");
            shepherd_state = SSTATE_PROCSET_NOTSET;
            shepherd_error(1, "%s", err_str);
         }
      } else {
         sge_switch2admin_user();
      }
   }
#endif
}

/** @brief Give the job's processors back when it ends
 *
 * Solaris only.
 *
 * @return nothing
 */
void sge_pset_free_processor_set() {
#if defined(SOLARIS64) || defined(SOLARISAMD64)
   /* processor set stuff */
   if (strcasecmp("UNDEFINED",get_conf_val("processors"))) {
      // free_processor_set() never writes it, but its error cases print it
      char err_str[2*SGE_PATH_MAX+128]{};
      int ret;

      sge_switch2start_user();
      if ((ret=free_processor_set(err_str)) != PROC_SET_OK) {
         sge_switch2admin_user();
         switch (ret) {
         case PROC_SET_WARNING: /* not critical - e.g. not root */
            shepherd_trace("warning: processor set not freed in free_processor_set - "
                           "did no exist, probably");
            break;
         case PROC_SET_ERROR: /* critical - err_str indicates error */
            shepherd_trace("critical error in free_processor_set - bailing out");
            shepherd_state = SSTATE_PROCSET_NOTFREED;
            shepherd_error(1, "%s", err_str);
            break;
         case PROC_SET_BUSY: /* still processes running in processor set */
            shepherd_trace("error in releasing processor set");
            shepherd_state = SSTATE_PROCSET_NOTFREED;
            shepherd_error(1, "%s", err_str);
            break;
         default: /* should not occur */
            snprintf(err_str, sizeof(err_str), "internal error after free_processor_set - ret=%d", ret);
            shepherd_state = SSTATE_PROCSET_NOTFREED;
            shepherd_error(1, "%s", err_str);
            break;
         }
      } else {
         sge_switch2admin_user();
      }
   }
#endif
}

#if defined(SOLARIS64) || defined(SOLARISAMD64)
/** @brief Set the processor range according to a string specification
 *
 * The unique processor set number is stored in the file "processor_set_number" in the current working
 * directory. Format: n|[n][-[m]],...  with n, m being int >= 0, no blanks in between (the queue
 * configuration parsing is supposed to handle that). On Solaris the first word of @p crange is the id
 * of a processor set the administrator created.
 *
 * @param crange       the range specification; not modified
 * @param proc_set_num the base of a unique processor set number, already unique for the job (the job id);
 *                     made unique here
 * @param err_str      receives the error message when the result is not PROC_SET_OK; also used for traces
 * @param err_size     the size of @p err_str in bytes
 * @return PROC_SET_OK, PROC_SET_ERROR on a critical error (system call or range2proc_vec()), or
 *         PROC_SET_WARNING on a non-critical one (e.g. run as an unprivileged user)
 */
static int set_processor_range(char *crange, int proc_set_num, char *err_str, const size_t err_size) {
   FILE *fp;

#if defined(SOLARIS64) || defined(SOLARISAMD64)
   /*
    * We do not create a processor set here
    * The system administrator is responsible to do this
    * We read one id from crange. This is the processor-set id we should use.
    */
   if (crange) {
      ocs::uti::Tokenizer tokenizer{crange, " \t\n"};
      if (const auto first = tokenizer.next_string()) {
         const char *const tok = first->c_str();
         char *next;
         proc_set_num = (int) strtol(tok, &next, 10);
         if (next == tok) {
            snprintf(err_str, err_size, "wrong processor set id format: %20.20s", crange);
            shepherd_trace("%s", err_str);
            return PROC_SET_ERROR;
         }
      } 
   }
#endif

   /* dump to file for later use */
   if ((fp = fopen("processor_set_number","w"))) {
      fprintf(fp,"%d\n",proc_set_num);
      FCLOSE(fp);
   } else {
      shepherd_trace("MPPS_CREATE: failed creating file processor_set_number");
      return PROC_SET_ERROR;
   }

#if defined(SOLARIS64) || defined(SOLARISAMD64)
   if (proc_set_num) {
      int local_ret;

      snprintf(err_str, err_size, "pset_bind: try to use processorset %d", proc_set_num);
      shepherd_trace("%s", err_str);
      if (pset_bind(proc_set_num, P_PID, P_MYID, nullptr)) {
         switch (errno) {
         case EFAULT:
            shepherd_trace("pset_bind: The location pointed to by opset was not"
               " nullptr and not writable by the user");
            local_ret = PROC_SET_ERROR;
            break;
         case EINVAL:
            shepherd_trace("pset_bind: invalid processor set was specified");
            local_ret = PROC_SET_ERROR;
            break;
         case EPERM:
            shepherd_trace("pset_bind: The effective user of the calling "
               "process is not super-user");
            local_ret = PROC_SET_ERROR;
            break;
         default:
            snprintf(err_str, err_size, "pset_bind: unexpected error - errno=%d", errno);
            shepherd_trace("%s", err_str);
            local_ret = PROC_SET_ERROR;
            break;
         }
         return local_ret;
      }
   }
#endif

   return PROC_SET_OK;
FCLOSE_ERROR:
   shepherd_trace("MPPS_CREATE: failed creating file processor_set_number");
   return PROC_SET_ERROR;
}

/**
 * @brief Release the processor set the job occupied
 *
 * The unique number of the set is read from the file "processor_set_number" in the current working directory
 * with ocs_read_number() (CS-3409); before, the result of fscanf() was not checked, now a file without a
 * number is traced. The set itself is not released: on Solaris the administrator does it.
 *
 * @param err_str receives the error message of the caller if the result is not PROC_SET_OK (not written)
 * @return PROC_SET_OK, or PROC_SET_ERROR if the file cannot be opened
 */
static int free_processor_set([[maybe_unused]] char *err_str) {
   FILE *fp;

   /* read unique processor set number from file */
   if ((fp = fopen("processor_set_number","r"))) {
      if (int proc_set_num = 0; !ocs_read_number(fp, proc_set_num)) {
         shepherd_trace("MPPS_CREATE: no processor set number in file processor_set_number");
      }
      FCLOSE_IGNORE_ERROR(fp);
   } else {
      shepherd_trace("MPPS_CREATE: failed reading from file processor_set_number");
      return PROC_SET_ERROR;
   }

#if defined(SOLARIS64) || defined(SOLARISAMD64)
   /*
    * We do not release a processor set here
    * The system administrator is responsible to do this
    */
#endif
   return PROC_SET_OK;
}

#endif 
