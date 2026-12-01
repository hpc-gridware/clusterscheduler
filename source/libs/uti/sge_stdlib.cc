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
 * @brief Memory allocation wrappers and process exit handling
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "uti/msg_utilib.h"
#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_TerminationManager.h"

/**
 * @brief Replacement for malloc()
 *
 * Allocates a memory block. Initilizes the block (0). Aborts in case
 * of error.
 *
 * @param size size in bytes
 *
 * @return pointer to memory block
 *
 * @note MT-NOTE: sge_malloc() is MT safe
 *
 * @deprecated Only for the files listed in `test/code_checks/c_alloc_allowlist.txt` (ctest
 *             check_c_alloc_sites), whose memory is exchanged with C code or not converted yet. New C++
 *             code uses RAII: owning C++ types such as std::string, std::vector or std::unique_ptr.
 *             Replacements in sge_stdlib.h: ocs::uti::create<T>() and ocs::uti::create_array<T>() for
 *             objects and arrays released with ocs::uti::destroy() / ocs::uti::destroy_array(),
 *             ocs::uti::c_alloc<T>() for a trivial struct that is still freed as C memory or handed to C code,
 *             and ocs::uti::c_ptr<T> to own the result.
 */
char *sge_malloc(size_t size) {
   DENTER_(BASIS_LAYER);

   if (!size) {
      DRETURN_(nullptr);
   }

   char *cp = (char *) malloc(size);
   if (!cp) {
      CRITICAL(SFNMAX, MSG_MEMORY_MALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
   }

   DRETURN_(cp);
}

/**
 * @brief Allocate zeroed memory for `n` elements of `size` bytes, abort on failure
 *
 * The untyped part of c_alloc(): checks `n * size` for overflow, calls `calloc()` and aborts the
 * process like sge_malloc() when there is no memory. The block is released with sge_free() or `free()`.
 *
 * @param n number of elements
 * @param size size of one element in bytes
 * @return pointer to the zeroed block, `nullptr` if `n` or `size` is 0
 *
 * @note MT-NOTE: ocs::uti::c_calloc() is MT safe
 */
void *ocs::uti::c_calloc(const size_t n, const size_t size) {
   if (n == 0 || size == 0) {
      return nullptr;
   }
   if (n > SIZE_MAX / size) {
      CRITICAL(SFNMAX, MSG_MEMORY_MALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
      return nullptr; // trigger_abort() is not [[noreturn]], never go on to calloc() with an overflowed size
   }
   void *p = calloc(n, size);
   if (p == nullptr) {
      CRITICAL(SFNMAX, MSG_MEMORY_MALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
   }
   return p;
}

/**
 * @brief Replacement for realloc
 *
 * Reallocates a memory block. Aborts in case of an error.
 *
 * @param ptr pointer to a memory block
 * @param size new size
 * @param do_abort do abort when realloc fails?
 *
 * @return pointer to the (new) memory block
 *
 * @note MT-NOTE: sge_realloc() is MT safe
 *
 * @deprecated Only for the files listed in `test/code_checks/c_alloc_allowlist.txt` (ctest
 *             check_c_alloc_sites), whose memory is exchanged with C code or not converted yet. New C++
 *             code uses RAII: owning C++ types such as std::string, std::vector or std::unique_ptr.
 *             Replacements: std::vector<T>::resize() or std::string for a buffer that grows, and
 *             ocs::uti::c_ptr<T> (sge_stdlib.h) for a C block whose owner must release it with `free()`.
 */
void *sge_realloc(void *ptr, size_t size, int do_abort) {
   DENTER_(BASIS_LAYER);

   /* if new size is 0, just free the currently allocated memory */
   if (size == 0) {
      sge_free(&ptr);
      DRETURN_(nullptr);
   }

   void *cp = realloc(ptr, size);
   if (cp == nullptr) {
      CRITICAL(SFNMAX, MSG_MEMORY_REALLOCFAILED);
      if (do_abort) {
         ocs::TerminationManager::trigger_abort();
      } else {
         sge_free(&ptr);
      }
   }

   DRETURN_(cp);
}

/**
 * @brief Replacement for free
 *
 * Replacement for free function. Accepts nullptr pointers.
 *
 * @param cp pointer to a pointer of a memory block
 *
 * @note MT-NOTE: sge_free() is MT safe
 *
 * @deprecated Only for the files listed in `test/code_checks/c_alloc_allowlist.txt` (ctest
 *             check_c_alloc_sites), whose memory is exchanged with C code or not converted yet. New C++
 *             code uses RAII: owning C++ types such as std::string, std::vector or std::unique_ptr.
 *             Replacements in sge_stdlib.h: ocs::uti::destroy() / ocs::uti::destroy_array() for memory from
 *             ocs::uti::create<T>() / ocs::uti::create_array<T>(), and ocs::uti::c_ptr<T>, which releases C
 *             memory (from c_alloc(), `malloc()` or `strdup()`) on every path out of its scope.
 */
void sge_free(void *cp) {
   char **mem = (char **) cp;

   if (mem != nullptr && *mem != nullptr) {
      free(*mem);
      *mem = nullptr;
   }
}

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



