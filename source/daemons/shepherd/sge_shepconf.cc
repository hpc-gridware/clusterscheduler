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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Reading the shepherd's own configuration: methods, signals and notification
 */
#include <cstring>
#include <csignal>
#include <string>

#include "uti/config_file.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_signal.h"
#include "uti/sge_string.h"

#include "signal_queue.h"
#include "sge_shepconf.h"
#include "err_trace.h"

/** @brief Is a user defined method configured under this name?
 *
 * True only when the configured value is an absolute path; a value that is a
 * signal name belongs to shepconf_has_userdef_signal() instead, and the two
 * are how the same configuration entry can mean either.
 *
 * @param method_name "starter_method", "suspend_method", "resume_method" or
 *        "terminate_method"
 * @param[out] method receives the absolute filename of the method, replacing its content; left as it is when no
 *             method is configured
 * @return 1 when a method is configured, 0 otherwise
 */
int shepconf_has_userdef_method(const char *method_name, std::string &method) {
   char *conf_val = search_nonone_conf_val(method_name);
   int ret = 0;

   if (config_is_absolute_script_path(conf_val)) {
      // config_is_absolute_script_path() is false for nullptr, conf_val is set here
      method = conf_val;
      ret = 1;
   }
   return ret;
}

/** @brief Is a signal name configured under this name?
 *
 * The counterpart of shepconf_has_userdef_method(): the same entry may hold
 * either a path to run or a signal to send.
 *
 * @param method_name "starter_method", "suspend_method", "resume_method" or
 *        "terminate_method"
 * @param[out] signal receives the signal id
 * @return true when a signal is configured
 */
int shepconf_has_userdef_signal(const char *method_name, int *signal) {
   char *conf_val = search_nonone_conf_val(method_name);
   int ret = 0;

   if (conf_val != nullptr && !config_is_absolute_script_path(conf_val)) {
      *signal = shepherd_sys_str2signal(conf_val);
      ret = 1;
   }
   return ret;
}

/** @brief Is the notification mechanism enabled, and with which signal?
 *
 * A job may ask to be warned before it is suspended or killed, so that it can
 * save its work.
 *
 * @param notify_name "notify_susp" or "notify_kill"
 * @param[out] signal receives the signal id, default or user defined
 * @return true when notification is enabled
 */
int shepconf_has_notify_signal(const char *notify_name, int *signal) {
   const char *notify_array[] = {
      "notify_susp", "notify_kill", nullptr
   };
   int signal_array[] = {
      SIGUSR1, SIGUSR2, 0
   };
   char *conf_type = nullptr;
   int conf_id;
   int ret = 0;

   /*
    * There are three possibilities:
    *    a) There is a user defined signal which should be used
    *    b) Default signal should be used
    *    c) Notification mechanism is disabled
    */
   std::string param_name;
   ocs::uti::sprintf_append(param_name, "%s%s", notify_name, "_type");
   conf_type = search_conf_val(param_name.c_str());
   conf_id = 1;   /* Default signal should be used */
   // strict (CS-3438): a broken type keeps the default signal, atol() made it 0, a user defined signal
   if (conf_type != nullptr && !ocs::uti::parse_number(conf_type, conf_id)) {
      shepherd_trace("%s_type \"%s\" is no number, the default signal is used", notify_name, conf_type);
      conf_id = 1;
   }

   if (conf_id == 0) {
      char *conf_signal = search_conf_val(notify_name);

      if (conf_signal != nullptr) {
         *signal = sge_sys_str2signal(conf_signal);
         ret = 1;
      }
   } else if (conf_id == 1) {
      int i;

      for (i = 0; notify_array[i] != nullptr; i++) {
         if (!strcmp(notify_array[i], notify_name)) {
            break;
         }
      }
      *signal = signal_array[i];
      ret = 1;
   } else {
      *signal = 0;
      ret = 0;
   }
   return ret;
}

/** @brief How long to wait between the warning and the real signal
 * @param[out] seconds receives the delay
 * @return true when a delay is configured
 */
int shepconf_has_to_notify_before_signal(int *seconds) {
   *seconds = get_conf_number<int>("notify");

   return (*seconds > 0);
}
