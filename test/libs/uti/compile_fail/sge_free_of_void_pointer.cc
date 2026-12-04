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
 * @brief Must not compile (CS-3348): sge_free() of a void pointer, even one that holds the address of a pointer
 *
 * The build compiles this file as an expected failure, see
 * test/libs/tom/expect_compile_failure.cmake; the error must match the line below.
 * expect: deleted function
 */

#include "uti/sge_stdlib.h"

/**
 * @brief The wrong use
 * @param address the address of a pointer to memory from malloc(), typed away
 */
void wrong_use(void *address) {
   sge_free(address);
}
