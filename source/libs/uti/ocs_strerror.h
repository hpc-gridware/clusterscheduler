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
 * @brief Thread-safe text of an error number, the replacement for strerror() (CS-3405)
 *
 * strerror() may keep its text in one static buffer that every thread shares (FreeBSD, macOS, glibc before 2.32
 * for an unknown error number), so a second thread can overwrite the text the first one is still printing.
 * ocs_strerror() is a drop-in replacement for strerror() in printf-style arguments.
 */

#include <cstddef>

/**
 * @brief Write the text of an error number into a buffer of the caller
 *
 * Wrapper for strerror_r(). Both signatures are handled: the GNU one (glibc) returns the text, which is either a
 * static string or @p buffer; the XSI one (FreeBSD, macOS) fills @p buffer and returns an error code. A number
 * without a text gives "Unknown error <errnum>" or the platform's own wording of it. errno is left unchanged.
 *
 * @param errnum the error number to describe, e.g. errno
 * @param buffer receives the text, it is truncated to @p size - 1 characters
 * @param size   size of @p buffer in bytes
 * @return the text, valid as long as @p buffer is; "" if @p buffer is nullptr or @p size is 0
 *
 * @note MT-NOTE: ocs_strerror_r() is MT safe
 */
const char *
ocs_strerror_r(int errnum, char *buffer, size_t size);

/**
 * @brief Return the text of an error number, the thread-safe replacement for strerror()
 *
 * The text is written into a buffer of the calling thread. The thread has OCS_STRERROR_SLOTS buffers that are
 * used in turn, so up to that many results can be used together, e.g. as arguments of one printf-style call.
 * errno is left unchanged.
 *
 * @param errnum the error number to describe, e.g. errno
 * @return the text; valid in the calling thread until it has called ocs_strerror() OCS_STRERROR_SLOTS more times
 *
 * @note MT-NOTE: ocs_strerror() is MT safe
 */
const char *
ocs_strerror(int errnum);

/** @brief Number of results of ocs_strerror() a thread can use at the same time */
constexpr size_t OCS_STRERROR_SLOTS = 4;
