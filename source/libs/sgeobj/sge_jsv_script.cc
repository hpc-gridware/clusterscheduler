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
 *   Copyright: 2008 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <poll.h>
#include <cctype>
#include <vector>
#include <utility>
#include <tuple>
#include <string>

#include "uti/sge_dstring.h"
#include "uti/sge_io.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_Binding.h"
#include "sgeobj/ocs_BindingInstance.h"
#include "sgeobj/ocs_BindingObj.h"
#include "sgeobj/ocs_BindingStart.h"
#include "sgeobj/ocs_BindingStop.h"
#include "sgeobj/ocs_BindingStrategy.h"
#include "sgeobj/ocs_BindingType.h"
#include "sgeobj/ocs_BindingUnit.h"
#include "sgeobj/ocs_Job.h"
#include "sgeobj/cull_parse_util.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_jsv_script.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/sge_qref.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/msg_sgeobjlib.h"

#include "symbols.h"
#include "msg_common.h"

#include "sched/sgeee.h"

/*
 * defines the timeout how long a client/qmaster would wait maximally for
 * a response from a JSV script after a command string has been send
 */
#define JSV_CMD_TIMEOUT (10) 

typedef bool (*jsv_command_f)(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a);

typedef struct jsv_command_t_ jsv_command_t;

struct jsv_command_t_ {
   const char *command;
   jsv_command_f func;
};

static bool
jsv_split_commandline(const char *input, dstring *command, dstring *subcommand, dstring *args) {
   DENTER(TOP_LAYER);
   // CS-3315: the command and the sub command end at a blank, the arguments are the rest of the
   // line after one blank, as they are: runs of blanks in a value are kept
   if (input != nullptr) {
      const char *p = input;
      while (*p == ' ') {
         p++;
      }
      const char *end = strchr(p, ' ');
      if (*p != '\0') {
         std::string token1{p, end != nullptr ? static_cast<size_t>(end - p) : strlen(p)};
         sge_dstring_append(command, token1.c_str());
      }
      if (end != nullptr) {
         p = end;
         while (*p == ' ') {
            p++;
         }
         end = strchr(p, ' ');
         if (*p != '\0') {
            std::string token2{p, end != nullptr ? static_cast<size_t>(end - p) : strlen(p)};
            sge_dstring_append(subcommand, token2.c_str());
            // an empty rest means no arguments, as before: "PARAM ac " deletes ac
            if (end != nullptr && end[1] != '\0') {
               sge_dstring_append(args, end + 1);
            }
         }
      }
   }
   DRETURN(true);
}

static bool
jsv_split_token(const dstring *input, dstring *token, dstring *args) {
   DENTER(TOP_LAYER);
   // CS-3315: the token ends at the first blank, the arguments are the rest after it, as they are
   if (const char *i = sge_dstring_get_string(input); i != nullptr) {
      const char *end = strchr(i, ' ');
      std::string token1{i, end != nullptr ? static_cast<size_t>(end - i) : strlen(i)};
      if (!token1.empty()) {
         sge_dstring_append(token, token1.c_str());
      }
      // an empty rest means no arguments, as before
      if (end != nullptr && end[1] != '\0') {
         sge_dstring_append(args, end + 1);
      }
   }
   DRETURN(true);
}

/**
 * @brief The number of arguments up to which a JSV may extend the arguments of a job
 *
 * PARAM CMDARGS <n> and PARAM CMDARG<n> grow the argument list of the job up to the count or the
 * index they name, with empty arguments in between. Without a bound, a faulty JSV made qmaster
 * (server JSV) or the client (client JSV) create billions of list elements (CS-3220). The bound is
 * above what a job can be started with: on Linux the arguments and the environment of exec() share
 * ARG_MAX, by default 2 MB, and every argument takes at least a pointer and its terminating byte.
 * A JSV may still change every argument of a job that already has more.
 */
static constexpr u_long32 OCS_JSV_MAX_CMDARGS = 262144;

/**
 * @brief Apply PARAM CMDARGS <n> or PARAM CMDARG<n> <value> to the arguments of the new job
 *
 * CMDARGS sets the number of arguments, dropping arguments at the end or appending empty ones.
 * CMDARG<n> sets the argument with the index n, appending empty arguments up to it when n is beyond
 * the end (CS-3142). An index that is not a decimal number and a count or an index that would grow
 * the list beyond #OCS_JSV_MAX_CMDARGS arguments are rejected, the arguments stay unchanged (CS-3220).
 *
 * @param new_job the job the JSV modifies (JB_Type)
 * @param answer_list receives the error
 * @param param the parameter name, starting with CMDARG
 * @param value the parameter value, nullptr if the line has none
 * @return true if the parameter was applied, false on an error
 */
static bool
ocs_jsv_set_cmdarg_param(lListElem *new_job, lList **answer_list, const char *param, const char *value) {
   DENTER(TOP_LAYER);

   lList *arg_list = lGetListRW(new_job, JB_job_args);
   const uint64_t length = lGetNumberOfElem(arg_list);
   const char *id_string = param + 6;
   const bool is_count = strcmp(id_string, "S") == 0;

   // the number of arguments afterwards, and for CMDARG<n> the index n
   uint64_t new_length = length;
   uint64_t id = 0;
   if (is_count) {
      if (value == nullptr) {
         // CMDARGS without a value leaves the arguments as they are
         DRETURN(true);
      }
      u_long32 count = 0;
      if (!ulong_parse_from_string(&count, answer_list, value)) {
         DRETURN(false);
      }
      new_length = count;
   } else {
      // only decimal digits; before, CMDARG followed by anything else was taken for CMDARGS
      bool valid = id_string[0] != '\0';
      for (const char *cp = id_string; valid && *cp != '\0'; cp++) {
         valid = isdigit(static_cast<unsigned char>(*cp)) != 0;
      }
      if (valid) {
         errno = 0;
         id = strtoull(id_string, nullptr, 10);
         valid = errno != ERANGE && id < UINT32_MAX;
      }
      if (!valid) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param,
                                 value != nullptr ? value : "");
         DRETURN(false);
      }
      // CMDARG<n> with n equal to the number of arguments appends one (CS-3142)
      new_length = std::max(length, id + 1);
   }
   if (new_length > length && new_length > OCS_JSV_MAX_CMDARGS) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param,
                              value != nullptr ? value : "");
      DRETURN(false);
   }

   // a job without arguments has no list: lAddElemStr() creates one, stored in the job below (CS-3142)
   const bool had_arg_list = arg_list != nullptr;
   for (uint64_t i = length; i < new_length; i++) {
      lAddElemStr(&arg_list, ST_name, "", ST_Type);
   }
   for (uint64_t i = new_length; i < length; i++) {
      lListElem *last = lLastRW(arg_list);
      lRemoveElem(arg_list, &last);
   }
   if (!is_count) {
      uint64_t i = 0;
      for (lListElem *elem = lFirstRW(arg_list); elem != nullptr; elem = lNextRW(elem), i++) {
         if (i == id) {
            lSetString(elem, ST_name, value != nullptr ? value : "");
            break;
         }
      }
   }

   if (!had_arg_list && arg_list != nullptr) {
      lSetList(new_job, JB_job_args, arg_list);
   }
   DRETURN(true);
}

/**
 * @brief Handle a PARAM line of a JSV script, which sets one parameter of the job
 *
 * Each parameter maps to a job attribute. A line without a parameter name is ignored like one with an
 * unknown name (CS-3139).
 *
 * @param jsv the JSV (JSV_Type), holding the new job
 * @param answer_list receives errors
 * @param c the command, PARAM
 * @param s the parameter name, nullptr if the line has none
 * @param a the parameter value, nullptr if the line has none
 * @return true if the parameter was applied, false on an error
 */
static bool
jsv_handle_param_command(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a) {
   bool ret = true;
   const char *param = sge_dstring_get_string(s);
   const char *value = sge_dstring_get_string(a);

   DENTER(TOP_LAYER);
   if (param != nullptr) {
      bool skip_check = false;
      lList *local_answer_list = nullptr;
      auto *new_job = static_cast<lListElem *>(lGetRef(jsv, JSV_new_job));

      /*
       * If we get a "__JSV_TEST_RESULT" then this code is triggered as part of a
       * testsuite test. We store that we are in test mode and we store the
       * expected result which will be tested after we did the parameter
       * modification.
       */
      if (strcmp(param, "__JSV_TEST_RESULT") == 0) {
         lSetBool(jsv, JSV_test, true);
         lSetUlong(jsv, JSV_test_pos, 0);
         // a missing expected result means no check (CS-3139)
         lSetString(jsv, JSV_result, value != nullptr ? value : "");
         skip_check = true;
      }

      /*
       * Reject read-only parameter
       */
      {
         int i = 0;
         const char *read_only_param[] = {
            "CLIENT", "CONTEXT", "GROUP", "JOB_ID", "USER", "VERSION",
            nullptr
         };

         while (read_only_param[i] != nullptr) {
            if (strcmp(param, read_only_param[i]) == 0) {
               answer_list_add_sprintf(&local_answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_READ_S, param);
               ret = false;
               break;
            }
            i++;
         }
      }

      /*
       * Handle boolean parameter.
       * -b -j -notify -shell -R -r
       */
      if (ret) {
         int i = 0;
         const char *read_only_param[] = {
            "b", "j", "notify", "shell", "R", "r",
            nullptr
         };
         bool is_readonly = false;

         while (read_only_param[i] != nullptr) {
            if (strcmp(param, read_only_param[i]) == 0) {
               is_readonly = true;
               if (value == nullptr) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_BOOL_S, param);
                  ret = false;
               } else if (strcmp(value, "y") != 0 && strcmp(value, "n") != 0) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
               break;
            }
            i++;
         }
         if (ret && is_readonly) {
            if (strcmp(param, "b") == 0) {
               job_set_binary(new_job, strcmp(value, "y") == 0 ? true : false);
            } else if (strcmp(param, "j") == 0) {
               lSetBool(new_job, JB_merge_stderr, strcmp(value, "y") == 0 ? true : false);
            } else if (strcmp(param, "notify") == 0) {
               lSetBool(new_job, JB_notify, strcmp(value, "y") == 0 ? true : false);
            } else if (strcmp(param, "R") == 0) {
               lSetBool(new_job, JB_reserve, strcmp(value, "y") == 0 ? true : false);
            } else if (strcmp(param, "r") == 0) {
               lSetUlong(new_job, JB_restart, strcmp(value, "y") == 0 ? 1 : 0);
            } else if (strcmp(param, "shell") == 0) {
               job_set_no_shell(new_job, strcmp(value, "y") == 0 ? true : false);
            } else {
               answer_list_add_sprintf(&local_answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS,
                                       param, value);
               ret = false;
            }
         }
      }

      /* 
       * Handle string parameter 
       *    -A -ckpt -cwd -N -pe <pe_name> -P 
       */
      if (ret) {
         int i = 0;
         const char *string_param[] = {"A", "ckpt", "cwd", "N", "pe_name", "P", nullptr};
         constexpr int string_attribute[] = {JB_account, JB_checkpoint_name, JB_cwd, JB_job_name, JB_pe, JB_project, 0};

         while (string_param[i] != nullptr) {
            int attribute = string_attribute[i];

            if (strcmp(param, string_param[i]) == 0) {
               if (value == nullptr) {
                  /* 
                   * - jobs without job name are rejected 
                   * - resetting ckpt name also resets ckpt attribute
                   */
                  if (strcmp(param, "N") == 0) {
                     answer_list_add_sprintf(&local_answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_NAME_S, param);
                     ret = false;
                  } else if (strcmp(param, "ckpt") == 0) {
                     lSetUlong(new_job, JB_checkpoint_attr, NO_CHECKPOINT);
                     lSetString(new_job, attribute, nullptr);
                  } else {
                     lSetString(new_job, attribute, nullptr);
                  }
               } else { 
                  lSetString(new_job, attribute, value);
               }
               break;
            }
            i++;
         }
      }

      /*
       * Handle path list parameters
       *    -o -i -e -S
       */
      if (ret) {
         int i = 0;
         const char *path_list_param[] = {"o", "i", "e", "S", nullptr};
         constexpr int path_list_attribute[] = {JB_stdout_path_list, JB_stdin_path_list, JB_stderr_path_list, JB_shell_list, 0};

         while (path_list_param[i] != nullptr) {
            if (strcmp(path_list_param[i], param) == 0) {
               lList *path_list = nullptr;
               int attribute = path_list_attribute[i];

               if (value != nullptr) {
                  if (int local_ret = cull_parse_path_list(&path_list, value); local_ret != 0) {
                     answer_list_add_sprintf(&local_answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
                     ret = false;
                  }
               }
               if (ret) {
                  lSetList(new_job, attribute, path_list); 
               }
               break;
            }
            i++;
         }
      }

      /* CMDARGS, CMDARG<id> */
      if (ret && strncmp("CMDARG", param, 6) == 0) {
         ret = ocs_jsv_set_cmdarg_param(new_job, &local_answer_list, param, value);
      }

      /* -a */
      {
         if (ret && strcmp("a", param) == 0) {
            u_long32 timeval = 0;

            if (value != nullptr) {
               if (int local_ret = ulong_parse_date_time_from_string(&timeval, &local_answer_list, value); !local_ret) {
                  ret = false;
               }
            }
            if (ret) {
               lSetUlong64(new_job, JB_execution_time, sge_gmt32_to_gmt64(timeval));
            }
         }
      }


      /* -ac */
      {
         if (ret && strcmp("ac", param) == 0) {
            lList *context_list = nullptr;

            if (value != nullptr) {
               if (int local_ret = var_list_parse_from_string(&context_list, value, 0); local_ret != 0) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            if (ret) {
               lSetList(new_job, JB_context, context_list);
            }
         }
      }

      /* -ar */
      {
         if (ret && strcmp("ar", param) == 0) {
            u_long32 id = 0;

            if (value != nullptr) {
               lList *ar_id_list = nullptr;
               ret &= ulong_list_parse_from_string(&ar_id_list, &local_answer_list, value, ",");
               if (ret) {
                  if (const lListElem *first = lFirst(ar_id_list); first != nullptr) {
                     id = lGetUlong(first, ULNG_value);
                  }
               }
               lFreeList(&ar_id_list);
            }
            if (ret) {
               lSetUlong(new_job, JB_ar, id);
            }
         }
      }

      /* -c <interval> */
      /* -c <occasion> */
      {
         if (ret && strcmp("c_interval", param) == 0) {
            u_long32 timeval = 0;

            // a time like qsub -c takes it and like it is sent to the JSV, not a date (CS-3218)
            if (value != nullptr) {
               if (!parse_ulong_val(nullptr, &timeval, TYPE_TIM, value, nullptr, 0)) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            if (ret) {
               lSetUlong(new_job, JB_checkpoint_interval, timeval);
            }
         }
         if (ret && strcmp("c_occasion", param) == 0) {
            // the occasion, not the interval (CS-3136); -1 is an unknown letter
            if (int local_ret = sge_parse_checkpoint_attr(value); local_ret > 0) {
               lSetUlong(new_job, JB_checkpoint_attr, local_ret);
            } else {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS,
                                       param, value != nullptr ? value : "");
               ret = false;
            }
         }
      }

      /* -display */
      {
         if (ret && strcmp("display", param) == 0) {
            lList *env_list = lGetListRW(new_job, JB_env_list);
            lListElem *display = lGetElemStrRW(env_list, VA_variable, "DISPLAY"); 

            if (value != nullptr) {
               if (display == nullptr) {
                  display = lAddSubStr(new_job, VA_variable, "DISPLAY", JB_env_list, VA_Type);
               } 
               lSetString(display, VA_value, value);
            } else {
               if (display != nullptr) {
                  lRemoveElem(env_list, &display);
               }
            }
         }
      }

      /* -dl */
      {
         if (ret && strcmp("dl", param) == 0) {
            u_long32 timeval = 0;

            if (value != nullptr) {
               if (int local_ret = ulong_parse_date_time_from_string(&timeval, &local_answer_list, value); !local_ret) {
                  ret = false;
               }
            }
            if (ret) {
               lSetUlong64(new_job, JB_deadline, sge_gmt32_to_gmt64(timeval));
            }
         }
      }

      /* -h */
      {
         if (ret && strcmp("h", param) == 0) {
            int hold_state = MINUS_H_TGT_NONE;  
            const lList *n_hold = lGetList(new_job, JB_ja_u_h_ids);
            const lList *u_hold = lGetList(new_job, JB_ja_n_h_ids);
            const lList *id_list = (n_hold != nullptr) ? n_hold : u_hold;

            if (value != nullptr) {
               hold_state = sge_parse_hold_list(value, QSUB);
               if (hold_state == -1) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            if (hold_state == MINUS_H_TGT_NONE) {
               lSetList(new_job, JB_ja_n_h_ids, lCopyList("", id_list));
               lSetList(new_job, JB_ja_u_h_ids, nullptr);
            } else {
               lSetList(new_job, JB_ja_u_h_ids, lCopyList("", id_list));
               lSetList(new_job, JB_ja_n_h_ids, nullptr);
            }
         }
      }

      /* -hold_jid */
      {
         if (ret && strcmp("hold_jid", param) == 0) {
            lList *hold_list = nullptr;
            lList *jref_list = nullptr;
            const lListElem *jid_str;

            if (value != nullptr) {

               if (int local_ret = cull_parse_jid_hold_list(&hold_list, value); local_ret) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            for_each_ep(jid_str, hold_list) {
               lAddElemStr(&jref_list, JRE_job_name, lGetString(jid_str, ST_name), JRE_Type);
            }
            lSetList(new_job, JB_jid_request_list, jref_list);
            lFreeList(&hold_list);
         }
      }

      /* -hold_jid_ad */
      {
         if (ret && strcmp("hold_jid_ad", param) == 0) {
            lList *hold_list = nullptr;
            lList *jref_list = nullptr;

            if (value != nullptr) {
               if (int local_ret = cull_parse_jid_hold_list(&hold_list, value); local_ret) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            const lListElem *jid_str;
            for_each_ep(jid_str, hold_list) {
               lAddElemStr(&jref_list, JRE_job_name, lGetString(jid_str, ST_name), JRE_Type);
            }
            lSetList(new_job, JB_ja_ad_request_list, jref_list);
            lFreeList(&hold_list);
         }
      }

      /* -js */
      {
         if (ret && strcmp("js", param) == 0) {
            u_long32 shares = 0;

            if (value != nullptr) {
               if (!parse_ulong_val(nullptr, &shares, TYPE_INT, value, nullptr, 0)) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            if (ret) {
               lSetUlong(new_job, JB_jobshare, shares);
            }
         }
      }

      /* -l */
      if (ret) {
         bool is_l_request = true;
         bool is_hard = true;
         int scope = JRS_SCOPE_GLOBAL;

         if (strcmp("global_l_hard", param) == 0 || strcmp("l_hard", param) == 0) {
            is_hard = true;
            scope = JRS_SCOPE_GLOBAL;
         } else if (strcmp("global_l_soft", param) == 0 || strcmp("l_soft", param) == 0) {
            is_hard = false;
            scope = JRS_SCOPE_GLOBAL;
         } else if (strcmp("master_l_hard", param) == 0) {
            is_hard = true;
            scope = JRS_SCOPE_MASTER;
         } else if (strcmp("slave_l_hard", param) == 0) {
            is_hard = true;
            scope = JRS_SCOPE_SLAVE;
         } else {
            is_l_request = false;
         }

         if (is_l_request) {
            lList *resource_list = nullptr;

            if (value != nullptr) {
               resource_list = centry_list_parse_from_string(nullptr, value, false);
               if (resource_list == nullptr) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
                  ret = false;
               }
            }
            job_set_resource_list(new_job, resource_list, scope, is_hard);
         }
      }

      /* -m */
      if (ret && strcmp("m", param) == 0) {
         int mail_options = NO_MAIL;

         if (value != nullptr) {
            mail_options = sge_parse_mail_options(&local_answer_list, value, QSUB);
            if (!mail_options) {
               ret = false;
            }
         }
         if (ret) {
            if (mail_options & NO_MAIL) {
               lSetUlong(new_job, JB_mail_options, 0);
            } else {
               lSetUlong(new_job, JB_mail_options, mail_options);
            }
         }
      }

      /* -masterq ; -soft -q ; -hard -q*/
      if (ret) {
         bool is_q_request = true;
         bool is_hard = true;
         int scope = JRS_SCOPE_GLOBAL;

         if (strcmp("global_q_hard", param) == 0 || strcmp("q_hard", param) == 0) {
            is_hard = true;
            scope = JRS_SCOPE_GLOBAL;
         } else if (strcmp("global_q_soft", param) == 0 || strcmp("q_soft", param) == 0) {
            is_hard = false;
            scope = JRS_SCOPE_GLOBAL;
         } else if (strcmp("master_q_hard", param) == 0 || strcmp("masterq", param) == 0) {
            is_hard = true;
            scope = JRS_SCOPE_MASTER;
         } else if (strcmp("slave_q_hard", param) == 0) {
            is_hard = true;
            scope = JRS_SCOPE_SLAVE;
         } else {
            is_q_request = false;
         }

         if (is_q_request) {
            lList *id_list = nullptr;

            if (value != nullptr) {
               if (int local_ret = cull_parse_destination_identifier_list(&id_list, value); local_ret != 0) {
                  answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_PARSE_WRONGDESTIDLISTFORMATXSPECTOXOPTION_SS, value, param);
                  ret = false;
               }
            }
            job_set_queue_list(new_job, id_list, scope, is_hard);
         }
      }

      /* -M */
      if (ret && strcmp("M", param) == 0) {
         lList *mail_list = nullptr;

         if (value != nullptr) {
            if (int local_ret = mailrec_parse(&mail_list, value); local_ret) {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
               ret = false;
            }
         }
         if (ret) {
            lSetList(new_job, JB_mail_list, mail_list);
         }
      }

      /* -p */
      if (ret && strcmp("p", param) == 0) {
         int priority = 0;

         if (value != nullptr) {
            ret = ulong_parse_priority(&local_answer_list, &priority, value);
         }
         if (ret) {
            u_long32 pri = BASE_PRIORITY + priority;
            job_normalize_priority(new_job, pri);
         }
      }

      /* -tc */
      if (ret && strcmp("tc", param) == 0) {
         int max_tasks = 0;

         if (value != nullptr) {
            ret = ulong_parse_task_concurrency(&local_answer_list, &max_tasks, value);
         }
         if (ret) {
            lSetUlong(new_job, JB_ja_task_concurrency, max_tasks);
         }
      }

      /*
       * -bamount
       * and all other -b...-switches that are also related to -binding
       */
      {
         lListElem *binding_elem = ocs::Binding::binding_get_or_create_elem(new_job, answer_list, JB_binding);

         if (binding_elem != nullptr) {
            if (ret && strcmp("bamount", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_amount, std::atoi(value));
               } else {
                  lSetUlong(binding_elem, BN_amount, 0);
               }
            }

            if (ret && strcmp("bstrategy", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_strategy, ocs::BindingStrategy::from_string(value));
               } else {
                  lSetUlong(binding_elem, BN_strategy, ocs::BindingStrategy::Strategy::NONE);
               }
            }

            if (ret && strcmp("btype", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_new_type, ocs::BindingType::from_string(value));
               } else {
                  lSetUlong(binding_elem, BN_new_type, ocs::BindingType::Type::NONE);
               }
            }

            if (ret && strcmp("bunit", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_unit, ocs::BindingUnit::from_string(value));
               } else {
                  lSetUlong(binding_elem, BN_unit, ocs::BindingUnit::Unit::NONE);
               }
            }

            if (ret && strcmp("bstart", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_start, ocs::BindingStart::from_string(value));
               } else {
                  lSetUlong(binding_elem, BN_start, ocs::BindingStart::Start::NONE);
               }
            }

            if (ret && strcmp("bstop", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_stop, ocs::BindingStop::from_string(value));
               } else {
                  lSetUlong(binding_elem, BN_stop, ocs::BindingStop::Stop::NONE);
               }
            }

            if (ret && strcmp("bsort", param) == 0) {
               if (value != nullptr) {
                  lSetString(binding_elem, BN_sort, value);
               } else {
                  lSetString(binding_elem, BN_sort, nullptr);
               }
            }

            if (ret && strcmp("bfilter", param) == 0) {
               if (value != nullptr) {
                  lSetString(binding_elem, BN_filter, value);
               } else {
                  lSetString(binding_elem, BN_filter, nullptr);
               }
            }

            if (ret && strcmp("binstance", param) == 0) {
               if (value != nullptr) {
                  lSetUlong(binding_elem, BN_instance, ocs::BindingInstance::from_string(value));
               } else {
                  lSetUlong(binding_elem, BN_instance, ocs::BindingInstance::Instance::NONE);
               }
            }
         }

         // If no binding parameters are set, remove the binding element again
         if (lGetUlong(binding_elem, BN_amount) == 0) {
            ocs::Binding::clear(new_job, JB_binding);
         } else {
            ocs::Binding::binding_set_missing_defaults(new_job, answer_list, JB_binding);
         }
      }

      /*
       * -pe name n-m
       */
      if (ret && strcmp("pe_name", param) == 0) {
         if (value) {
            lSetString(new_job, JB_pe, value);
         } else {
            lSetString(new_job, JB_pe, nullptr);
         }
      }
      if (ret && strcmp("pe_min", param) == 0) {
         u_long32 min = 0;

         if (value != nullptr) {
            if (!parse_ulong_val(nullptr, &min, TYPE_INT, value, nullptr, 0)) {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
               ret = false;
            }
         }
         if (ret) {
            const lList *range_list = lGetList(new_job, JB_pe_range);
            lListElem *range = lFirstRW(range_list);

            if (range == nullptr) {
               range = lAddSubUlong(new_job, RN_min, min, JB_pe_range, RN_Type);
            }
            if (range != nullptr) {
               lSetUlong(range, RN_min, min);
            }
         }
      }
      if (ret && strcmp("pe_max", param) == 0) {
         u_long32 max = 0;

         if (value != nullptr) {
            if (!parse_ulong_val(nullptr, &max, TYPE_INT, value, nullptr, 0)) {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
               ret = false;
            }
         }
         if (ret) {
            const lList *range_list = lGetList(new_job, JB_pe_range);
            lListElem *range = lFirstRW(range_list);

            if (range == nullptr) {
               range = lAddSubUlong(new_job, RN_max, max, JB_pe_range, RN_Type);
            }
            if (range != nullptr) {
               lSetUlong(range, RN_max, max);
            }
         }
      }

      /*
       *-t n-m:s
       */
      if (ret && strcmp("t_min", param) == 0) {
         if (value != nullptr) {
            u_long32 min;
            if (!parse_ulong_val(nullptr, &min, TYPE_INT, value, nullptr, 0)) {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, "invalid t_min " SFQ " was passed by JSV", value);
               ret = false;
            } else {
               const lList *range_list = lGetList(new_job, JB_ja_structure);
               lListElem *range = lFirstRW(range_list);

               if (range == nullptr) {
                  range = lAddSubUlong(new_job, RN_min, min, JB_ja_structure, RN_Type);
               }
               if (range != nullptr) {
                  lSetUlong(range, RN_min, min);
               }
            }
         }
      }
      if (ret && strcmp("t_max", param) == 0) {
         if (value != nullptr) {
            u_long32 max;
            if (!parse_ulong_val(nullptr, &max, TYPE_INT, value, nullptr, 0)) {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_VAL_SS, param, value);
               ret = false;
            } else {
               const lList *range_list = lGetList(new_job, JB_ja_structure);
               lListElem *range = lFirstRW(range_list);

               if (range == nullptr) {
                  range = lAddSubUlong(new_job, RN_max, max, JB_ja_structure, RN_Type);
               }
               if (range != nullptr) {
                  lSetUlong(range, RN_max, max);
               }
            }
         }
      }
      if (ret && strcmp("t_step", param) == 0) {
         if (value != nullptr) {
            u_long32 step;
            if (!parse_ulong_val(nullptr, &step, TYPE_INT, value, nullptr, 0)) {
               answer_list_add_sprintf(&local_answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                       MSG_JSV_PARSE_VAL_SS, param, value);
               ret = false;
            } else {
               const lList *range_list = lGetList(new_job, JB_ja_structure);
               lListElem *range = lFirstRW(range_list);

               if (range == nullptr) {
                  range = lAddSubUlong(new_job, RN_step, step, JB_ja_structure, RN_Type);
               }
               if (range != nullptr) {
                  lSetUlong(range, RN_step, step);
               }
            }
         }
      }

      /* -w */
      if (ret && strcmp("w", param) == 0) {
         int level = 0;

         if (value != nullptr) {
            ret = job_parse_validation_level(&level, value, QSUB, &local_answer_list);

            DPRINTF("result of parsing is %d\n", ret);

         }
         if (ret) {
            lSetUlong(new_job, JB_verify_suitable_queues, level);
         }
      }

      /*
       * if we are in test mode the we have to check the expected result.
       * in test mode we will reject jobs if we did not get the expected
       * result otherwise
       * we will accept the job with the ret value set above including
       * the created error messages.
       */
      if (lGetBool(jsv, JSV_test) && !skip_check) {
         const char *result_string = lGetString(jsv, JSV_result);

         if (u_long32 result_pos = lGetUlong(jsv, JSV_test_pos);
             result_string != nullptr && strlen(result_string) > result_pos) {
            char result_char = result_string[result_pos];

            if (bool result = (result_char == '1') ? true : false; result != ret) {
               answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, "\"PARAM %s %s\" was unexcpectedly %s\n",
                                       param, value != nullptr ? value : " ", ret ? "accepted" : "rejected");
               ret = false;
            } else {
               ret = true;
            }
         }
         lSetUlong(jsv, JSV_test_pos, lGetUlong(jsv, JSV_test_pos) + 1);
      }
      answer_list_append_list(answer_list, &local_answer_list);
   }
   DRETURN(ret);
}

/**
 * @brief Handle a SEND line of a JSV script, which asks for more information about the job
 *
 * Only SEND ENV is known: the environment of the job is sent with the next STARTED answer.
 * A line without a subcommand is answered like one with an unknown subcommand (CS-3139).
 *
 * @param jsv the JSV (JSV_Type)
 * @param answer_list receives an error message
 * @param c the command, SEND
 * @param s the subcommand, ENV; nullptr if the line has none
 * @param a not used
 * @return true if the subcommand is known, false otherwise
 */
static bool
jsv_handle_send_command(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a) {
   DENTER(TOP_LAYER);
   bool ret = true;

   const char *subcommand = sge_dstring_get_string(s);
   if (subcommand != nullptr && strcmp(subcommand, "ENV") == 0) {
      lSetBool(jsv, JSV_send_env, true);
   } else {
      /*
       * Invalid subcommand. JSV seems to wait for information which
       * is not available in this version. Job will be rejected.
       */
      answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_PARSE_OBJECT_S,
                              subcommand != nullptr ? subcommand : "");

      lSetBool(jsv, JSV_send_env, false);
      ret = false;
   }
   DRETURN(ret);
}

/**
 * @brief Handle a RESULT line of a JSV script, which accepts, corrects or rejects the job
 *
 * A line without the subcommand or the state is answered like one with an unknown subcommand
 * or state (CS-3139).
 *
 * @param jsv the JSV (JSV_Type); JSV_accept and JSV_done are set
 * @param answer_list receives the rejection message or an error message
 * @param c the command, RESULT
 * @param s the subcommand, STATE; nullptr if the line has none
 * @param a the state (ACCEPT, CORRECT, REJECT, REJECT_WAIT), optionally followed by a message;
 *          nullptr if the line has none
 * @return true if the line could be understood, false otherwise
 */
static bool
jsv_handle_result_command(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a) {
   DENTER(TOP_LAYER);
   bool ret = true;

   dstring m = DSTRING_INIT;
   dstring st = DSTRING_INIT;
   jsv_split_token(a, &st, &m);

   const char *sub_command = sge_dstring_get_string(s);
   const char *state = sge_dstring_get_string(&st);
   const char *message = sge_dstring_get_string(&m);
   if (sub_command != nullptr && strcmp(sub_command, "STATE") == 0) {
      if (state == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_STATE_S, "");
         ret = false;
      } else if (strcmp(state, "ACCEPT") == 0) {
         DPRINTF("Job is accepted\n");
         lSetBool(jsv, JSV_accept, true);
         lSetBool(jsv, JSV_done, true);
      } else if (strcmp(state, "CORRECT") == 0) {
         DPRINTF("Job is corrected\n");
         lSetBool(jsv, JSV_accept, true);
         lSetBool(jsv, JSV_done, true);
      } else if (strcmp(state, "REJECT") == 0) {
         DPRINTF("Job is rejected\n");
         if (message != nullptr) {
            // the message is text from the JSV script, never a format
            answer_list_add(answer_list, message, STATUS_DENIED, ANSWER_QUALITY_ERROR);
         } else {
            answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_REJECTED);
         }
         lSetBool(jsv, JSV_accept, false);
         lSetBool(jsv, JSV_done, true);
      } else if (strcmp(state, "REJECT_WAIT") == 0) {
         DPRINTF("Job is rejected temporarily\n");
         if (message != nullptr) {
            // the message is text from the JSV script, never a format
            answer_list_add(answer_list, message, STATUS_DENIED, ANSWER_QUALITY_ERROR);
         } else {
            answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_TMPREJECT);
         }
         lSetBool(jsv, JSV_accept, false);
         lSetBool(jsv, JSV_done, true);
      } else {
         answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_STATE_S, state);
         ret = false;
      }
   } else {
      answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_COMMAND_S,
                              sub_command != nullptr ? sub_command : "");
      ret = false;
   }
   
   /* disable sending of env variables for the next job verification */
   lSetBool(jsv, JSV_send_env, false);

   sge_dstring_free(&m);
   sge_dstring_free(&st);
   DRETURN(ret);
}

static bool
jsv_send_queue_list(lListElem *jsv, lList **answer_list, const char *prefix, const char *name, const lList *queue_list) {
   DENTER(TOP_LAYER);

   if (queue_list != nullptr) {
      dstring buffer = DSTRING_INIT;
      sge_dstring_sprintf(&buffer, "%s %s", prefix, name);

      bool first = true;
      const lListElem *queue;
      for_each_ep(queue, queue_list) {
         const char *queue_pattern = lGetString(queue, QR_name);

         sge_dstring_append_char(&buffer, first ? ' ' : ',');
         sge_dstring_sprintf_append(&buffer, "%s", queue_pattern);
         first = false;
      }
      jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      sge_dstring_free(&buffer);
   }
   DRETURN(true);
}

static bool
jsv_send_resource_list(lListElem *jsv, lList **answer_list, const char *prefix, const char *name, const lList *resource_list) {
   DENTER(TOP_LAYER);
   if (resource_list != nullptr) {
      dstring buffer = DSTRING_INIT;
      sge_dstring_sprintf(&buffer, "%s %s ", prefix, name);
      centry_list_append_to_dstring(resource_list, &buffer);
      jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      sge_dstring_free(&buffer);
   }
   DRETURN(true);
}

static bool
jsv_send_path_list(lListElem *jsv, lList **answer_list, const char *prefix, const char *name, const lList *path_list) {
   DENTER(TOP_LAYER);
   dstring buffer = DSTRING_INIT;
   sge_dstring_clear(&buffer);
   sge_dstring_sprintf(&buffer, "%s %s", prefix, name);

   const lListElem *shell;
   bool first = true;
   for_each_ep(shell, path_list) {
      sge_dstring_append_char(&buffer, first ? ' ' : ',');
      if (const char *hostname = lGetHost(shell, PN_host);
          hostname != nullptr) {
         sge_dstring_append(&buffer, hostname);
         sge_dstring_append_char(&buffer, ':');
      }
      sge_dstring_append(&buffer, lGetString(shell, PN_path));
      first = false;
   }
   jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   sge_dstring_free(&buffer);
   DRETURN(true);
}

/**
 * @brief Answer the STARTED line of a JSV script with the parameters of the job
 *
 * Sends one PARAM line per attribute of the old job, the protocol version first.
 *
 * @param jsv the JSV (JSV_Type), holding the old job
 * @param answer_list receives errors
 * @param c the command, STARTED
 * @param s not used
 * @param a not used
 * @return true if all parameters were sent, false on an error
 */
static bool
jsv_handle_started_command(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a) {
   DENTER(TOP_LAYER);
   const auto  prefix = "PARAM";
   dstring buffer = DSTRING_INIT;
   bool ret = true;
   auto *old_job = static_cast<lListElem *>(lGetRef(jsv, JSV_old_job));

   // reset variables which are only used in test cases
   lSetBool(jsv, JSV_test, false);
   lSetString(jsv, JSV_result, "");

   // JSV VERSION <major>.<minor> (read-only)
   // CS-3315: 1.1 tells a JSV that environment values are escaped in both directions
   sge_dstring_clear(&buffer);
   sge_dstring_sprintf(&buffer, "%s VERSION 1.1", prefix);
   ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

   // JSV CONTEXT "client"|"server" (read-only)
   sge_dstring_clear(&buffer);
   sge_dstring_sprintf(&buffer, "%s CONTEXT %s", prefix, (strcmp(lGetString(jsv, JSV_context), JSV_CONTEXT_CLIENT) == 0 ? "client" : "server"));
   ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   
   // JSV CLIENT <program_name> (read-only)
   sge_dstring_clear(&buffer);
   sge_dstring_sprintf(&buffer, "%s CLIENT %s", prefix, prognames[component_get_component_id()]);
   ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

   // JSV USER <user_name> (read-only)
   sge_dstring_clear(&buffer);
   sge_dstring_sprintf(&buffer, "%s USER %s", prefix, lGetString(old_job, JB_owner));
   ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

   // JSV GROUP <group_name> (read-only)
   sge_dstring_clear(&buffer);
   sge_dstring_sprintf(&buffer, "%s GROUP %s", prefix, lGetString(old_job, JB_group));
   ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

   // JSV JOB_ID <jid> (optional; read-only)
   if (u_long32 jid = lGetUlong(old_job, JB_job_number); jid > 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s JOB_ID " sge_u32, prefix, jid);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // JSV COMMAND
   //    -b y ... <command>      => format := <command>
   //    -b n ... <job_script>   => format := <file>
   //    -b n                    => format := "STDIN"
   {
      const char *script_name = lGetString(old_job, JB_script_file);

      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s CMDNAME %s", prefix, (script_name != nullptr) ? script_name : "NONE");
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // JSV SCRIPT_ARGS
   {
      const lList *list = lGetList(old_job, JB_job_args);
      const lListElem *elem;
      int i = 0;

      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s CMDARGS " sge_u32, prefix, lGetNumberOfElem(list));
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

      for_each_ep(elem, list) {
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s CMDARG%d %s", prefix, i, lGetString(elem, ST_name));
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
         i++;
      }
   }
   
   // -a
   // PARAM a <date_time> (optional; <date_time> := CCYYMMDDhhmm.SS)
   if (time_t clocks = static_cast<time_t>(lGetUlong64(old_job, JB_execution_time)) / 1000000; clocks > 0) {
      struct tm time_struct = {0};

      localtime_r(&clocks, &time_struct);
      sge_dstring_clear(&buffer);
      // tm_mon counts from 0, the date format from 1 (CS-3137)
      sge_dstring_sprintf(&buffer, "%s a %04d%02d%02d%02d%02d.%02d", prefix, time_struct.tm_year + 1900,
                          time_struct.tm_mon + 1, time_struct.tm_mday, time_struct.tm_hour, time_struct.tm_min,
                          time_struct.tm_sec);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -ac variable[=value],... (optional; also contains result of -dc and -sc options)
   if (const lList *context_list = lGetList(old_job, JB_context); context_list != nullptr) {
      lListElem *tmp_job = lCopyElem(old_job);
      lList* tmp = nullptr;

      lXchgList(tmp_job, JB_context, &tmp);
      set_context(tmp, tmp_job);
      context_list = lGetList(tmp_job, JB_context);
      if (context_list != nullptr) {
         bool first = true;

         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "PARAM ac");
         const lListElem *context = nullptr;
         for_each_ep(context, context_list) {
            const char *name = lGetString(context, VA_variable);
            const char *value = lGetString(context, VA_value);

            sge_dstring_sprintf_append(&buffer, (first) ? " " : ",");
            first = false;
            if (value != nullptr) {
               sge_dstring_sprintf_append(&buffer, "%s=%s", name, value);
            } else {
               sge_dstring_sprintf_append(&buffer, "%s", name);
            }
         }
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
      lFreeList(&tmp);
      lFreeElem(&tmp_job);
   }

   // -ar (optional)
   if (u_long32 ar_id = lGetUlong(old_job, JB_ar); ar_id > 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s ar " sge_u32, prefix, ar_id);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -A <account_string> (optional)
   if (const char *account_string = lGetString(old_job, JB_account); account_string != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s A %s", prefix, account_string);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -b y|n
   // PARAM b y|n (optional; only available if -b y was specified)
   if (job_is_binary(old_job)) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s b %c", prefix, job_is_binary(old_job) ? 'y' : 'n');
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -c n|s|m|x   or
   // -c <interval>
   // PARAM c_occasion <occasion_string> (optional; <occasion_string> := ['n']['s']['m']['x']
   // PARAM c_interval <interval> (optional; <interval> := <2_digits>:<2_digits>:<2_digits>)
   if (u_long32 interval = lGetUlong(old_job, JB_checkpoint_interval); interval > 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s c_interval ", prefix);
      double_print_time_to_dstring((double)interval, &buffer);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }
   if (u_long32 attr = lGetUlong(old_job, JB_checkpoint_attr); attr > 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s c_occasion ", prefix);
      job_get_ckpt_attr(attr, &buffer);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -ckpt name (optional)
   if (const char *ckpt = lGetString(old_job, JB_checkpoint_name); ckpt != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s ckpt %s", prefix, ckpt);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -cwd
   // Different to commandline. If -cwd was specified it will be exported to the JSV by passing
   // the complete path. To remove the path the JSV has to pass an empty path. (optional)
   if (const char *cwd = lGetString(old_job, JB_cwd); cwd != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s cwd %s", prefix, cwd);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   /* -C (not handled in JSV) */
   /* -dc (handled as part of -ac parameter) */
   /* -display <display_name> (handled below where -v/-V is handled) */

   // -dl <date_time> (optional)
   if (time_t clocks = static_cast<time_t>(lGetUlong64(old_job, JB_deadline)) / 1000000; clocks > 0) {
      struct tm time_struct = {0};

      localtime_r(&clocks, &time_struct);
      sge_dstring_clear(&buffer);
      // tm_mon counts from 0, the date format from 1 (CS-3137)
      sge_dstring_sprintf(&buffer, "%s dl %04d%02d%02d%02d%02d.%02d", prefix, time_struct.tm_year + 1900,
                          time_struct.tm_mon + 1, time_struct.tm_mday, time_struct.tm_hour, time_struct.tm_min,
                          time_struct.tm_sec);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   /* -hard (handled as [global|master|server]_[l|q]_hard */

   // -hold_jid wc_job_list (optional)
   if (const lList *hold_jid_list = lGetList(old_job, JB_jid_request_list); hold_jid_list != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s hold_jid", prefix);
      const lListElem *hold_jid;
      bool first = true;
      for_each_ep(hold_jid, hold_jid_list) {
         sge_dstring_append_char(&buffer, first ? ' ' : ',');
         if (const char *name = lGetString(hold_jid, JRE_job_name); name != nullptr) {
            sge_dstring_sprintf_append(&buffer, "%s", name);
         } else {
            sge_dstring_sprintf_append(&buffer, sge_u32, lGetUlong(hold_jid, JRE_job_number));
         }
         first = false;
      }
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -hold_jid_ad wc_job_list (optional)
   if (const lList *hold_jid_list = lGetList(old_job, JB_ja_ad_request_list); hold_jid_list != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s hold_jid_ad", prefix);
      bool first = true;
      const lListElem *hold_jid;
      for_each_ep(hold_jid, hold_jid_list) {
         sge_dstring_append_char(&buffer, first ? ' ' : ',');
         if (const char *name = lGetString(hold_jid, JRE_job_name); name != nullptr) {
            sge_dstring_sprintf_append(&buffer, "%s", name);
         } else {
            u_long32 jid = lGetUlong(hold_jid, JRE_job_number);
            sge_dstring_sprintf_append(&buffer, sge_u32, jid);
         }
         first = false;
      }
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -h (optional; only available if job is in user hold)
   //
   // in difference with the qsub -h switch the setting is provided as (PARAM h u) where 'u' means "user hold"
   // 'n' would mean "no hold" but in this case the parameter is not provided to the JSV script
   if (const lList *hold_list = lGetList(old_job, JB_ja_u_h_ids); hold_list != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s h u", prefix);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -inherit (not handled in JSV)

   // -j y | n (optional; only available when -j y was specified)
   if (const bool merge = lGetBool(old_job, JB_merge_stderr)) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s j %c", prefix, merge ? 'y' : 'n');
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -js job_share (optional)
   if (u_long32 job_share = lGetUlong(old_job, JB_jobshare); job_share > 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s js " sge_u32, prefix, job_share);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -l (optional)
   //
   // -scope GLOBAL -hard -l =>
   // PARAM global_l_hard <centry_list>
   // PARAM l_hard <centry_list> (to be compatible with old JSV scripts)
   //
   // -scope GLOBAL -soft -l =>
   // PARAM global_l_soft <centry_list>
   // PARAM l_soft <centry_list> (to be compatible with old JSV scripts)
   //
   // -scope MASTER -hard -l =>
   // PARAM master_l_hard <centry_list>
   //
   // -scope SLAVE -hard -l =>
   // PARAM slave_l_hard <centry_list>
   {
      const std::vector<std::tuple<const int, const bool, std::vector<std::string>>> resource_table = {
         std::make_tuple(JRS_SCOPE_GLOBAL, true, std::vector<std::string>{"global_l_hard", "l_hard"}),
         std::make_tuple(JRS_SCOPE_GLOBAL, false, std::vector<std::string>{"global_l_soft", "l_soft"}),
         std::make_tuple(JRS_SCOPE_MASTER, true, std::vector<std::string>{"master_l_hard"}),
         std::make_tuple(JRS_SCOPE_SLAVE, true, std::vector<std::string>{"slave_l_hard"}),
      };
      for (const auto&[scope, hard, attr_names] : resource_table) {
         const lList *resource_list = job_get_resource_list(old_job, scope, hard);
         for (const auto &attr_name : attr_names) {
            jsv_send_resource_list(jsv, answer_list, prefix, attr_name.c_str(), resource_list);
         }
      }
   }

   // -m [b][e][a][s] or n (optional; only provided to JSV script if != 'n'
   if (u_long32 mail_options = lGetUlong(old_job, JB_mail_options); mail_options > 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s m ", prefix);
      sge_mailopt_to_dstring(mail_options, &buffer);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -M <mail_addr>, ... (optional)
   if (const lList *mail_list = lGetList(old_job, JB_mail_list); mail_list != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s M", prefix);
      const lListElem *mail;
      bool first = true;
      for_each_ep(mail, mail_list) {
         const char *user = lGetString(mail, MR_user);
         sge_dstring_append_char(&buffer, first ? ' ' : ',');
         sge_dstring_append(&buffer, user);
         if (const char *host = lGetHost(mail, MR_host); host != nullptr) {
            sge_dstring_sprintf_append(&buffer, "@%s", host);
         }
         first = false;
      }
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -notify y|n (optional; only available when -notify y was specified)
   if (const bool notify = lGetBool(old_job, JB_notify); notify) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s notify %c", prefix, notify ? 'y' : 'n');
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -now y|n (not available in JSV)

   // -N <job_name>
   // optional; only available if specified during job submission
   if (const char *name = lGetString(old_job, JB_job_name); name != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s N %s", prefix, name);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -noshell y | n (not handled in JSV)
   // -nostdin (not handled in JSV)

   // -o <output_path_list> (optional)
   // -e <output_path_list> (optional)
   // -i <input_path_list> (optional)
   // -S <shell_path_list> (optional)
   // path_list := [hostname':']path,...
   std::vector<std::pair<int, const std::string>> path_list_types = {
      {JB_stdout_path_list, "o"},
      {JB_stderr_path_list, "e"},
      {JB_stdin_path_list, "i"},
      {JB_shell_list, "S"}
   };
   for (const auto&[fst, snd] : path_list_types) {
      if (const lList *path_list = lGetList(old_job, fst); path_list != nullptr) {
         jsv_send_path_list(jsv, answer_list, prefix, snd.c_str(), path_list);
      }
   }

   // -P project_name (optional; only available if specified during submission)
   if (const char *project = lGetString(old_job, JB_project); project != nullptr) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s P %s", prefix, project);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -p priority (optional; only provided if specified during submission and != 0)
   if (int priority = static_cast<int>(lGetUlong(old_job, JB_priority)) - 1024; priority != 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s p %d", prefix, priority);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   // -tc task concurrency (optional; only provided if specified during submission
   if (int max_tasks = static_cast<int>(lGetUlong(old_job, JB_ja_task_concurrency)); max_tasks != 0) {
      sge_dstring_clear(&buffer);
      sge_dstring_sprintf(&buffer, "%s tc %d", prefix, max_tasks);
      ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
   }

   /*
    * -bamount <number>
    * and all other binding information specified with -b...-switches at the command line
    */
   {
      const lListElem *binding_elem = ocs::Binding::binding_get_or_create_elem(old_job, answer_list, JB_binding);

      if (binding_elem != nullptr) {
         // -bamount
         u_long32 amount = lGetUlong(binding_elem, BN_amount);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bamount " sge_u32, prefix, amount);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -btype
         ocs::BindingType::Type type = ocs::Job::binding_get_type(old_job);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s btype %s", prefix, ocs::BindingType::to_string(type).c_str());
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -bunit
         ocs::BindingUnit::Unit unit = ocs::Job::binding_get_unit(old_job);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bunit %s", prefix, ocs::BindingUnit::to_string(unit).c_str());
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -bstrategy
         ocs::BindingStrategy::Strategy strategy = ocs::Job::binding_get_strategy(old_job);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bstrategy %s", prefix, ocs::BindingStrategy::to_string(strategy).c_str());
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -bstart
         ocs::BindingStart::Start start = ocs::Job::binding_get_start(old_job);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bstart %s", prefix, ocs::BindingStart::to_string(start).c_str());
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -bstop
         ocs::BindingStop::Stop stop = ocs::Job::binding_get_stop(old_job);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bstop %s", prefix, ocs::BindingStop::to_string(stop).c_str());
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -binstance
         ocs::BindingInstance::Instance instance = ocs::Job::binding_get_instance(old_job);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s binstance %s", prefix, ocs::BindingInstance::to_string(instance).c_str());
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -bfilter
         const char *filter = lGetString(binding_elem, BN_filter);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bfilter %s", prefix, filter != nullptr ? filter : NONE_STR);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));

         // -bsort
         const char *sort = lGetString(binding_elem, BN_sort);
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s bsort %s", prefix, sort != nullptr ? sort : NONE_STR);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
   }

   /* 
    * -pe name n[-[m]] (optional)
    *
    * PARAM pe_name <pe_name>
    * PARAM pe_min <min_number>
    * PARAM pe_max <max_number>
    *
    *                min_number  max_number
    *    -pe pe 4    4           4
    *    -pe pe 4-8  4           8
    *    -pe pe 4-   4           9999999
    *    -pe pe -8   1           8
    */
   {
      const char *pe_name = lGetString(old_job, JB_pe);
      const lList *range_list = lGetList(old_job, JB_pe_range);
      const lListElem *range = lFirst(range_list);

      if (pe_name != nullptr) {
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s pe_name %s", prefix, pe_name);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
      if (range != nullptr) {
         u_long32 min = lGetUlong(range, RN_min);
         u_long32 max = lGetUlong(range, RN_max);

         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s pe_min " sge_u32, prefix, min);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s pe_max " sge_u32, prefix, max);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
   }

   /* -pty y|n (not available in JSV) */

   // -q wc_queue_list (optional; see man page sge_types(1) for wc_queue_list specification)
   //
   // -scope GLOBAL -hard -q =>
   // PARAM global_q_hard <wc_queue_list>
   // PARAM q_hard <wc_queue_list> (for compatibility)
   //
   // -scope GLOBAL -soft -q =>
   // PARAM global_q_soft <wc_queue_list>
   // PARAM q_soft <wc_queue_list> (for compatibility)
   //
   // -scope MASTER (-hard) -q =>
   // PARAM master_q_hard <wc_queue_list>
   // PARAM masterq <wc_queue_list> (for compatibility)
   //
   // -scope SLAVE (-hard) -q =>
   // PARAM slave_q_hard <wc_queue_list>
   {
      const lList *hard_queue_list = job_get_queue_list(old_job, JRS_SCOPE_GLOBAL, true);
      for (std::vector<std::string> global_hard_attr_names = {"global_q_hard", "q_hard"};
           const auto &attr_name : global_hard_attr_names) {
         jsv_send_queue_list(jsv, answer_list, prefix, attr_name.c_str(), hard_queue_list);
      }

      const lList *soft_queue_list = job_get_queue_list(old_job, JRS_SCOPE_GLOBAL, false);
      for (std::vector<std::string> global_soft_attr_names = {"global_q_soft", "q_soft"};
           const auto &attr_name : global_soft_attr_names) {
         jsv_send_queue_list(jsv, answer_list, prefix, attr_name.c_str(), soft_queue_list);
      }

      const lList *master_hard_queue_list = job_get_queue_list(old_job, JRS_SCOPE_MASTER, true);
      for (std::vector<std::string> master_hard_attr_names = {"master_q_hard", "masterq"};
           const auto &attr_name : master_hard_attr_names) {
         jsv_send_queue_list(jsv, answer_list, prefix, attr_name.c_str(), master_hard_queue_list);
      }

      const lList *slave_hard_queue_list = job_get_queue_list(old_job, JRS_SCOPE_SLAVE, true);
      jsv_send_queue_list(jsv, answer_list, prefix, "slave_q_hard", slave_hard_queue_list);
   }

   /* 
    * -R y|n 
    * optional; only available if specified during submission and value is y
    */
   {
      if (bool reserve = lGetBool(old_job, JB_reserve) ? true : false; reserve) {
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s R %c", prefix, reserve ? 'y' : 'n');
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
   }

   /* 
    * -r y|n 
    * optional; only available if specified during submission and value is y 
    */
   {
      if (u_long32 restart = lGetUlong(old_job, JB_restart); restart == 1) {
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s r %c", prefix, (restart == 1) ? 'y' : 'n');
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
   }

   /* -sc (handled as part of -ac) */

   /* 
    * -shell y|n 
    * optional; only available if -shell n was specified    
    */
   {
      if (bool no_shell = job_is_no_shell(old_job); no_shell) {
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s shell %c", prefix, !no_shell ? 'y' : 'n');
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
   }

   /* -soft (handled as l_soft and q_soft) */

   /* -sync y|n (not available in JSV) */

   /*
    * -t min[-max[:step]] (optional; only available if specified during submission 
    * and if values differ from "1-1:1") 
    * PARAM t_min <number>
    * PARAM t_max <number>
    * PARAM t_step <number>
    */
   {
      if (const lListElem *ja_structure = lFirst(lGetList(old_job, JB_ja_structure)); ja_structure != nullptr) {
         u_long32 min, max, step;
         range_get_all_ids(ja_structure, &min, &max, &step);

         /*
          * if -t is not specified then all values will be 1 therefore we have to 
          * provide the values to JSV only if one value differes from 1
          */
         if (max != 1 || min != 1 || step != 1) {
            sge_dstring_clear(&buffer);
            sge_dstring_sprintf(&buffer, "%s t_min " sge_u32, prefix, min);
            ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
            sge_dstring_clear(&buffer);
            sge_dstring_sprintf(&buffer, "%s t_max " sge_u32, prefix, max);
            ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
            sge_dstring_clear(&buffer);
            sge_dstring_sprintf(&buffer, "%s t_step " sge_u32, prefix, step);
            ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
         }
      }
   }

   /* -terse (ignored in JSV. it is just to late to change this) */
   /* -u username,... (not handled in JSV because only available for qalter) */
   /* -v variable[=value],... (handles also -V; done below after all params are handled */
   /* -verbose (not available in JSV) */
   /* -V (handled as part of -v) */

   /* 
    * -w e|w|n|v|p 
    * optional; only sent to JSV if != 'n') 
    */
   {
      if (u_long32 verify = lGetUlong(old_job, JB_verify_suitable_queues); verify > 0) {
         sge_dstring_clear(&buffer);
         sge_dstring_sprintf(&buffer, "%s w ", prefix);
         job_get_verify_attr(verify, &buffer);
         ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
      }
   }

   /* command (handled as PARAM SCRIPT NAME above) */
   /* command_args (handeled as PARAM SCRIPT above) */
   /* xterm_args (handeled as PARAM SCRIPT above) */

   /* 
    * handle -v -V and -display here 
    * TODO: EB: JSV: PARSING
    */  
   {
      lList *env_list = nullptr;

      /* make a copy of the environment */
      var_list_copy_env_vars_and_value(&env_list, lGetList(old_job, JB_env_list));

      /* remove certain variables which don't come from the user environment */
      var_list_remove_prefix_vars(&env_list, VAR_PREFIX);
      var_list_remove_prefix_vars(&env_list, VAR_PREFIX_NR);

      /* 
       * if there is a DISPLAY variable and if the client is qsh/qrsh
       * then we will send the DISPLAY value as if it originally came 
       * from -display switch.
       */
      if (const lListElem *display = lGetElemStr(env_list, VA_variable, "DISPLAY"); display != nullptr) {
         const char *value = lGetString(display, VA_value);

         if (u_long32 prog_id = component_get_component_id();
             value != nullptr && (strcmp(prognames[prog_id], "qsh") == 0 || strcmp(prognames[prog_id], "qrsh") == 0)) {
            sge_dstring_clear(&buffer);
            sge_dstring_sprintf(&buffer, "PARAM display %s", value);
            ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
         } 
      }

      /* send the variables to the JSV but only if it was requested */
      if (lGetBool(jsv, JSV_send_env)) {
         const lListElem *env = nullptr;
         for_each_ep(env, env_list) {
            const char *value = lGetString(env, VA_value);
            const char *name = lGetString(env, VA_variable);
            size_t length, i;

            // CS-3301: the name is a field of the line, a blank would shift the value into the
            // name, "=" or a control character cannot be part of a variable name of the job
            bool name_ok = name != nullptr && *name != '\0';
            for (const char *n = name; name_ok && *n != '\0'; n++) {
               if (*n == ' ' || *n == '=' || iscntrl(static_cast<unsigned char>(*n))) {
                  name_ok = false;
               }
            }
            if (!name_ok) {
               answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_ENVNAME_S,
                                       name != nullptr ? name : "");
               ret = false;
               break;
            }

            sge_dstring_clear(&buffer);
            sge_dstring_sprintf(&buffer, "ENV ADD %s ", name);
            length = (value != nullptr) ? strlen(value) : 0;
            for (i = 0; i < length; i++) {
               char in[] = {
                  '\\', '\n', '\r', '\t', '\a', '\b', '\v', '\0'
               };
               // CS-3315: the backslash is escaped too, so a literal "\n" in a value is not taken for a
               // newline; the JSV libraries and jsv_handle_env_command() decode with the same table
               const char *out[] = {
                  "\\\\", "\\n", "\\r", "\\t", "\\a", "\\b", "\\v", ""
               };
               int j = 0;
               bool already_handled = false;
   
               while (in[j] != '\0') {
                  if (in[j] == value[i]) {
                     sge_dstring_append(&buffer, out[j]);
                     already_handled = true;
                  }
                  j++;
               }
               if (!already_handled) {
                  sge_dstring_append_char(&buffer, value[i]); 
               }
            }
            ret &= jsv_send_command(jsv, answer_list, sge_dstring_get_string(&buffer));
         }
      }
      lFreeList(&env_list);
   }

   /* script got all parameters. now verification can start */
   if (ret) {
      ret &= jsv_send_command(jsv, answer_list, "BEGIN");
   }

   /* cleanup */
   sge_dstring_free(&buffer);

   DRETURN(ret);
}

/**
 * @brief Handle a LOG line of a JSV script
 *
 * A server JSV writes the message to the qmaster messages file, a client JSV prints it.
 * A line without a level is logged like one with an unknown level, as a warning (CS-3139).
 *
 * @param jsv the JSV (JSV_Type)
 * @param answer_list not used
 * @param c the command, LOG
 * @param s the level, INFO, WARNING or ERROR; nullptr if the line has none
 * @param a the message, nullptr if the line has none
 * @return true
 */
static bool
jsv_handle_log_command(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a) {
   DENTER(TOP_LAYER);
   const char *args = sge_dstring_get_string(a);

   if (args == nullptr) {
      /* empty message will print an empty line (only newline) */
      args = "";
   }
   if (strcmp(lGetString(jsv, JSV_context), JSV_CONTEXT_CLIENT) != 0) {
      const char *sub_command = sge_dstring_get_string(s);
      if (sub_command == nullptr) {
         sub_command = "";
      }
      if (strcmp(sub_command, "INFO") == 0) {
         INFO("%s", args);
      } else if (strcmp(sub_command, "WARNING") == 0) {
         WARNING("%s", args);
      } else if (strcmp(sub_command, "ERROR") == 0) {
         ERROR("%s", args);
      } else {
         WARNING(MSG_JSV_LOG_SS, sge_dstring_get_string(c), sub_command);
      }
   } else {
      printf("%s\n", args);
   }
   DRETURN(true);
}

/**
 * @brief Decode an environment value of an ENV ADD or ENV MOD answer of a JSV
 *
 * Reverses the escaping of the values sent to a JSV: "\\" becomes a backslash, "\n", "\r", "\t", "\a", "\b"
 * and "\v" the control characters; any other sequence is kept as it is (CS-3315).
 *
 * @param value the value as the JSV sent it
 * @return the decoded value
 */
static std::string
jsv_env_value_decode(const char *value) {
   std::string decoded;
   for (const char *c = value; c != nullptr && *c != '\0'; c++) {
      if (*c == '\\' && c[1] != '\0') {
         char out = '\0';
         switch (c[1]) {
            case '\\': out = '\\'; break;
            case 'n': out = '\n'; break;
            case 'r': out = '\r'; break;
            case 't': out = '\t'; break;
            case 'a': out = '\a'; break;
            case 'b': out = '\b'; break;
            case 'v': out = '\v'; break;
            default: break;
         }
         if (out != '\0') {
            decoded += out;
            c++;
            continue;
         }
      }
      decoded += *c;
   }
   return decoded;
}

/**
 * @brief Handle an ENV line of a JSV script, which adds, modifies or deletes an environment variable of the job
 *
 * A line without the modification or the variable name is answered as invalid, like one with an
 * unknown modification (CS-3139). ADD and MOD without a value set the variable to the empty string, like
 * qsub -v NAME=; the JSV libraries send an empty value that way, as "ENV ADD NAME " (CS-3421). DEL takes no
 * value.
 *
 * @param jsv the JSV (JSV_Type), holding the new job
 * @param answer_list receives an error message
 * @param c the command, ENV
 * @param s the modification, ADD, MOD or DEL; nullptr if the line has none
 * @param a the variable name, followed by the value for ADD and MOD; nullptr if the line has none
 * @return true if the line was applied, false on an error
 */
static bool
jsv_handle_env_command(lListElem *jsv, lList **answer_list, const dstring *c, const dstring *s, const dstring *a)
{
   bool ret = true;
   dstring variable = DSTRING_INIT;
   dstring value = DSTRING_INIT;
   bool skip_check = false;
   lList *local_answer_list = nullptr;
   auto *new_job = static_cast<lListElem *>(lGetRef(jsv, JSV_new_job));

   DENTER(TOP_LAYER);

   jsv_split_token(a, &variable, &value);
   const char *mod = sge_dstring_get_string(s);
   const char *var = sge_dstring_get_string(&variable);
   const char *val = sge_dstring_get_string(&value);

   DPRINTF("got from JSV \"%s %s %s\"", (mod != nullptr) ? mod : "", (var != nullptr) ? var : "",
           (val != nullptr) ? val : "");

   if (var != nullptr && strcmp(var, "__JSV_TEST_RESULT") == 0) {
      lSetBool(jsv, JSV_test, true);
      lSetUlong(jsv, JSV_test_pos, 0);
      // a missing expected result means no check (CS-3139)
      lSetString(jsv, JSV_result, val != nullptr ? val : "");
      skip_check = true;
   }

   if (skip_check != true) {
      // CS-3421: a missing value of ADD or MOD is the empty value, only DEL must come without one
      if (mod != nullptr && var != nullptr &&
          (strcmp(mod, "MOD") == 0 || strcmp(mod, "ADD") == 0 || (strcmp(mod, "DEL") == 0 && val == nullptr))) {
         lList *env_list = lGetListRW(new_job, JB_env_list);
         lListElem *env_variable = nullptr;

         if (var != nullptr) {
            env_variable = lGetElemStrRW(env_list, VA_variable, var); 
         }
         if (strcmp("ADD", mod) == 0 || strcmp("MOD", mod) == 0) {
            if (env_variable == nullptr) {
               env_variable = lAddSubStr(new_job, VA_variable, var, JB_env_list, VA_Type);
            }
            // CS-3315: the value comes escaped like the values sent to the JSV
            // CS-3421: jsv_env_value_decode() returns the empty string for a missing value
            lSetString(env_variable, VA_value, jsv_env_value_decode(val).c_str());
         } else if (strcmp("DEL", mod) == 0) {
            if (env_variable != nullptr) {
               lRemoveElem(env_list, &env_variable);
            }
         } else {
            answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, "\"ENV %s %s %s\" is invalid\n",
                                    (mod != nullptr) ? mod : "<null>", (var != nullptr) ? var : "<null>", (val != nullptr) ? val : "<null>");
            ret = false;
         }
      } else {
         answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, "\"ENV %s %s %s\" is invalid\n",
                                 (mod != nullptr) ? mod : "<null>", (var != nullptr) ? var : "<null>", (val != nullptr) ? val : "<null>");
         ret = false;
      }
   }

   /*
    * if we are in test mode the we have to check the expected result.
    * in test mode we will reject jobs if we did not get the expected
    * result otherwise
    * we will accept the job with the ret value set above including
    * the created error messages.
    */
   if (lGetBool(jsv, JSV_test) && !skip_check) {
      const char *result_string = lGetString(jsv, JSV_result);

      if (const u_long32 result_pos = lGetUlong(jsv, JSV_test_pos);
          result_string != nullptr && strlen(result_string) > result_pos) {
         if (const bool result = (result_string[result_pos] == '1') ? true : false;
             result != ret) {
            answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, "\"ENV %s %s %s\" was unexpectedly %s\n",
                                    (mod != nullptr) ? mod : "<null>", (var != nullptr) ? var : "<null>", (val != nullptr) ? val : "<null>", ret ? "accepted" : "rejected");
            ret = false;
         } else {
            ret = true;
         }
      }
      lSetUlong(jsv, JSV_test_pos, lGetUlong(jsv, JSV_test_pos) + 1);
   }
   answer_list_append_list(answer_list, &local_answer_list);

   sge_dstring_free(&variable);
   sge_dstring_free(&value);
   DRETURN(ret);
}

/**
 * @brief Read one complete line from a stream of a JSV process
 *
 * The pipes of a JSV are non-blocking. ocs_read_line() stops at end of file, which getc() also returns while the
 * script has not written more yet, and returns what it got as a line: the start of a line the script writes in
 * several parts was handled as a command and the rest became the first answer for the next job (CS-3308).
 * This function keeps an incomplete line in the JSV element and returns a line only once it is complete. Like
 * ocs_read_line() it skips empty lines and leading whitespace. When the script has closed the stream, the
 * incomplete rest is returned as the last line.
 *
 * @param jsv the JSV
 * @param pending_field JSV_out_pending or JSV_err_pending, the field that keeps the incomplete line of the stream
 * @param fp the stream, stdout or stderr of the JSV process
 * @param line receives the line without its newline
 * @return true if a line was read, false if there is no complete line yet
 */
static bool
jsv_read_line(lListElem *jsv, const int pending_field, FILE *fp, std::string &line) {
   DENTER(TOP_LAYER);
   if (fp == nullptr) {
      DRETURN(false);
   }
   const char *kept = lGetString(jsv, pending_field);
   std::string pending = kept != nullptr ? kept : "";

   clearerr(fp);
   int c;
   while ((c = getc(fp)) != EOF) {
      if (c == '\n') {
         if (const size_t start = pending.find_first_not_of(" \t\r\f\v"); start != std::string::npos) {
            line = pending.substr(start);
            lSetString(jsv, pending_field, "");
            DRETURN(true);
         }
         pending.clear();
      } else {
         pending.push_back(static_cast<char>(c));
      }
   }

   // the script closed the stream: hand out what is left
   if (feof(fp) && !ferror(fp)) {
      if (const size_t start = pending.find_first_not_of(" \t\r\f\v"); start != std::string::npos) {
         line = pending.substr(start);
         lSetString(jsv, pending_field, "");
         DRETURN(true);
      }
      pending.clear();
   }
   lSetString(jsv, pending_field, pending.c_str());
   DRETURN(false);
}

/**
 * @brief Wait until a JSV process has written to its stdout or stderr, or a timeout has passed
 *
 * jsv_read_line() reads the streams until they are empty, so the stdio buffers hold no unread data
 * when this function is called and the pipes themselves can be polled. Waiting on the pipes instead
 * of sleeping a fixed time lets the answer of the script be handled as soon as it arrives; a fixed
 * sleep of 10 ms cost up to 10 ms for each answer the master waits for (CS-3370). When the script
 * has closed a stream, poll() returns at once; the function then sleeps 10 ms as before so that a
 * dead script does not make the caller spin until its timeout.
 *
 * @param jsv the JSV (JSV_Type), started
 * @param timeout_us the longest time to wait, in microseconds
 */
static void
jsv_wait_for_output(const lListElem *jsv, const u_long64 timeout_us) {
   DENTER(TOP_LAYER);
   pollfd pfds[2]{};
   nfds_t count = 0;
   for (FILE *fp : {static_cast<FILE *>(lGetRef(jsv, JSV_out)), static_cast<FILE *>(lGetRef(jsv, JSV_err))}) {
      if (fp != nullptr) {
         pfds[count].fd = fileno(fp);
         pfds[count].events = POLLIN;
         count++;
      }
   }
   if (count == 0) {
      sge_usleep(10000);
      DRETURN_VOID;
   }
   const int timeout_ms = static_cast<int>(std::clamp<u_long64>((timeout_us + 999) / 1000, 1, 1000));
   bool readable = false;
   const int ready = poll(pfds, count, timeout_ms);
   for (nfds_t i = 0; ready > 0 && i < count; i++) {
      if (pfds[i].revents & POLLIN) {
         readable = true;
      }
   }
   // poll() returned at once without data: a closed stream (POLLHUP) or an error
   if (ready != 0 && !readable) {
      sge_usleep(10000);
   }
   DRETURN_VOID;
}

/**
 * @brief Discard what a JSV process wrote to its stdout before the verification of a job starts
 *
 * Between two jobs a JSV has nothing to say: its answer for a job ends with the RESULT line. Lines it
 * wrote after that line, or a line it did not finish, would be read as the answer for the next job,
 * which may be the job of another user (CS-3415). They are read without waiting, logged as a warning
 * and dropped, also the incomplete line kept in JSV_out_pending.
 *
 * @param jsv the JSV (JSV_Type), started
 */
static void
ocs_jsv_discard_stale_output(lListElem *jsv) {
   DENTER(TOP_LAYER);
   std::string line;
   while (jsv_read_line(jsv, JSV_out_pending, static_cast<FILE *>(lGetRef(jsv, JSV_out)), line)) {
      WARNING(MSG_JSV_STALEOUTPUT_SS, lGetString(jsv, JSV_command), line.c_str());
   }
   if (const char *pending = lGetString(jsv, JSV_out_pending); pending != nullptr && *pending != '\0') {
      WARNING(MSG_JSV_STALEOUTPUT_SS, lGetString(jsv, JSV_command), pending);
      lSetString(jsv, JSV_out_pending, "");
   }
   DRETURN_VOID;
}

/**
 * @brief Start a communication cycle with a JSV script to verify one job
 *
 * The job to be verified has to be stored in 'jsv' as attribute JSV_new_job. Depending on the response
 * of the JSV instance, JSV_restart, JSV_soft_shutdown, JSV_done and JSV_new_job of 'jsv' are changed.
 * A line without a command is answered like one with an unknown command (CS-3139).
 *
 * The protocol stays in step with the JSV process, which serves the next job as well (CS-3415):
 * - output left over from an earlier job is discarded before START is sent;
 * - PARAM, ENV and RESULT lines that arrive before STARTED cannot belong to this job and are discarded;
 * - when a handler rejects a line of the answer, the job is rejected, the further lines of the answer are
 *   read and discarded up to the RESULT line, and the process stays in use. Only a failed STARTED
 *   handler, which leaves the JSV without BEGIN, or a failed write of START restart the process, as do an
 *   unknown command (ERROR included), output on stderr and a timeout.
 *
 * @param jsv the JSV (JSV_Type)
 * @param answer_list receives errors (AN_Type)
 * @return true on success, false on an error
 * @note MT-NOTE: jsv_do_communication() is MT safe
 */
bool 
jsv_do_communication(lListElem *jsv, lList **answer_list)
{
   DENTER(TOP_LAYER);
   bool ret = true;

   /*
    * Try to read some error messages from stderr. There still has no command been send
    * to JSV but the initialization code might also cause errors....
    */
   std::string input;
   while (jsv_read_line(jsv, JSV_err_pending, static_cast<FILE *>(lGetRef(jsv, JSV_err)), input)) {
      ERROR(MSG_JSV_LOGMSG_S, input.c_str());
      // SGE_EVENT holds a line from the JSV script, never a format
      answer_list_add(answer_list, SGE_EVENT, STATUS_DENIED, ANSWER_QUALITY_ERROR);
      ret = false;
   }
   // STARTED of this job has arrived
   bool started = false;
   // a line of the answer was rejected: the job is rejected, the answer is read up to RESULT
   bool rejected = false;
   if (ret) {
      ocs_jsv_discard_stale_output(jsv);
      DPRINTF("JSV - START will be sent\n");
      ret &= jsv_send_command(jsv, answer_list, "START");
      if (!ret) {
         // the process does not take input any more
         lSetBool(jsv, JSV_restart, true);
         lSetBool(jsv, JSV_soft_shutdown, false);
      }
   }
   if (ret) {
      u_long64 start_time = sge_get_gmt64();
      bool do_retry = true;
      u_long64 jsv_timeout = sge_gmt32_to_gmt64(10);
      
      if (strcmp(lGetString(jsv, JSV_context), JSV_CONTEXT_CLIENT) == 0 && getenv("SGE_JSV_TIMEOUT") != nullptr) {
         if (atoi(getenv("SGE_JSV_TIMEOUT")) > 0) {
            jsv_timeout = sge_gmt32_to_gmt64(atoi(getenv("SGE_JSV_TIMEOUT")));
            DPRINTF("JSV_TIMEOUT value of " sge_u64 " µs being used from environment variable\n", jsv_timeout);
         }         
      } else {
         jsv_timeout = sge_gmt32_to_gmt64(mconf_get_jsv_timeout());
         DPRINTF("JSV_TIMEOUT value of " sge_u64 " µs being used from qmaster parameter\n", jsv_timeout);
      }

      lSetBool(jsv, JSV_done, false);
      lSetBool(jsv, JSV_soft_shutdown, true);
      while (!lGetBool(jsv, JSV_done)) {
         if (sge_get_gmt64() - start_time > jsv_timeout) {
            DPRINTF("JSV - master waited longer than " sge_u64 " µs to get response from JSV\n", jsv_timeout);
            /*
             * In case of a timeout we try it a second time. In that case we kill
             * the old instance and start a new one before we continue
             * with the verification. Otherwise we report an error which will
             * automatically reject the job which should be verified.
             */
            if (do_retry) {
               DPRINTF("JSV - will retry verification\n");
               lSetBool(jsv, JSV_restart, false);
               lSetBool(jsv, JSV_accept, false);
               lSetBool(jsv, JSV_done, false);
               DPRINTF("JSV process will be stopped now\n");
               ret &= jsv_stop(jsv, answer_list, false);
               if (ret) {
                  DPRINTF("JSV process will be started now\n");
                  ret &= jsv_start(jsv, answer_list);
               }
               if (ret) {
                  DPRINTF("JSV process gets START command\n");
                  while (jsv_read_line(jsv, JSV_err_pending, static_cast<FILE *>(lGetRef(jsv, JSV_err)), input)) {
                     ERROR(MSG_JSV_LOGMSG_S, input.c_str());
                  }
                  // the new process starts the protocol for this job from the beginning
                  started = false;
                  ret &= jsv_send_command(jsv, answer_list, "START");
               }
               if (!ret) {
                  // CS-3303: the JSV could not be restarted, its streams are closed (nullptr);
                  // end the communication and restart it with the next job instead of reading
                  // from the closed streams below
                  DPRINTF("JSV - restart failed\n");
                  lSetBool(jsv, JSV_restart, true);
                  lSetBool(jsv, JSV_soft_shutdown, false);
                  lSetBool(jsv, JSV_done, true);
               }
               start_time = sge_get_gmt64();
               do_retry = false;
            } else {
               DPRINTF("JSV - reject due to timeout in communication process\n");
               answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, "got no response from JSV script " SFQ, lGetString(jsv, JSV_command));
               lSetBool(jsv, JSV_restart, true);
               lSetBool(jsv, JSV_soft_shutdown, false);
               lSetBool(jsv, JSV_done, true);
            }
         } else {
            const auto err_stream = static_cast<FILE *>(lGetRef(jsv, JSV_err));
            const auto out_stream = static_cast<FILE *>(lGetRef(jsv, JSV_out));
            if (err_stream == nullptr || out_stream == nullptr) {
               // CS-3303: never read from a JSV whose process is not running
               answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR,
                                       "got no response from JSV script " SFQ, lGetString(jsv, JSV_command));
               lSetBool(jsv, JSV_restart, true);
               lSetBool(jsv, JSV_soft_shutdown, false);
               lSetBool(jsv, JSV_done, true);
               ret = false;
               continue;
            }

            /* 
             * read a line from the script or wait some time before you try again
             * but do this only if there was no message an the stderr stream.
             */
            if (ret) {
               if (jsv_read_line(jsv, JSV_out_pending, out_stream, input)) {
                  dstring sub_command = DSTRING_INIT;
                  dstring command = DSTRING_INIT;
                  dstring args = DSTRING_INIT;
                  jsv_command_t commands[] = {
                     {"PARAM", jsv_handle_param_command},
                     {"ENV", jsv_handle_env_command},
                     {"LOG", jsv_handle_log_command},
                     {"RESULT", jsv_handle_result_command},
                     {"SEND", jsv_handle_send_command},
                     {"STARTED", jsv_handle_started_command},
                     {nullptr, nullptr}
                  };
                  bool handled = false;
                  int i = -1;

                  DPRINTF("JSV << \"%s\"\n", input.c_str());

                  jsv_split_commandline(input.c_str(), &command, &sub_command, &args);
                  const char *command_str = sge_dstring_get_string(&command);
                  /*
                   * jsv_read_line() returns no line of blanks only, so there always is a command.
                   * Should there be none, it is answered like an unknown command (CS-3139).
                   */
                  if (command_str == nullptr) {
                     command_str = "";
                  }

                  const bool is_result = strcmp(command_str, "RESULT") == 0;
                  const bool is_started = strcmp(command_str, "STARTED") == 0;
                  const bool is_job_data = is_result || strcmp(command_str, "PARAM") == 0 ||
                                           strcmp(command_str, "ENV") == 0;
                  if (!started && is_job_data) {
                     // CS-3415: before STARTED the JSV knows nothing of this job, the line belongs to an
                     // earlier one (e.g. written after its RESULT line) and must not change this job
                     WARNING(MSG_JSV_STALEOUTPUT_SS, lGetString(jsv, JSV_command), input.c_str());
                     handled = true;
                  } else if (rejected && !is_result && !is_started && strcmp(command_str, "LOG") != 0) {
                     // CS-3415: the job is rejected already, the rest of its answer is read and dropped
                     DPRINTF("JSV - line of a rejected job is discarded\n");
                     handled = true;
                  } else if (rejected && is_result) {
                     // CS-3415: the answer of the rejected job is complete, the process serves the next job
                     DPRINTF("JSV - RESULT of a rejected job is discarded\n");
                     lSetBool(jsv, JSV_accept, false);
                     lSetBool(jsv, JSV_send_env, false);
                     lSetBool(jsv, JSV_done, true);
                     handled = true;
                  }

                  while (!handled && commands[++i].command != nullptr) {
                     if (strcmp(command_str, commands[i].command) == 0) {
                        handled = true;
                        const bool line_ok = commands[i].func(jsv, answer_list, &command, &sub_command, &args);
                        if (is_started) {
                           started = true;
                        }

                        if (!line_ok && is_started) {
                           // the parameters could not all be sent, the JSV did not get BEGIN and holds a
                           // part of this job; it cannot answer, so it is replaced
                           ret = false;
                           lSetBool(jsv, JSV_accept, false);
                           lSetBool(jsv, JSV_restart, true);
                        } else if (!line_ok && !is_result) {
                           // CS-3415: the job is rejected, but the JSV is still writing its answer; it is
                           // read up to the RESULT line so that none of it is taken for the next job
                           rejected = true;
                           lSetBool(jsv, JSV_accept, false);
                        } else if (!line_ok) {
                           // a RESULT line that cannot be understood ends the answer of this job
                           rejected = true;
                           lSetBool(jsv, JSV_accept, false);
                           lSetBool(jsv, JSV_done, true);
                        }
                        if (!ret || lGetBool(jsv, JSV_restart) || lGetBool(jsv, JSV_accept)) {
                           lSetBool(jsv, JSV_done, true);
                        }
                        break;
                     }
                  }

                  if (!handled) {
                     answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, MSG_JSV_JCOMMAND_S, command_str);
                     lSetBool(jsv, JSV_accept, false);
                     lSetBool(jsv, JSV_restart, true);
                     lSetBool(jsv, JSV_done, true);
                  }

                  /*
                   * set start time for new iteration
                   */
                  start_time = sge_get_gmt64();
                  sge_dstring_free(&sub_command);
                  sge_dstring_free(&command);
                  sge_dstring_free(&args);
               } else {
                  const u_long64 waited = sge_get_gmt64() - start_time;
                  jsv_wait_for_output(jsv, waited < jsv_timeout ? jsv_timeout - waited : 0);
               }
            }

            /* 
             * try to read a line from the error stream. If there is something then restart the
             * script before next check, do not communicate with script anymore during shutdown.
             * The last message in the stderr stream will be sent as answer to the calling function.
             */
            while (jsv_read_line(jsv, JSV_err_pending, err_stream, input)) {
               ERROR(MSG_JSV_LOGMSG_S, input.c_str());
               // SGE_EVENT holds a line from the JSV script, never a format
               answer_list_add(answer_list, SGE_EVENT, STATUS_DENIED, ANSWER_QUALITY_ERROR);
               ret = false;
            }
            if (!ret && !lGetBool(jsv, JSV_done)) {
               answer_list_add_sprintf(answer_list, STATUS_DENIED, ANSWER_QUALITY_ERROR, "JSV stderr is - %s",
                                       input.c_str());
               lSetBool(jsv, JSV_restart, true);
               lSetBool(jsv, JSV_soft_shutdown, false);
               lSetBool(jsv, JSV_done, true);
            }
         }
      }
   }
   if (rejected) {
      ret = false;
   }
   DRETURN(ret);
}

/**
 * Converts a CULL attribute into a switch name as used in the JSV protocol (usually a qalter switch).
 *
 * @param cull_attr CULL attribute
 * @param job A JB_Type object
 * @return Pointer to a static string with the switch name or nullptr if the attribute is not supported.
 */
static const char *
jsv_cull_attr2switch_name(const int cull_attr, const lListElem *job) {
   DENTER(TOP_LAYER);
   const char *ret = nullptr;

   if (cull_attr == JB_execution_time) {
      ret = "a";
   } else if (cull_attr == JB_context) {
      ret = "ac"; // although it might also be a ds or sc request we return ac here
   } else if (cull_attr == JB_ar) {
      ret = "ar";
   } else if (cull_attr == JB_account) {
      ret = "A";
   } else if (cull_attr == JB_binding) {
      ret = "binding";
   } else if (cull_attr == JB_checkpoint_interval) {
      ret = "c_interval";
   } else if (cull_attr == JB_checkpoint_attr) {
      ret = "c_occasion";
   } else if (cull_attr == JB_checkpoint_name) {
      ret = "ckpt";
   } else if (cull_attr == JB_cwd) {
      ret = "cwd";
   } else if (cull_attr == JB_deadline) {
      ret = "dl";
   } else if (cull_attr == JB_stderr_path_list) {
      ret = "e";
   } else if (cull_attr == JB_jid_request_list) {
      ret = "hold_jid";
   } else if (cull_attr == JB_ja_ad_request_list) {
      ret = "hold_jid_ad";
   } else if (cull_attr == JB_ja_tasks) {
      ret = "h";
   } else if (cull_attr == JB_stdin_path_list) {
      ret = "i";
   } else if (cull_attr == JB_merge_stderr) {
      ret = "j";
   } else if (cull_attr == JB_jobshare) {
      ret = "js";
   } else if (cull_attr == JB_request_set_list) {
      ret = nullptr;
   } else if (cull_attr == JB_mail_options) {
      ret = "m";
   } else if (cull_attr == JB_notify) {
      ret = "notify";
   } else if (cull_attr == JB_mail_list) {
      ret = "M";
   } else if (cull_attr == JB_job_name) {
      // This is a special case for JB_job_name parameter.
      // A) null
      //    qalter ... <jid>         => qalter with job id
      // B) <string>
      //    qalter -N <string> <jid> => qalter with job id using -N option to change name
      // C) :<job_name>:
      //    qalter ... <job_name>    => qalter with job name instead of job id
      // D) :<job_name>:<string2>
      //    qalter -N <string2> <job_name> => qalter with job name instead of
      //                                      job id using -N option to change name
      #define JOB_NAME_DEL ':'
      if (const char *job_name = lGetString(job, JB_job_name); job_name != nullptr) {
         if (job_name[0] == JOB_NAME_DEL) {
            if (const char *help_str = strchr(&(job_name[1]), JOB_NAME_DEL); help_str != nullptr && help_str[1] != '\0') {
               ret = "N"; // case D
            }
         } else {
            ret = "N"; // case B
         }
      }
   } else if (cull_attr == JB_stdout_path_list) {
      ret = "o";
   } else if (cull_attr == JB_project) {
      ret = "P";
   } else if (cull_attr == JB_priority) {
      ret = "p";
   } else if (cull_attr == JB_pe) {
      ret = "pe_name";
   } else if (cull_attr == JB_pe_range) {
      ret = "pe_min";
   } else if (cull_attr == JB_reserve) {
      ret = "R";
   } else if (cull_attr == JB_restart) {
      ret = "r";
   } else if (cull_attr == JB_shell_list) {
      ret = "S";
   } else if (cull_attr == JB_ja_structure) {
      ret = "t";
   } else if (cull_attr == JB_env_list) {
      ret = "v"; /* v will be returned even if V was specified */
   } else if (cull_attr == JB_verify_suitable_queues) {
      ret = "w";
   } else if (cull_attr == JB_script_file) {
      ret = "CMDNAME";
   } else if (cull_attr == JB_job_args) {
      // CS-3304: the job arguments are named like the JSV parameter CMDARGS, as the script is CMDNAME
      ret = "CMDARGS";
   } else if (cull_attr == JB_ja_task_concurrency) {
      // CS-3304: qalter -tc
      ret = "tc";
   }
   DRETURN(ret);
}

/**
 * Check if a modification request is rejected by the JSV script.
 *
 * @param answer_list The answer list to append the error message to.
 * @param job The job to check.
 * @return true if the modification request is rejected, false otherwise.
 */
bool
jsv_is_modify_rejected(lList **answer_list, const lListElem *job) {
   DENTER(TOP_LAYER);
   bool ret = false;

   if (job != nullptr) {
      const char *jsv_allowed_mod = mconf_get_jsv_allowed_mod();
      const char *jsv_url = mconf_get_jsv_url();

      if (jsv_url && strcasecmp(jsv_url, "none") != 0) {

         // Check now if there are allowed modifications.
         if (jsv_allowed_mod && strcmp(jsv_allowed_mod, "none") != 0) {
            lList *allowed_switches = nullptr;
            lList *got_switches = nullptr;

            // Transform CULL fields into a list of corresponding qalter switch names
            // or switch combinations as accepted in JSV scripts. There are some exceptions that are handled
            // in the following code.
            const lDescr *descr = lGetElemDescr(job);
            str_list_parse_from_string(&allowed_switches, jsv_allowed_mod, ",");
            for (const lDescr *pointer = descr; pointer->nm != NoName; pointer++) {
               if (const char *switch_name = jsv_cull_attr2switch_name(pointer->nm, job); switch_name != nullptr) {
                  lAddElemStr(&got_switches, ST_name, switch_name, ST_Type);
               }
            }

            // resource list specific switches
            const lList *list = job_get_resource_list(job, JRS_SCOPE_GLOBAL, true);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "global_l_hard", ST_Type);
            }
            list = job_get_resource_list(job, JRS_SCOPE_GLOBAL, false);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "global_l_soft", ST_Type);
            }
            list = job_get_resource_list(job, JRS_SCOPE_MASTER, true);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "master_l_hard", ST_Type);
            }
            list = job_get_resource_list(job, JRS_SCOPE_SLAVE, true);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "slave_l_hard", ST_Type);
            }

            // queue list specific switches
            list = job_get_queue_list(job, JRS_SCOPE_GLOBAL, true);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "global_q_hard", ST_Type);
            }
            list = job_get_queue_list(job, JRS_SCOPE_GLOBAL, false);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "global_q_soft", ST_Type);
            }
            list = job_get_queue_list(job, JRS_SCOPE_MASTER, true);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "master_q_hard", ST_Type);
            }
            list = job_get_queue_list(job, JRS_SCOPE_SLAVE, true);
            if (list != nullptr) {
               lAddElemStr(&got_switches, ST_name, "slave_q_hard", ST_Type);
            }

            // Even if not specified on commandline. The information of the  -w switch is always passed
            // to qalter. We must allow it even if it was not specified.
            const lListElem *allowed = lGetElemStr(allowed_switches, ST_name, "w");
            if (allowed == nullptr) {
               lAddElemStr(&allowed_switches, ST_name, "w", ST_Type);
            }

            // Allow -t switch automatically if -h is used. The corresponding information of -t in the CULL data structure
            // is used to send the information of -h.
            allowed = lGetElemStr(allowed_switches, ST_name, "h");
            if (allowed != nullptr) {
               allowed = lGetElemStr(allowed_switches, ST_name, "t");

               if (allowed == nullptr) {
                  lAddElemStr(&allowed_switches, ST_name, "t", ST_Type);
               }
            }

            // Remove the allowed switches from the list of switches which were applied to the job we got.
            for_each_ep(allowed, allowed_switches) {
               const char *name = lGetString(allowed, ST_name);
               const void *iterator = nullptr;
               lListElem *got;

               lListElem *got_next = lGetElemStrFirstRW(got_switches, ST_name, name, &iterator);
               while ((got = got_next) != nullptr) {
                  got_next = lGetElemStrNextRW(got_switches, ST_name, name, &iterator);

                  lRemoveElem(got_switches, &got);
               }
            }

            // If there are no remaining switches then the request will not be rejected.
            if (lGetNumberOfElem(got_switches) == 0) {
               ret = false;
            } else {
               const lListElem *not_allowed;
               dstring switches = DSTRING_INIT;
               bool first = true;

               for_each_ep(not_allowed, got_switches) {
                  if (first) {
                     first = false;
                  } else {
                     sge_dstring_append_char(&switches, ',');
                  } 
                  sge_dstring_append(&switches, lGetString(not_allowed, ST_name));
               }
               ERROR(MSG_JSV_SWITCH_S, sge_dstring_get_string(&switches));
               answer_list_add(answer_list, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
               sge_dstring_free(&switches);
               ret = true;
            }

            if (allowed_switches) {
               lFreeList(&allowed_switches);
            }
            if (got_switches) {
               lFreeList(&got_switches);
            }
         } else {
            // JSV is active but no modification allowed
            ERROR(SFNMAX, MSG_JSV_ALLOWED);
            answer_list_add(answer_list, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            ret = true;
         }
      }
      sge_free(&jsv_allowed_mod);
      sge_free(&jsv_url);
   }
   DRETURN(ret);
}


