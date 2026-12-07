#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2026 HPC-Gridware GmbH
#
#  Licensed under the Apache License, Version 2.0 (the "License");
#  you may not use this file except in compliance with the License.
#  You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
#  Unless required by applicable law or agreed to in writing, software
#  distributed under the License is distributed on an "AS IS" BASIS,
#  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#  See the License for the specific language governing permissions and
#  limitations under the License.
#
###########################################################################
#___INFO__MARK_END_NEW__

# test/code_checks: checks of the source code itself, run by ctest

# the C allocation functions only in the files of c_alloc_allowlist.txt (CS-3105)
add_test(NAME check_c_alloc_sites
         COMMAND ${CMAKE_COMMAND} "-DSCAN_ROOT=${PROJECT_SOURCE_DIR}" -DSCAN_DIRS=source,test
                 "-DALLOWLIST=${CMAKE_CURRENT_SOURCE_DIR}/c_alloc_allowlist.txt"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/check_c_alloc_sites.cmake")

# manual lock calls outside the guards of uti/ocs_ScopedLock.h, enforce mode: fails on every lock site outside
# the allowlist and without an OCS_RAW_LOCK marker, on a guard declared inside a MONITOR_WAIT_TIME() argument
# and on an unused allowlist entry (CS-3261)
add_test(NAME check_raw_locks
         COMMAND ${CMAKE_COMMAND} "-DSCAN_ROOT=${PROJECT_SOURCE_DIR}" -DSCAN_DIRS=source -DENFORCE=ON
                 "-DALLOWLIST=${CMAKE_CURRENT_SOURCE_DIR}/raw_lock_allowlist.txt"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/check_raw_locks.cmake")

# libc calls that are not thread safe (strtok, strerror, getpwnam, gethostbyname, rand, setenv, ...) only where
# unsafe_call_allowlist.txt allows them; fails on a new site and on an allowlist entry without a site (CS-3405)
add_test(NAME check_unsafe_calls
         COMMAND ${CMAKE_COMMAND} "-DSCAN_ROOT=${PROJECT_SOURCE_DIR}" -DSCAN_DIRS=source,test
                 "-DALLOWLIST=${CMAKE_CURRENT_SOURCE_DIR}/unsafe_call_allowlist.txt"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/check_unsafe_calls.cmake")
