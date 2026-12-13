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
 * @brief Memory allocation wrappers and process exit handling
 */

#include <cstddef>

#include "uti/ocs_Alloc.h"

char *sge_malloc(size_t size);

void *sge_realloc(void *ptr, size_t size, int do_abort);

/**
 * @brief Release C memory and set the pointer to it to `nullptr` - the replacement for `free()`
 *
 * Takes the address of the pointer, `sge_free(&ptr)`, and accepts a `nullptr` pointer. Only the address of
 * a pointer compiles (CS-3348): `sge_free(ptr)` hits the deleted overload below. Before, the function took
 * a `void *`, so `sge_free(ptr)` compiled, read the first bytes of the memory block as a pointer and freed
 * that.
 *
 * @tparam T type of the memory block, may be `const` or `void`
 * @param cp address of the pointer to the memory block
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
template <typename T>
void
sge_free(T **cp) {
   if (cp != nullptr && *cp != nullptr) {
      ::free(const_cast<void *>(static_cast<const void *>(*cp)));
      *cp = nullptr;
   }
}

/**
 * @brief sge_free() of a pointer instead of its address does not compile (CS-3348)
 *
 * Chosen for every argument that is not the address of a pointer, `void *` included; the address of a
 * pointer selects the more specialised sge_free(T **).
 *
 * @tparam T type the argument points to
 * @param cp the wrong argument
 */
template <typename T>
void
sge_free(T *cp) = delete;

const char *sge_getenv(const char *env_str);

int sge_putenv(const char *var);

int sge_setenv(const char *name, const char *value);

void sge_unsetenv(const char *name);
