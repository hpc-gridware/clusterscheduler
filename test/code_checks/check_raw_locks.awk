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

# Code check: manual lock calls outside the guards (CS-3261).
#
#   sh run_code_check.sh raw_locks [--enforce] <scan_root> source <allowlist>
#
# Counts the places that take a lock by hand instead of through a scoped guard of uti/ocs_ScopedLock.h:
# sge_mutex_lock(), pthread_mutex_lock()/trylock(), SGE_LOCK()/SGE_TRY_LOCK(), sge_lock()/sge_try_lock(),
# cl_raw_list_lock(), pthread_rwlock_*lock(), sge_sl_lock(), bdb_lock_info() and the JAPI_LOCK_*() and
# LANGUAGE_LOCK() macros. Files and directories of the allowlist (the lock primitives themselves) and lines
# carrying the marker "OCS_RAW_LOCK: <reason>" are not counted. The allowlist names one path per line, relative to
# <scan_root>, followed by '#' and the reason; a path ending in '/' covers the whole directory. An allowlist entry
# that covers no lock site fails the check.
#
# Report mode (default): prints the count per directory and never fails on it. Enforce mode (--enforce, as the
# ctest and the build run it since the conversion of CS-3261 was completed): every counted site fails the check.
#
# Known limits: code in "#if 0" blocks is counted, a call whose name and "(" are on different lines is not, raw
# string literals R"(...)" are not recognised, and a file whose only lock call sits in a macro definition counts
# as an allowlist entry without a lock site.
#
# In both modes the check fails on a guard declared inside a MONITOR_WAIT_TIME() argument: the macro runs
# its argument inside an if/else block, the guard dies at once and the region runs unlocked. A guard takes
# the monitor as constructor argument instead.
#
# Run by run_code_check.sh, which hands over the candidate lines (every line that contains a name of the table or
# MONITOR_WAIT_TIME, found by grep as a fixed string) sorted by scan directory, file and line. Only the files with
# a candidate line are read. The comment, macro and MONITOR_WAIT_TIME state is kept for every line, but a line is
# split into code and comment only if it can change that state or hold a site.

BEGIN {
   names = "sge_mutex_lock|pthread_mutex_lock|pthread_mutex_trylock|SGE_LOCK|SGE_TRY_LOCK|sge_lock|sge_try_lock"
   names = names "|cl_raw_list_lock|pthread_rwlock_rdlock|pthread_rwlock_wrlock|pthread_rwlock_tryrdlock"
   names = names "|pthread_rwlock_trywrlock|sge_sl_lock|for_each_sl_locked|bdb_lock_info|LANGUAGE_LOCK"
   names = names "|JAPI_LOCK_[A-Z_]+"
   if (MODE == "patterns") {
      n = split(names, name_list, "|")
      for (i = 1; i <= n; i++) {
         sub(/\[.*$/, "", name_list[i])
         print name_list[i]
      }
      print "MONITOR_WAIT_TIME"
      exit 0
   }
   # a call, also qualified with the global namespace (::pthread_mutex_lock), but not a member or a namespace
   # member
   call_re = "(^|[^A-Za-z0-9_.>:]|(^|[^A-Za-z0-9_:])::)(" names ")[ \t]*\\("
   # a declaration as argument of MONITOR_WAIT_TIME(): a guard type, also qualified and with template arguments,
   # or auto; the variable name may follow on the next line
   guard_types = "Scoped[A-Za-z]*|RawListLock|lock_guard|unique_lock|scoped_lock|shared_lock"
   decl_re = "(const[ \t]+)?(auto|([A-Za-z_][A-Za-z0-9_]*::)*(" guard_types ")(<[^>]*>)?)([ \t&]|$)"
   monitor_re = "MONITOR_WAIT_TIME[ \t]*\\([ \t]*" decl_re
   monitor_open_re = "MONITOR_WAIT_TIME[ \t]*\\([ \t]*$"
   monitor_cont_re = "^[ \t]*" decl_re

   read_path_allowlist()

   total = 0
   nmarked = 0
   nmonitor = 0
   n_dirs = 0
   file = ""
   while ((rc = (getline rec < CANDIDATES)) > 0) {
      split_candidate(rec)
      if (CAND_FILE != file) {
         if (file != "") {
            scan_file(file)
         }
         file = CAND_FILE
         split("", cand)
      }
      cand[CAND_LINE] = 1
   }
   if (rc < 0) {
      print CHECK ": cannot read the candidate list"
      exit 2
   }
   if (file != "") {
      scan_file(file)
   }

   sort_strings(dirs, n_dirs)
   if (total > 0) {
      print "manual lock sites outside the guards, per directory:"
      for (i = 1; i <= n_dirs; i++) {
         print "   " count[c_identifier(dirs[i])] "\t" dirs[i]
      }
   }
   print CHECK ": " total " manual lock sites, " nmarked " marked OCS_RAW_LOCK"

   failed = 0
   for (i = 1; i <= n_allowed_files; i++) {
      if (!(allowed_file[i] in used)) {
         failed = 1
         print "allowlist entry without a lock site, remove it: " allowed_file[i]
      }
   }
   for (i = 1; i <= n_allowed_dirs; i++) {
      if (!(allowed_dir[i] in used)) {
         failed = 1
         print "allowlist entry without a lock site, remove it: " allowed_dir[i]
      }
   }
   if (nmonitor > 0) {
      failed = 1
      print "Pass the monitor to the guard instead: ocs::uti::ScopedLock guard(type, mode, monitor). See the " \
            "Development Guide, chapter Locking (doc/markdown/manual/development-guide/07_locking.md)."
   }
   if (ENFORCE && total > 0) {
      failed = 1
      print "Use a guard of uti/ocs_ScopedLock.h, or mark the line with \"OCS_RAW_LOCK: <reason>\". See the " \
            "Development Guide, chapter Locking (doc/markdown/manual/development-guide/07_locking.md)."
   }
   if (failed) {
      print CHECK " failed"
      exit 1
   }
   exit 0
}

## @brief The key a directory's count is booked under, as CMake's string(MAKE_C_IDENTIFIER) makes it: every
# character other than a letter, a digit or '_' becomes '_', and a leading digit gets a '_' in front.
# @param s the directory
# @return the key
function c_identifier(s) {
   gsub(/[^A-Za-z0-9_]/, "_", s)
   if (s ~ /^[0-9]/) {
      s = "_" s
   }
   return s
}

## @brief Scans one file with candidate lines (in the array cand), counts its lock sites and reports them in
# enforce mode, and reports a guard declared inside a MONITOR_WAIT_TIME() argument.
# @param f the file, relative to the scan root (the current directory)
# @return nothing
function scan_file(f,    covered, fdir, fkey, rc, raw, line, lineno, in_macro, monitor_open, skip, code, marked) {
   covered = ""
   if (f in is_allowed_file) {
      covered = f
   } else {
      covered = covering_dir(f)
   }

   # directory the count is booked on: the first three components of the file's directory (source/libs/uti)
   fdir = f
   if (!sub(/\/[^\/]*$/, "", fdir)) {
      fdir = ""
   }
   if (match(fdir, /^[^\/]+\/[^\/]+\/[^\/]+/)) {
      fdir = substr(fdir, 1, RLENGTH)
   }
   fkey = c_identifier(fdir)

   lineno = 0
   in_macro = 0
   in_comment = 0
   monitor_open = 0
   while ((rc = (getline raw < f)) > 0) {
      lineno++
      # fast path: no state that the line could end and outside a comment no candidate, no comment opener and no
      # backslash (a macro continued on the next line), or inside a comment no comment end
      if (!in_macro && !monitor_open) {
         if (in_comment) {
            if (index(raw, "*/") == 0) {
               continue
            }
         } else if (!(lineno in cand) && index(raw, "/*") == 0 && index(raw, "\\") == 0) {
            continue
         }
      }
      line = mask(raw, 0)
      # a macro definition and its continuation lines are skipped (the uses of the macro are counted); a "#define"
      # counts only outside a block comment, and the comment state is tracked on skipped lines too
      skip = in_macro
      if (!in_comment && line ~ /^[ \t]*#[ \t]*define[ \t]/) {
         skip = 1
         in_macro = 1
      }
      if (in_macro && line !~ /@BS@[ \t\r]*$/) {
         in_macro = 0
      }
      scan_line(line)
      if (skip) {
         continue
      }
      code = SCAN_CODE
      marked = (SCAN_COMMENT ~ /OCS_RAW_LOCK:/)

      if (code ~ monitor_re || (monitor_open && code ~ monitor_cont_re)) {
         nmonitor++
         print "   " f ":" lineno ": guard declared inside MONITOR_WAIT_TIME(), the region runs unlocked"
      }
      # an open MONITOR_WAIT_TIME( stays open over blank and comment-only lines
      if (code ~ /[^ \t\r]/) {
         monitor_open = 0
      }
      if (code ~ monitor_open_re) {
         monitor_open = 1
      }
      if (code !~ call_re) {
         continue
      }
      if (covered != "") {
         used[covered] = 1
         continue
      }
      if (marked) {
         nmarked++
         continue
      }
      total++
      if (!(fkey in count)) {
         count[fkey] = 0
         dirs[++n_dirs] = fdir
      }
      count[fkey]++
      if (ENFORCE) {
         print "   " f ":" lineno ": " unmask(strip(line), 0)
      }
   }
   if (rc < 0) {
      print CHECK ": cannot read " f
      exit 2
   }
   close(f)
}
