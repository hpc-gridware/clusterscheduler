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

# Code check: the C allocation functions are used only in the files of an allowlist (CS-3105).
#
#   sh run_code_check.sh c_alloc_sites <scan_root> source,test <allowlist>
#
# Scans every C/C++ file (.c .cc .cpp .h .hh .hpp) below <scan_root>/<dir> for calls of malloc, calloc, realloc,
# free, strdup (and the other C allocators listed in 'names'), sge_malloc, sge_realloc, sge_strdup and sge_free
# (also as std::/:: and &std::free deleters), and the C allocation functions c_alloc_uninit, c_realloc and c_free
# of uti/ocs_Alloc.h (also as ocs::uti::, with template arguments). New code allocates with new/delete, the ocs::uti helpers (create,
# destroy, c_alloc, c_ptr) or owning C++ types.
#
# The allowlist names one path per line, relative to <scan_root>, followed by '#' and the reason; a path ending
# in '/' covers the whole directory. The check fails
#   - for a site in a file the allowlist does not cover, and
#   - for an allowlist entry that covers no site any more (remove it, so the list stays exact).
#
# Comments and string literals are ignored. A file covered by a directory entry is not scanned line by line: a
# name of the table followed by '(' anywhere in it, comments included, keeps the entry in use.
#
# Known gaps: a line inside a block comment that does not start with '*' is read as code (reword the comment), a
# call split over two lines and 'free' passed as a function pointer without '&std::' are not seen ('free' is also
# a common variable name).
#
# Run by run_code_check.sh, which hands over the candidate lines (every line that contains a name of the table,
# found by grep as a fixed string) sorted by scan directory, file and line. A line without such a name cannot
# hold a site, and every line is checked on its own, so the files themselves are not read here.

BEGIN {
   names = "malloc|calloc|realloc|reallocarray|valloc|aligned_alloc|posix_memalign|free|strdup|strndup|asprintf"
   names = names "|vasprintf|sge_malloc|sge_realloc|sge_strdup|sge_free|c_alloc_uninit|c_realloc|c_free"
   if (MODE == "patterns") {
      n = split(names, name_list, "|")
      for (i = 1; i <= n; i++) {
         print name_list[i]
      }
      exit 0
   }

   # a plain call, not a member call (.free(, ->free() and not a qualified name other than std:: (see qual_re)
   call_re = "(^|[^A-Za-z0-9_.>:])(" names ")[ \t]*\\("
   # std::free(, ::free( ...
   qual_re = "(^|[^A-Za-z0-9_])(std)?::(malloc|calloc|realloc|free|strdup|strndup|aligned_alloc)[ \t]*\\("
   # c_free(, uti::c_free(, ::ocs::uti::c_free(, ocs::uti::c_alloc_uninit<char>( ... (CS-3531)
   ocs_re = "(^|[^A-Za-z0-9_.>:])((::)?ocs::)?(uti::)?(c_alloc_uninit|c_realloc|c_free)[ \t]*(<[^;]*>)?[ \t]*\\("
   # &std::free / &::free handed over as a deleter (a plain &free is too often the address of a variable)
   addr_re = "&[ \t]*(std::|::)free([^A-Za-z0-9_]|$)"
   # the test for a file covered by a directory entry
   any_re = "(^|[^A-Za-z0-9_])(" names ")[ \t]*(<[^;]*>)?[ \t]*\\("
   any_addr_re = "&[ \t]*(std::|::)free"

   read_path_allowlist()

   nviol = 0
   file = ""
   while ((rc = (getline rec < CANDIDATES)) > 0) {
      split_candidate(rec)
      if (CAND_FILE != file) {
         file = CAND_FILE
         # is the file covered by the allowlist? A directory entry needs no line scan, and once one of its files
         # has shown a candidate, its other files are not even looked at
         covered = ""
         covered_by_dir = 0
         skip_file = 0
         if (file in is_allowed_file) {
            covered = file
         } else {
            covered = covering_dir(file)
            if (covered != "") {
               covered_by_dir = 1
               skip_file = (covered in used)
            }
         }
      }
      if (skip_file) {
         continue
      }
      if (covered_by_dir) {
         if (CAND_TEXT ~ any_re || CAND_TEXT ~ any_addr_re) {
            used[covered] = 1
            skip_file = 1
         }
         continue
      }

      line = mask(CAND_TEXT, 0)
      # a continuation line of a block comment: '*' followed by a blank, '*' or nothing ('*p = ...' is code)
      if (line ~ /^[ \t]*\*([ \t*]|$)/) {
         continue
      }
      # strings, closed /* */ comments (not greedy), the rest of a comment closed on this line, a // comment and a
      # comment that starts on this line are removed; what remains is code
      code = line
      gsub(/"[^"]*"/, "\"\"", code)
      gsub(/\/\*([^*]|\*+[^*\/])*\*+\//, " ", code)
      sub(/^[^"]*\*\//, " ", code)
      sub(/\/\/.*$/, "", code)
      sub(/\/\*.*$/, "", code)
      if (code ~ call_re || code ~ qual_re || code ~ ocs_re || code ~ addr_re) {
         if (covered != "") {
            # one site is enough to show that the entry is still needed
            used[covered] = 1
            skip_file = 1
            continue
         }
         if (nviol == 0) {
            print "C allocation functions in files that are not in " ALLOWLIST ":"
         }
         nviol++
         print "   " file ":" CAND_LINE ": " unmask(strip(line), 0)
      }
   }
   if (rc < 0) {
      print CHECK ": cannot read the candidate list"
      exit 2
   }

   failed = 0
   if (nviol > 0) {
      failed = 1
      print "Use new/delete, ocs::uti::create/destroy/c_alloc/c_ptr or an owning C++ type instead, or add the " \
            "file with the reason to the allowlist if the memory belongs to C code."
   }
   for (i = 1; i <= n_allowed_files; i++) {
      if (!(allowed_file[i] in used)) {
         failed = 1
         print "allowlist entry without a site, remove it: " allowed_file[i]
      }
   }
   for (i = 1; i <= n_allowed_dirs; i++) {
      if (!(allowed_dir[i] in used)) {
         failed = 1
         print "allowlist entry without a site, remove it: " allowed_dir[i]
      }
   }
   if (failed) {
      print CHECK " failed"
      exit 1
   }
   nused = 0
   for (e in used) {
      nused++
   }
   print CHECK ": C allocation functions only in the " nused " allowlist entries"
   exit 0
}
