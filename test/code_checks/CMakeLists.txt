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

# test/code_checks: checks of the source code itself (CS-3420). Each check is a POSIX sh and awk script, run by
# run_code_check.sh; its rules are in the header of check_<check>.awk. The checks are ctest tests (always) and, with
# WITH_CODE_CHECKS (default ON), a step of every build: the target code_checks reruns a check only when a scanned
# source, its allowlist or a script changed.

# where the scripts are, also for the code checks of gcs-extensions
set(OCS_CODE_CHECKS_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "directory of the code check scripts")
set(OCS_CODE_CHECK_SCRIPTS
    "${CMAKE_CURRENT_SOURCE_DIR}/run_code_check.sh"
    "${CMAKE_CURRENT_SOURCE_DIR}/code_check_lib.awk"
    "${CMAKE_CURRENT_SOURCE_DIR}/check_c_alloc_sites.awk"
    "${CMAKE_CURRENT_SOURCE_DIR}/check_raw_locks.awk"
    "${CMAKE_CURRENT_SOURCE_DIR}/check_unsafe_calls.awk"
    "${CMAKE_CURRENT_SOURCE_DIR}/check_log_buffer.awk"
    CACHE INTERNAL "the code check scripts")

# ocs_code_check(<name> <check> <scan_root> <scan_dirs> <allowlist> [--enforce])
#
# Registers the ctest <name> that runs the code check <check> (c_alloc_sites, raw_locks, unsafe_calls or log_buffer)
# on the directories <scan_dirs> (separated by ',') of <scan_root> with <allowlist>. With WITH_CODE_CHECKS the check
# is also run by the build: a custom command with a stamp file that depends on the scanned C/C++ files, the
# allowlist and the scripts, attached to the target code_checks of the calling directory. Its output file is
# appended to the list OCS_CODE_CHECK_STAMPS of the caller.
function(ocs_code_check name check scan_root scan_dirs allowlist)
   set(run sh "${OCS_CODE_CHECKS_DIR}/run_code_check.sh" ${check} ${ARGN} "${scan_root}" "${scan_dirs}" "${allowlist}")
   add_test(NAME ${name} COMMAND ${run})
   if (NOT WITH_CODE_CHECKS)
      return()
   endif ()
   # every scanned file is a dependency; CONFIGURE_DEPENDS notices a file that is added or removed
   set(globs "")
   string(REPLACE "," ";" dirs "${scan_dirs}")
   foreach (dir IN LISTS dirs)
      foreach (ext c cc cpp h hh hpp)
         list(APPEND globs "${scan_root}/${dir}/*.${ext}")
      endforeach ()
   endforeach ()
   file(GLOB_RECURSE scanned CONFIGURE_DEPENDS ${globs})
   set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${name}.stamp")
   add_custom_command(OUTPUT "${stamp}"
                      COMMAND ${run}
                      COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
                      DEPENDS ${scanned} "${allowlist}" ${OCS_CODE_CHECK_SCRIPTS}
                      COMMENT "Code check ${name}"
                      VERBATIM)
   set(OCS_CODE_CHECK_STAMPS ${OCS_CODE_CHECK_STAMPS} "${stamp}" PARENT_SCOPE)
endfunction()

set(OCS_CODE_CHECK_STAMPS "")

# the C allocation functions only in the files of c_alloc_allowlist.txt (CS-3105)
ocs_code_check(check_c_alloc_sites c_alloc_sites "${PROJECT_SOURCE_DIR}" source,test
               "${CMAKE_CURRENT_SOURCE_DIR}/c_alloc_allowlist.txt")

# manual lock calls outside the guards of uti/ocs_ScopedLock.h, enforce mode: fails on every lock site outside
# the allowlist and without an OCS_RAW_LOCK marker, on a guard declared inside a MONITOR_WAIT_TIME() argument
# and on an unused allowlist entry (CS-3261)
ocs_code_check(check_raw_locks raw_locks "${PROJECT_SOURCE_DIR}" source
               "${CMAKE_CURRENT_SOURCE_DIR}/raw_lock_allowlist.txt" --enforce)

# libc calls that are not thread safe (strtok, strerror, getpwnam, gethostbyname, rand, setenv, ...) only where
# unsafe_call_allowlist.txt allows them; fails on a new site and on an allowlist entry without a site (CS-3405)
ocs_code_check(check_unsafe_calls unsafe_calls "${PROJECT_SOURCE_DIR}" source,test
               "${CMAKE_CURRENT_SOURCE_DIR}/unsafe_call_allowlist.txt")

# the thread local log buffer of the log macros (component_get_log_buffer(), until CS-609 public as SGE_EVENT) only
# in the files of log_buffer_allowlist.txt, each exactly as often as listed: the log macros and the paired log and
# answer macros (CS-609)
ocs_code_check(check_log_buffer log_buffer "${PROJECT_SOURCE_DIR}" source,test
               "${CMAKE_CURRENT_SOURCE_DIR}/log_buffer_allowlist.txt")

# one target for the build, in ALL; the code checks of gcs-extensions are added to it as a dependency
if (WITH_CODE_CHECKS)
   add_custom_target(code_checks ALL DEPENDS ${OCS_CODE_CHECK_STAMPS})
endif ()

# the checks themselves, on their fixtures (fixtures/<check>)
foreach (check c_alloc_sites raw_locks unsafe_calls log_buffer)
   add_test(NAME check_${check}_fixture
            COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/run_fixtures.sh" ${check})
endforeach ()

# the module tests with the label needs_cell are exactly those of the testsuite check module_test_cluster, which
# runs them after an installation (CS-3493); skipped when the testsuite is not checked out next to the sources
set(OCS_TESTSUITE_DIR "${PROJECT_SOURCE_DIR}/../testsuite" CACHE PATH "the testsuite repository, for check_needs_cell")
add_test(NAME check_needs_cell
         COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_needs_cell.sh" "${CMAKE_CTEST_COMMAND}" "${CMAKE_BINARY_DIR}"
                 "${OCS_TESTSUITE_DIR}/src/checktree/module_tests/module_test_cluster/check.exp")
set_tests_properties(check_needs_cell PROPERTIES SKIP_RETURN_CODE 77)
