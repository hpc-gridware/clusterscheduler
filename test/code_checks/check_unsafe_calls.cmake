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

# Code check: libc calls that are not thread safe are used only where an allowlist permits them (CS-3405).
#
#   cmake -DSCAN_ROOT=<repo> -DSCAN_DIRS=source,test -DALLOWLIST=<file> -P check_unsafe_calls.cmake
#
# SCAN_DIRS is separated by ',' (or ';'): a ';' in an add_test() argument reaches the script escaped.
#
# The daemons are multi-threaded. The calls of the table below keep their result in a static buffer or work on
# global state (environment, locale, random seed, resolver), so a second thread can overwrite or break what the
# first one uses. Every call site is reported with the replacement to use instead.
#
# The allowlist names one entry per line: a path relative to SCAN_ROOT, the call, then '#' and the reason. The
# call '*' stands for every call of the table; a path ending in '/' covers the whole directory. An entry allows
# every site of its call in its file. The check fails
#   - for a site that no entry covers, and
#   - for an entry that covers no site any more (remove it, so the list shrinks with every conversion).
#
# A call is a name of the table followed by '(', also qualified as ::name( or std::name(. Not a call: a longer
# name (strtok_r, sge_strtok), a member call (.rand(, ->rand(), a name qualified with another namespace or class
# (ocs::uti::rand(), comments, string and character literals and the name a '#define' defines.
#
# Code in an '#if 0' block is skipped up to its '#else', '#elif' or '#endif'.
#
# Known gaps: a call whose name and '(' are on different lines is not seen, raw string literals R"(...)" are not
# recognised, a call directly after '>' without a blank (a>rand()) is taken for a member call, a parenthesised name
# ((strerror)(e)) and a name passed as a function pointer are not seen (setlocale() handed to
# sge_init_language_func() and called through setlocale_func in sge_language.cc), and neither are the calls behind
# an own wrapper or macro (SGE_READDIR()): the wrapper's file is on the allowlist instead, except for the
# environment wrappers sge_putenv(), sge_setenv() and sge_unsetenv(), which are in the table themselves. A
# declaration of a function with a banned name (int rand();) is reported like a call, and '#if (0)' is not taken
# for '#if 0'. An allowlist entry for a path outside SCAN_DIRS counts as an entry without a site.

cmake_minimum_required(VERSION 3.13)

foreach (var SCAN_ROOT SCAN_DIRS ALLOWLIST)
   if (NOT DEFINED ${var})
      message(FATAL_ERROR "check_unsafe_calls: ${var} is not set")
   endif ()
endforeach ()

string(REPLACE "," ";" SCAN_DIRS "${SCAN_DIRS}")

# --- the banned calls and what to use instead ---
set(r_time "the _r variant (localtime_r(), gmtime_r(), ctime_r(), asctime_r()) or std::chrono")
set(r_rand "a <random> engine owned by the thread, or rand_r() with a seed of its own")
set(r_env "only before the threads start or in a child after fork(), there add the file with that reason")
set(r_host "getaddrinfo()/getnameinfo(), sge_gethostbyname() or sge_gethostbyaddr()")
set(hint_strtok "ocs::uti::Tokenizer from uti/ocs_Tokenizer.h (CS-347)")
set(hint_strerror "ocs_strerror() from uti/ocs_strerror.h (the strerror() buffer is static on FreeBSD and macOS)")
set(hint_strsignal "sge_sig2str() or sge_sys_sig2str()")
set(hint_localtime "${r_time}")
set(hint_gmtime "${r_time}")
set(hint_ctime "${r_time}")
set(hint_asctime "${r_time}")
set(hint_getpwnam "getpwnam_r() or sge_getpwnam_r()")
set(hint_getpwuid "getpwuid_r() or ocs_getpwuid_r()")
set(hint_getpwent "getpwent_r(), or a single-threaded tool")
set(hint_getgrnam "getgrnam_r()")
set(hint_getgrgid "getgrgid_r() or ocs_getgrgid_r()")
set(hint_getgrent "getgrent_r(), or a single-threaded tool")
set(hint_gethostbyname "${r_host}")
set(hint_gethostbyname2 "${r_host}")
set(hint_gethostbyaddr "${r_host}")
set(hint_gethostent "getaddrinfo()")
set(hint_getservbyname "getservbyname_r() or getaddrinfo()")
set(hint_getservbyport "getservbyport_r() or getnameinfo()")
set(hint_getprotobyname "getprotobyname_r()")
set(hint_getprotobynumber "getprotobynumber_r()")
set(hint_getnetbyname "getnetbyname_r()")
set(hint_inet_ntoa "inet_ntop()")
set(hint_rand "${r_rand}")
set(hint_srand "${r_rand}")
set(hint_random "${r_rand}")
set(hint_srandom "${r_rand}")
set(hint_drand48 "${r_rand}")
set(hint_lrand48 "${r_rand}")
set(hint_mrand48 "${r_rand}")
set(hint_srand48 "${r_rand}")
set(hint_seed48 "${r_rand}")
set(hint_lcong48 "${r_rand}")
set(hint_getlogin "getlogin_r()")
set(hint_ptsname "ptsname_r()")
set(hint_ttyname "ttyname_r()")
set(hint_crypt "crypt_r()")
set(hint_tmpnam "mkstemp() or sge_tmpnam()")
set(hint_tempnam "mkstemp() or sge_tmpnam()")
set(hint_ecvt "snprintf()")
set(hint_fcvt "snprintf()")
set(hint_setenv "${r_env}")
set(hint_putenv "${r_env}")
set(hint_unsetenv "${r_env}")
set(hint_setlocale "${r_env}")
# the own wrappers of setenv(), putenv() and unsetenv() change the same global environment
set(hint_sge_putenv "${r_env}")
set(hint_sge_setenv "${r_env}")
set(hint_sge_unsetenv "${r_env}")
set(hint_readdir64 "a DIR stream of its own per thread, there add the file with that reason")
set(hint_readdir "a DIR stream of its own per thread, there add the file with that reason")

set(names "strtok|strerror|strsignal|localtime|gmtime|ctime|asctime|getpwnam|getpwuid|getpwent|getgrnam|getgrgid")
string(APPEND names "|getgrent|gethostbyname|gethostbyname2|gethostbyaddr|gethostent|getservbyname|getservbyport")
string(APPEND names "|getprotobyname|getprotobynumber|getnetbyname|inet_ntoa|rand|srand|random|srandom|drand48")
string(APPEND names "|lrand48|mrand48|srand48|seed48|lcong48|getlogin|ptsname|ttyname|crypt|tmpnam|tempnam|ecvt")
string(APPEND names "|fcvt|setenv|putenv|unsetenv|setlocale|readdir|readdir64|sge_putenv|sge_setenv|sge_unsetenv")
# a plain call (also after a single ':' as in 'c ? 0:rand()'), ::name(, std::name( or ::std::name(, but not a
# member call and not a name of another namespace or class
set(call_re "(^|[^A-Za-z0-9_.>:]|(^|[^:]):|(^|[^A-Za-z0-9_:])(::)?(std)?::)(${names})[ \t]*\\(")

# --- the allowlist: entries are "<path>|<call>" ---
set(entries "")
set(dir_entries "")
file(STRINGS "${ALLOWLIST}" allow_lines)
foreach (line IN LISTS allow_lines)
   string(REGEX REPLACE "#.*$" "" line "${line}")
   string(STRIP "${line}" line)
   if (line STREQUAL "")
      continue()
   endif ()
   if (NOT line MATCHES "^([^ \t]+)[ \t]+([A-Za-z0-9_*]+)$")
      message(FATAL_ERROR "check_unsafe_calls: allowlist line is not '<path> <call> # <reason>': ${line}")
   endif ()
   set(path "${CMAKE_MATCH_1}")
   set(call "${CMAKE_MATCH_2}")
   if (NOT call STREQUAL "*" AND NOT DEFINED hint_${call})
      message(FATAL_ERROR "check_unsafe_calls: allowlist names a call that is not checked: ${line}")
   endif ()
   list(FIND entries "${path}|${call}" idx)
   if (NOT idx EQUAL -1)
      message(FATAL_ERROR "check_unsafe_calls: allowlist entry given twice: ${path} ${call}")
   endif ()
   list(APPEND entries "${path}|${call}")
   if (path MATCHES "/$")
      list(APPEND dir_entries "${path}|${call}")
   endif ()
endforeach ()

set(nviol 0)
set(nsites 0)
set(used_entries "")

foreach (dir IN LISTS SCAN_DIRS)
   file(GLOB_RECURSE files RELATIVE "${SCAN_ROOT}"
        "${SCAN_ROOT}/${dir}/*.c" "${SCAN_ROOT}/${dir}/*.cc" "${SCAN_ROOT}/${dir}/*.cpp"
        "${SCAN_ROOT}/${dir}/*.h" "${SCAN_ROOT}/${dir}/*.hh" "${SCAN_ROOT}/${dir}/*.hpp")
   list(SORT files)
   foreach (f IN LISTS files)
      # the directory entries covering the file; a '*' entry whose site was seen needs no scan of the file
      set(file_dir_entries "")
      set(skip_file FALSE)
      foreach (e IN LISTS dir_entries)
         string(REGEX REPLACE "\\|[^|]*$" "" d "${e}")
         string(LENGTH "${d}" dlen)
         string(SUBSTRING "${f}" 0 ${dlen} fprefix)
         if (fprefix STREQUAL d)
            list(APPEND file_dir_entries "${e}")
            if (e MATCHES "\\|\\*$")
               list(FIND used_entries "${e}" idx)
               if (NOT idx EQUAL -1)
                  set(skip_file TRUE)
               endif ()
            endif ()
         endif ()
      endforeach ()
      if (skip_file)
         continue()
      endif ()

      file(READ "${SCAN_ROOT}/${f}" content)
      # cheap pre-filter: most files contain no candidate at all
      if (NOT content MATCHES "(^|[^A-Za-z0-9_])(${names})[ \t]*\\(")
         continue()
      endif ()

      # the content as a CMake list of lines, see check_c_alloc_sites.cmake for the masking
      string(REPLACE "\\\\" "@BB@" content "${content}")
      string(REPLACE "\\\"" "@Q@" content "${content}")
      string(REPLACE "'\"'" "@CQ@" content "${content}")
      string(REPLACE "\\" "@BS@" content "${content}")
      # an escaped single quote ('\'') and a digit separator (1'000) would open a character literal
      string(REPLACE "@BS@'" "@BSQ@" content "${content}")
      string(REGEX REPLACE "([0-9])'([0-9A-Fa-f])" "\\1\\2" content "${content}")
      string(REPLACE ";" "@SC@" content "${content}")
      string(REPLACE "[" "@LB@" content "${content}")
      string(REPLACE "]" "@RB@" content "${content}")
      string(REPLACE "\n" ";" lines "${content}")

      set(lineno 0)
      set(in_comment FALSE)
      set(if0_depth 0)
      foreach (line IN LISTS lines)
         math(EXPR lineno "${lineno} + 1")
         # code in an '#if 0' block is not compiled: skipped up to its '#else', '#elif' or '#endif'
         if (NOT in_comment AND line MATCHES "^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)([^A-Za-z0-9_]|$)")
            set(directive "${CMAKE_MATCH_1}")
            if (if0_depth GREATER 0)
               if (directive MATCHES "^if")
                  math(EXPR if0_depth "${if0_depth} + 1")
               elseif (directive STREQUAL "endif" OR if0_depth EQUAL 1)
                  math(EXPR if0_depth "${if0_depth} - 1")
               endif ()
               continue()
            elseif (line MATCHES "^[ \t]*#[ \t]*if[ \t]+0([^A-Za-z0-9_]|$)")
               set(if0_depth 1)
               continue()
            endif ()
         endif ()
         if (if0_depth GREATER 0)
            continue()
         endif ()
         # one scan from left to right splits the line into code and comment text, as in check_raw_locks.cmake:
         # string and character literals are blanked in the code, comment markers inside them do not count
         set(code "")
         set(rest "${line}")
         while (NOT rest STREQUAL "")
            if (in_comment)
               string(FIND "${rest}" "*/" pos)
               if (pos EQUAL -1)
                  set(rest "")
               else ()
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
         # the name a macro defines is no call (#define strtok(s, d) ...), its replacement text is scanned
         string(REGEX REPLACE "^[ \t]*#[ \t]*define[ \t]+[A-Za-z_][A-Za-z0-9_]*" "" code "${code}")

         # a blank after every '(' keeps the context character of a call directly inside another call's
         # parentheses (srand(rand())) out of the previous match, so it does not depend on '^' matching again
         string(REPLACE "(" "( " code "${code}")
         string(REGEX MATCHALL "${call_re}" matches "${code}")
         foreach (m IN LISTS matches)
            string(REGEX MATCH "(${names})[ \t]*\\($" call "${m}")
            string(REGEX REPLACE "[ \t]*\\($" "" call "${call}")
            set(covered "")
            foreach (e "${f}|${call}" "${f}|*")
               list(FIND entries "${e}" idx)
               if (NOT idx EQUAL -1)
                  set(covered "${e}")
                  break()
               endif ()
            endforeach ()
            if (covered STREQUAL "")
               foreach (e IN LISTS file_dir_entries)
                  if (e MATCHES "\\|(${call}|\\*)$")
                     set(covered "${e}")
                     break()
                  endif ()
               endforeach ()
            endif ()
            if (NOT covered STREQUAL "")
               list(APPEND used_entries "${covered}")
               # sites of third-party code are not counted, its files are not all read
               if (NOT covered MATCHES "\\|\\*$")
                  math(EXPR nsites "${nsites} + 1")
               endif ()
               continue()
            endif ()
            # reported at once: the line may hold characters that would break a CMake list
            string(STRIP "${line}" shown)
            string(REPLACE "@BB@" "\\\\" shown "${shown}")
            string(REPLACE "@Q@" "\\\"" shown "${shown}")
            string(REPLACE "@CQ@" "'\"'" shown "${shown}")
            string(REPLACE "@BSQ@" "\\'" shown "${shown}")
            string(REPLACE "@BS@" "\\" shown "${shown}")
            string(REPLACE "@SC@" ";" shown "${shown}")
            string(REPLACE "@LB@" "[" shown "${shown}")
            string(REPLACE "@RB@" "]" shown "${shown}")
            if (nviol EQUAL 0)
               message("calls that are not thread safe, in files that are not in ${ALLOWLIST} for them:")
            endif ()
            math(EXPR nviol "${nviol} + 1")
            message("   ${f}:${lineno}: ${call}() is not thread safe, use ${hint_${call}}\n"
                    "      ${shown}")
         endforeach ()
      endforeach ()
   endforeach ()
endforeach ()

set(failed FALSE)
if (nviol GREATER 0)
   set(failed TRUE)
   message("${nviol} calls that are not thread safe outside the allowlist. Replace them, or add '<file> <call>' "
           "with the reason to the allowlist if the call cannot race (environment set up before the threads start, "
           "a child after fork(), a single-threaded tool).")
endif ()

list(REMOVE_DUPLICATES used_entries)
foreach (entry IN LISTS entries)
   list(FIND used_entries "${entry}" idx)
   if (idx EQUAL -1)
      set(failed TRUE)
      string(REPLACE "|" " " shown "${entry}")
      message("allowlist entry without a site, remove it: ${shown}")
   endif ()
endforeach ()

if (failed)
   message(FATAL_ERROR "check_unsafe_calls failed")
endif ()
list(LENGTH used_entries nused)
message("check_unsafe_calls: ${nsites} allowed calls that are not thread safe, in the ${nused} allowlist entries")
