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

/** @file
 * @brief Localisable message catalogue of the sge_share_mon procedure (CS-3515)
 */

#include <cinttypes>

// clang-format off

#define MSG_SHAREMON_NOSHARETREE         _MESSAGE(16000, _("No share tree"))
#define MSG_SHAREMON_STRINGFORMAT_S      _MESSAGE(16001, _("invalid string format " SFQ))
#define MSG_SHAREMON_TOOLONG_SI          _MESSAGE(16002, _("the argument of " SFN " is longer than %d characters"))

// clang-format on
