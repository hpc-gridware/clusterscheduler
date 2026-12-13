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
 * @brief The untyped cores of the C allocation functions of ocs_Alloc.h: overflow check, allocation and the
 *        abort when there is no memory (CS-3531)
 *
 * No DENTER_/DRETURN_ here: the functions sit on the pack and commlib paths, and c_malloc() is also called
 * between `fork()` and `exec()`.
 */

#include <cstdint>
#include <cstdlib>

#include "uti/msg_utilib.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/sge_log.h"

/**
 * @brief Allocate zeroed memory for `n` elements of `size` bytes, abort on failure
 *
 * The untyped part of c_alloc(): checks `n * size` for overflow, calls `calloc()` and aborts the
 * process when there is no memory. The block is released with c_free() or `free()`.
 *
 * @param n number of elements
 * @param size size of one element in bytes
 * @return pointer to the zeroed block, `nullptr` if `n` or `size` is 0 or after an abort that returned
 *
 * @note MT-NOTE: ocs::uti::c_calloc() is MT safe
 */
void *
ocs::uti::c_calloc(const size_t n, const size_t size) {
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
 * @brief Allocate uninitialised memory for `n` elements of `size` bytes, abort on failure
 *
 * The untyped part of c_alloc_uninit(): checks `n * size` for overflow (a multiplication with overflow
 * flag, no division), calls `malloc()` and aborts the process when there is no memory. The block is
 * released with c_free() or `free()`.
 *
 * @param n number of elements
 * @param size size of one element in bytes
 * @return pointer to the uninitialised block, `nullptr` if `n` or `size` is 0 or after an abort that returned
 *
 * @note MT-NOTE: ocs::uti::c_malloc() is MT safe
 */
void *
ocs::uti::c_malloc(const size_t n, const size_t size) {
   size_t bytes;
   if (__builtin_mul_overflow(n, size, &bytes)) {
      CRITICAL(SFNMAX, MSG_MEMORY_MALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
      return nullptr; // trigger_abort() is not [[noreturn]], never go on to malloc() with an overflowed size
   }
   if (bytes == 0) {
      return nullptr;
   }
   void *p = malloc(bytes);
   if (p == nullptr) {
      CRITICAL(SFNMAX, MSG_MEMORY_MALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
   }
   return p;
}

/**
 * @brief Resize a block to `n` elements of `size` bytes, abort on failure
 *
 * The untyped part of c_realloc(): a size of 0 releases the block; otherwise `n * size` is checked for
 * overflow and the block is resized with `realloc()`. When there is no memory the process is aborted.
 *
 * @param p the block, or `nullptr` to allocate a new one
 * @param n number of elements
 * @param size size of one element in bytes
 * @return pointer to the resized block, `nullptr` if `n` or `size` is 0 (the block is released then) or
 *         after an abort that returned
 *
 * @note MT-NOTE: ocs::uti::c_realloc_bytes() is MT safe
 */
void *
ocs::uti::c_realloc_bytes(void *p, const size_t n, const size_t size) {
   size_t bytes;
   if (__builtin_mul_overflow(n, size, &bytes)) {
      CRITICAL(SFNMAX, MSG_MEMORY_REALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
      return nullptr; // trigger_abort() is not [[noreturn]], never go on to realloc() with an overflowed size
   }
   if (bytes == 0) {
      free(p);
      return nullptr;
   }
   void *np = realloc(p, bytes);
   if (np == nullptr) {
      CRITICAL(SFNMAX, MSG_MEMORY_REALLOCFAILED);
      ocs::TerminationManager::trigger_abort();
   }
   return np;
}
