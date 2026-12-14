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
 * @brief ocs::uti::or_null(), a printable text for a `%s` argument that may be a nullptr
 */

namespace ocs::uti {

   /** @brief A text for a printf `%s` that may get a nullptr
    *
    * A nullptr for `%s` is undefined behaviour; glibc and the FreeBSD libc print "(null)", other implementations
    * crash. Wrap every `%s` argument that can be a nullptr, e.g. in DPRINTF() or DPRINTF_LAYER().
    *
    * @param text the text, may be nullptr
    * @return @p text, or "(null)" for a nullptr
    */
   [[nodiscard]] constexpr const char *
   or_null(const char *const text) noexcept {
      return text != nullptr ? text : "(null)";
   }

} // namespace ocs::uti
