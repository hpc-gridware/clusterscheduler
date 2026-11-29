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

# Code check: the C allocation functions are used only in the files of an allowlist.
#
#   cmake -DSCAN_ROOT=<repo> -DSCAN_DIRS=source,test -DALLOWLIST=<file> -P check_c_alloc_sites.cmake
#
# SCAN_DIRS is separated by ',' (or ';'): a ';' in an add_test() argument reaches the script escaped.
#
# Scans every C/C++ file below SCAN_ROOT/<dir> for calls of malloc, calloc, realloc, free, strdup (and the
# other C allocators listed in 'names'), sge_malloc, sge_realloc, sge_strdup and sge_free (also as std::/::
# and &std::free deleters). New code allocates with new/delete, the ocs::uti helpers (create, destroy,
# c_alloc, c_ptr) or owning C++ types.
#
# The allowlist names one path per line, relative to SCAN_ROOT, followed by '#' and the reason; a path
# ending in '/' covers the whole directory. The check fails
#   - for a site in a file the allowlist does not cover, and
#   - for an allowlist entry that covers no site any more (remove it, so the list stays exact).
#
# Comments and string literals are ignored. Known gaps: a line inside a block comment that does not start with
# '*' is read as code (reword the comment), a call split over two lines and 'free' passed as a function pointer
# without '&std::' are not seen ('free' is also a common variable name).

cmake_minimum_required(VERSION 3.13)

foreach (var SCAN_ROOT SCAN_DIRS ALLOWLIST)
   if (NOT DEFINED ${var})
      message(FATAL_ERROR "check_c_alloc_sites: ${var} is not set")
   endif ()
endforeach ()

string(REPLACE "," ";" SCAN_DIRS "${SCAN_DIRS}")

# --- the allowlist ---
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

# --- the patterns ---
set(names "malloc|calloc|realloc|reallocarray|valloc|aligned_alloc|posix_memalign|free|strdup|strndup|asprintf")
string(APPEND names "|vasprintf|sge_malloc|sge_realloc|sge_strdup|sge_free")
# a plain call, not a member call (.free(, ->free() and not a qualified name other than std:: (handled below)
set(call_re "(^|[^A-Za-z0-9_.>:])(${names})[ \t]*\\(")
# std::free(, ::free( ...
set(qual_re "(^|[^A-Za-z0-9_])(std)?::(malloc|calloc|realloc|free|strdup|strndup|aligned_alloc)[ \t]*\\(")
# &std::free / &::free handed over as a deleter (a plain &free is too often the address of a variable)
set(addr_re "&[ \t]*(std::|::)free([^A-Za-z0-9_]|$)")

set(nviol 0)
set(used_entries "")
set(nfiles 0)

foreach (dir IN LISTS SCAN_DIRS)
   file(GLOB_RECURSE files RELATIVE "${SCAN_ROOT}"
        "${SCAN_ROOT}/${dir}/*.c" "${SCAN_ROOT}/${dir}/*.cc" "${SCAN_ROOT}/${dir}/*.cpp"
        "${SCAN_ROOT}/${dir}/*.h" "${SCAN_ROOT}/${dir}/*.hh" "${SCAN_ROOT}/${dir}/*.hpp")
   list(SORT files)
   foreach (f IN LISTS files)
      # is the file covered by the allowlist? A directory entry needs no line scan, and once one of its
      # files has shown a candidate, its other files are not even read.
      set(covered "")
      set(covered_by_dir FALSE)
      list(FIND allowed_files "${f}" idx)
      if (NOT idx EQUAL -1)
         set(covered "${f}")
      else ()
         foreach (d IN LISTS allowed_dirs)
            string(LENGTH "${d}" dlen)
            string(SUBSTRING "${f}" 0 ${dlen} fprefix)
            if (fprefix STREQUAL d)
               set(covered "${d}")
               set(covered_by_dir TRUE)
               break()
            endif ()
         endforeach ()
      endif ()
      if (covered_by_dir)
         list(FIND used_entries "${covered}" idx)
         if (NOT idx EQUAL -1)
            continue()
         endif ()
      endif ()

      file(READ "${SCAN_ROOT}/${f}" content)
      # cheap pre-filter: most files contain no candidate at all
      if (NOT content MATCHES "(^|[^A-Za-z0-9_])(${names})[ \t]*\\(" AND NOT content MATCHES "&[ \t]*(std::|::)free")
         continue()
      endif ()
      if (covered_by_dir)
         list(APPEND used_entries "${covered}")
         continue()
      endif ()

      # make the content a CMake list of lines: characters with a meaning in lists are masked first,
      # escaped quotes and '"' character literals are masked so that string literals can be removed
      string(REPLACE "\\\\" "@BB@" content "${content}")
      string(REPLACE "\\\"" "@Q@" content "${content}")
      string(REPLACE "'\"'" "@CQ@" content "${content}")
      string(REPLACE "\\" "@BS@" content "${content}")
      string(REPLACE ";" "@SC@" content "${content}")
      string(REPLACE "[" "@LB@" content "${content}")
      string(REPLACE "]" "@RB@" content "${content}")
      string(REPLACE "\n" ";" lines "${content}")

      set(lineno 0)
      foreach (line IN LISTS lines)
         math(EXPR lineno "${lineno} + 1")
         # a continuation line of a block comment: '*' followed by a blank, '*' or nothing ('*p = ...' is code)
         if (line MATCHES "^[ \t]*\\*([ \t*]|$)")
            continue()
         endif ()
         # strings, closed /* */ comments (not greedy), the rest of a comment closed on this line, a // comment
         # and a comment that starts on this line are removed; what remains is code
         string(REGEX REPLACE "\"[^\"]*\"" "\"\"" code "${line}")
         string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" " " code "${code}")
         string(REGEX REPLACE "^[^\"]*\\*/" " " code "${code}")
         string(REGEX REPLACE "//.*$" "" code "${code}")
         string(REGEX REPLACE "/\\*.*$" "" code "${code}")
         if (code MATCHES "${call_re}" OR code MATCHES "${qual_re}" OR code MATCHES "${addr_re}")
            if (NOT covered STREQUAL "")
               # one site is enough to show that the entry is still needed
               list(APPEND used_entries "${covered}")
               break()
            endif ()
            # reported at once: the line may hold characters that would break a CMake list
            string(STRIP "${line}" shown)
            string(REPLACE "@BB@" "\\\\" shown "${shown}")
            string(REPLACE "@Q@" "\\\"" shown "${shown}")
            string(REPLACE "@CQ@" "'\"'" shown "${shown}")
            string(REPLACE "@BS@" "\\" shown "${shown}")
            string(REPLACE "@SC@" ";" shown "${shown}")
            string(REPLACE "@LB@" "[" shown "${shown}")
            string(REPLACE "@RB@" "]" shown "${shown}")
            if (nviol EQUAL 0)
               message("C allocation functions in files that are not in ${ALLOWLIST}:")
            endif ()
            math(EXPR nviol "${nviol} + 1")
            message("   ${f}:${lineno}: ${shown}")
         endif ()
      endforeach ()
   endforeach ()
endforeach ()

set(failed FALSE)
if (nviol GREATER 0)
   set(failed TRUE)
   message("Use new/delete, ocs::uti::create/destroy/c_alloc/c_ptr or an owning C++ type instead, or add the "
           "file with the reason to the allowlist if the memory belongs to C code.")
endif ()

foreach (entry IN LISTS allowed_files allowed_dirs)
   list(FIND used_entries "${entry}" idx)
   if (idx EQUAL -1)
      set(failed TRUE)
      message("allowlist entry without a site, remove it: ${entry}")
   endif ()
endforeach ()

if (failed)
   message(FATAL_ERROR "check_c_alloc_sites failed")
endif ()
list(REMOVE_DUPLICATES used_entries)
list(LENGTH used_entries nused)
message("check_c_alloc_sites: C allocation functions only in the ${nused} allowlist entries")
