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

# check_raw_locks.cmake -- manual lock calls outside the guards (CS-3261)
#
#   cmake -DSCAN_ROOT=<repo> -DSCAN_DIRS=source -DALLOWLIST=<file> [-DENFORCE=ON] -P check_raw_locks.cmake
#
# Counts the places that take a lock by hand instead of through a scoped guard of uti/ocs_ScopedLock.h:
# sge_mutex_lock(), pthread_mutex_lock()/trylock(), SGE_LOCK()/SGE_TRY_LOCK(), sge_lock()/sge_try_lock(),
# cl_raw_list_lock(), pthread_rwlock_*lock(), sge_sl_lock(), bdb_lock_info() and the JAPI_LOCK_*() and
# LANGUAGE_LOCK() macros. Files and directories of the allowlist (the lock primitives themselves) and lines
# carrying the marker "OCS_RAW_LOCK: <reason>" are not counted.
#
# Report mode (default): prints the count per directory and never fails on it. Enforce mode (-DENFORCE=ON, as
# the ctest runs it since the conversion of CS-3261 was completed): every counted site fails the check.
#
# Known limits: code in "#if 0" blocks is counted, a call whose name and "(" are on different lines is not, raw
# string literals R"(...)" are not recognised, and a file whose only lock call sits in a macro definition counts
# as an allowlist entry without a lock site.
#
# In both modes the check fails on a guard declared inside a MONITOR_WAIT_TIME() argument: the macro runs
# its argument inside an if/else block, the guard dies at once and the region runs unlocked. A guard takes
# the monitor as constructor argument instead.

cmake_minimum_required(VERSION 3.13)

foreach (var SCAN_ROOT SCAN_DIRS ALLOWLIST)
   if (NOT DEFINED ${var})
      message(FATAL_ERROR "check_raw_locks: ${var} is not set")
   endif ()
endforeach ()
if (NOT DEFINED ENFORCE)
   set(ENFORCE OFF)
endif ()

string(REPLACE "," ";" SCAN_DIRS "${SCAN_DIRS}")

set(allowed_files "")
set(allowed_dirs "")
file(STRINGS "${ALLOWLIST}" allow_lines)
foreach (line IN LISTS allow_lines)
   string(REGEX REPLACE "#.*$" "" line "${line}")
   string(STRIP "${line}" line)
   if (line STREQUAL "")
      continue()
   endif ()
   if (line MATCHES "/$")
      list(APPEND allowed_dirs "${line}")
   else ()
      list(APPEND allowed_files "${line}")
   endif ()
endforeach ()

set(names "sge_mutex_lock|pthread_mutex_lock|pthread_mutex_trylock|SGE_LOCK|SGE_TRY_LOCK|sge_lock|sge_try_lock")
string(APPEND names "|cl_raw_list_lock|pthread_rwlock_rdlock|pthread_rwlock_wrlock|pthread_rwlock_tryrdlock")
string(APPEND names "|pthread_rwlock_trywrlock|sge_sl_lock|for_each_sl_locked|bdb_lock_info|LANGUAGE_LOCK")
string(APPEND names "|JAPI_LOCK_[A-Z_]+")
# a call, also qualified with the global namespace (::pthread_mutex_lock), but not a member or a namespace member
set(call_re "(^|[^A-Za-z0-9_.>:]|(^|[^A-Za-z0-9_:])::)(${names})[ \t]*\\(")
# a declaration as argument of MONITOR_WAIT_TIME(): a guard type, also qualified and with template arguments, or
# auto; the variable name may follow on the next line
set(guard_types "Scoped[A-Za-z]*|RawListLock|lock_guard|unique_lock|scoped_lock|shared_lock")
set(decl_re "(const[ \t]+)?(auto|([A-Za-z_][A-Za-z0-9_]*::)*(${guard_types})(<[^>]*>)?)([ \t&]|$)")
set(monitor_re "MONITOR_WAIT_TIME[ \t]*\\([ \t]*${decl_re}")
set(monitor_open_re "MONITOR_WAIT_TIME[ \t]*\\([ \t]*$")

set(total 0)
set(nmarked 0)
set(nmonitor 0)
set(dirs "")
set(used_entries "")

foreach (dir IN LISTS SCAN_DIRS)
   file(GLOB_RECURSE files RELATIVE "${SCAN_ROOT}"
        "${SCAN_ROOT}/${dir}/*.c" "${SCAN_ROOT}/${dir}/*.cc" "${SCAN_ROOT}/${dir}/*.cpp"
        "${SCAN_ROOT}/${dir}/*.h" "${SCAN_ROOT}/${dir}/*.hh" "${SCAN_ROOT}/${dir}/*.hpp")
   list(SORT files)
   foreach (f IN LISTS files)
      set(covered "")
      list(FIND allowed_files "${f}" idx)
      if (NOT idx EQUAL -1)
         set(covered "${f}")
      else ()
         foreach (d IN LISTS allowed_dirs)
            string(LENGTH "${d}" dlen)
            string(SUBSTRING "${f}" 0 ${dlen} fprefix)
            if (fprefix STREQUAL d)
               set(covered "${d}")
               break()
            endif ()
         endforeach ()
      endif ()

      file(READ "${SCAN_ROOT}/${f}" content)
      # cheap pre-filter: most files contain no candidate at all
      if (NOT content MATCHES "(${names})[ \t]*\\(" AND NOT content MATCHES "MONITOR_WAIT_TIME")
         continue()
      endif ()

      # the content as a CMake list of lines, see check_c_alloc_sites.cmake for the masking
      string(REPLACE "\\\\" "@BB@" content "${content}")
      string(REPLACE "\\\"" "@Q@" content "${content}")
      string(REPLACE "'\"'" "@CQ@" content "${content}")
      string(REPLACE "\\" "@BS@" content "${content}")
      string(REPLACE ";" "@SC@" content "${content}")
      string(REPLACE "[" "@LB@" content "${content}")
      string(REPLACE "]" "@RB@" content "${content}")
      string(REPLACE "\n" ";" lines "${content}")

      # directory the count is booked on: the first three components of the file's directory (source/libs/uti)
      get_filename_component(fdir "${f}" DIRECTORY)
      string(REGEX MATCH "^[^/]+/[^/]+/[^/]+" fdir3 "${fdir}")
      if (NOT fdir3 STREQUAL "")
         set(fdir "${fdir3}")
      endif ()
      string(MAKE_C_IDENTIFIER "${fdir}" fkey)

      set(lineno 0)
      set(in_macro FALSE)
      set(in_comment FALSE)
      set(monitor_open FALSE)
      foreach (line IN LISTS lines)
         math(EXPR lineno "${lineno} + 1")
         # a macro definition and its continuation lines are skipped (the uses of the macro are counted); a
         # "#define" counts only outside a block comment, and the comment state is tracked on skipped lines too
         set(skip ${in_macro})
         if (NOT in_comment AND line MATCHES "^[ \t]*#[ \t]*define[ \t]")
            set(skip TRUE)
            set(in_macro TRUE)
         endif ()
         if (in_macro AND NOT line MATCHES "@BS@[ \t\r]*$")
            set(in_macro FALSE)
         endif ()

         # one scan from left to right splits the line into code and comment text: string and character
         # literals are blanked in the code, so that comment markers inside them do not count, and comment
         # markers inside comments do not open literals (escaped quotes are masked above)
         set(code "")
         set(comment "")
         set(rest "${line}")
         while (NOT rest STREQUAL "")
            if (in_comment)
               string(FIND "${rest}" "*/" pos)
               if (pos EQUAL -1)
                  string(APPEND comment " ${rest}")
                  set(rest "")
               else ()
                  string(SUBSTRING "${rest}" 0 ${pos} part)
                  string(APPEND comment " ${part}")
                  math(EXPR pos "${pos} + 2")
                  string(SUBSTRING "${rest}" ${pos} -1 rest)
                  string(APPEND code " ")
                  set(in_comment FALSE)
               endif ()
               continue()
            endif ()
            # "+" and not "*": CMake before 4 rejects a regex that matches the empty string
            string(REGEX MATCH "^[^\"'/]+" part "${rest}")
            if (NOT part STREQUAL "")
               string(APPEND code "${part}")
               string(LENGTH "${part}" pos)
               string(SUBSTRING "${rest}" ${pos} -1 rest)
            endif ()
            if (rest MATCHES "^//")
               string(APPEND comment " ${rest}")
               set(rest "")
            elseif (rest MATCHES "^/\\*")
               string(SUBSTRING "${rest}" 2 -1 rest)
               set(in_comment TRUE)
            elseif (rest MATCHES "^(\"[^\"]*\"|'[^']*')")
               string(LENGTH "${CMAKE_MATCH_1}" pos)
               string(SUBSTRING "${rest}" ${pos} -1 rest)
               string(APPEND code "\"\"")
            elseif (rest MATCHES "^[\"']")
               # an unterminated literal: the rest of the line belongs to it
               string(APPEND code "\"\"")
               set(rest "")
            elseif (NOT rest STREQUAL "")
               # a "/" that opens no comment
               string(APPEND code "/")
               string(SUBSTRING "${rest}" 1 -1 rest)
            endif ()
         endwhile ()
         if (skip)
            continue()
         endif ()
         set(marked FALSE)
         if (comment MATCHES "OCS_RAW_LOCK:")
            set(marked TRUE)
         endif ()

         if (code MATCHES "${monitor_re}" OR (monitor_open AND code MATCHES "^[ \t]*${decl_re}"))
            math(EXPR nmonitor "${nmonitor} + 1")
            message("   ${f}:${lineno}: guard declared inside MONITOR_WAIT_TIME(), the region runs unlocked")
         endif ()
         # an open MONITOR_WAIT_TIME( stays open over blank and comment-only lines
         if (code MATCHES "[^ \t\r]")
            set(monitor_open FALSE)
         endif ()
         if (code MATCHES "${monitor_open_re}")
            set(monitor_open TRUE)
         endif ()
         if (NOT code MATCHES "${call_re}")
            continue()
         endif ()
         if (NOT covered STREQUAL "")
            list(APPEND used_entries "${covered}")
            continue()
         endif ()
         if (marked)
            math(EXPR nmarked "${nmarked} + 1")
            continue()
         endif ()
         math(EXPR total "${total} + 1")
         if (NOT DEFINED count_${fkey})
            set(count_${fkey} 0)
            list(APPEND dirs "${fdir}")
         endif ()
         math(EXPR count_${fkey} "${count_${fkey}} + 1")
         if (ENFORCE)
            string(STRIP "${line}" shown)
            string(REPLACE "@BB@" "\\\\" shown "${shown}")
            string(REPLACE "@Q@" "\\\"" shown "${shown}")
            string(REPLACE "@CQ@" "'\"'" shown "${shown}")
            string(REPLACE "@BS@" "\\" shown "${shown}")
            string(REPLACE "@SC@" ";" shown "${shown}")
            string(REPLACE "@LB@" "[" shown "${shown}")
            string(REPLACE "@RB@" "]" shown "${shown}")
            message("   ${f}:${lineno}: ${shown}")
         endif ()
      endforeach ()
   endforeach ()
endforeach ()

list(SORT dirs)
if (total GREATER 0)
   message("manual lock sites outside the guards, per directory:")
   foreach (d IN LISTS dirs)
      string(MAKE_C_IDENTIFIER "${d}" dkey)
      message("   ${count_${dkey}}\t${d}")
   endforeach ()
endif ()
message("check_raw_locks: ${total} manual lock sites, ${nmarked} marked OCS_RAW_LOCK")

set(failed FALSE)
foreach (entry IN LISTS allowed_files allowed_dirs)
   list(FIND used_entries "${entry}" idx)
   if (idx EQUAL -1)
      set(failed TRUE)
      message("allowlist entry without a lock site, remove it: ${entry}")
   endif ()
endforeach ()
if (nmonitor GREATER 0)
   set(failed TRUE)
   message("Pass the monitor to the guard instead: ocs::uti::ScopedLock guard(type, mode, monitor). See the "
           "Development Guide, chapter Locking (doc/markdown/manual/development-guide/07_locking.md).")
endif ()
if (ENFORCE AND total GREATER 0)
   set(failed TRUE)
   message("Use a guard of uti/ocs_ScopedLock.h, or mark the line with \"OCS_RAW_LOCK: <reason>\". See the "
           "Development Guide, chapter Locking (doc/markdown/manual/development-guide/07_locking.md).")
endif ()
if (failed)
   message(FATAL_ERROR "check_raw_locks failed")
endif ()
