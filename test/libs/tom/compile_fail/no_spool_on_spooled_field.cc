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
 * @brief Must not compile (TRT): a field table that declares a field both spooled and never spooled
 *
 * NoSpool marks a volatile field that no spooling method writes (CS-3335); Spool, SpoolSublist and
 * SpoolProject say the opposite. make_descriptor() refuses the combination at compile time. The build
 * compiles this file as an expected failure, see expect_compile_failure.cmake; the error must match the
 * line below.
 *
 * expect: constant expression|NoSpool
 */

#include "tom/ocs_FieldTraits.h"

/** @brief The field numbers of a type made up for this test */
enum BAD_Field {
   BAD_value = 1   ///< a number declared spooled and never spooled
};

/** @brief A type whose only field is declared Spool and NoSpool */
struct BAD {
   /** @brief The fields: a number declared spooled and never spooled */
   static constexpr ocs::tom::FieldInfo fields[] = {
      {BAD_value, "BAD_value", ocs::tom::FieldType::Uint32, ocs::tom::Flag::Spool | ocs::tom::Flag::NoSpool},
   };

   /** @brief The descriptor: does not compile */
   static constexpr auto descriptor = ocs::tom::make_descriptor(fields);
};
