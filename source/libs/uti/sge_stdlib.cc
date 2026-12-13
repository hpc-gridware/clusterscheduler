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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Wrappers for reading and changing the environment
 */

#include <cstdlib>
#include <cstring>

#include "uti/sge_dstring.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"

/**
 * @brief Get an environment variable
 *
 * The function searches the environment list for a
 * string that matches the string pointed to by 'env_str'.
 *
 * @param env_str name of env. varibale
 *
 * @return value
 *
 * @note MT-NOTE: sge_getenv() is MT safe
 *
 * @see #sge_putenv, #sge_setenv
 */
const char *sge_getenv(const char *env_str) {
   DENTER_(BASIS_LAYER);
   const char *cp = (char *) getenv(env_str);
   DRETURN_(cp);
}

/**
 * @brief Put an environment variable to environment
 *
 * Duplicates the given environment variable and calls the system call
 * putenv.
 *
 * @param var variable to set, in the form `name=value`
 *
 * @return 1 on success, else 0
 *
 * @note MT-NOTE: sge_putenv() is MT safe
 *
 * @see #sge_setenv, #sge_getenv
 */
int sge_putenv(const char *var) {
   char *duplicate;

   if (var == nullptr) {
      return 0;
   }

   // C memory on purpose: putenv() makes the copy part of the environment, it is never released
   duplicate = strdup(var);

   if (duplicate == nullptr) {
      return 0;
   }

   if (putenv(duplicate) != 0) {
      return 0;
   }

   return 1;
}

/**
 * @brief Change or add an environment variable
 *
 * Change or add an environment variable
 *
 * @param name variable name
 * @param value new value
 *
 * @return error state 1 - success 0 - error
 *
 * @note MT-NOTE: sge_setenv() is MT safe
 *
 * @see #sge_putenv, #sge_getenv, `addenv()`
 */
int sge_setenv(const char *name, const char *value) {
   int ret = 0;

   if (name != nullptr && value != nullptr) {
      dstring variable = DSTRING_INIT;

      sge_dstring_sprintf(&variable, "%s=%s", name, value);
      ret = sge_putenv(sge_dstring_get_string(&variable));
      sge_dstring_free(&variable);
   }
   return ret;
}


/**
 * @brief Unset environment variable
 *
 * Wrapper around unsetenv().
 *
 * @param varName name of environment variable
 *
 * @note MT-NOTE: sge_unsetenv() is not MT safe
 */
void sge_unsetenv(const char *varName) {
   unsetenv(varName);
}



