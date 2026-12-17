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

# Code check: no new uses of the thread local log buffer SGE_EVENT (CS-609).
#
#   sh run_code_check.sh sge_event <scan_root> source,test <allowlist>
#
# SGE_EVENT is the buffer the log macros of uti/sge_log.h fill. Passing it on to an answer list depends on which
# macro filled it last on this thread: DEBUG and NOTICE fill it only at their log level, so an answer built from
# it can carry the text of an older request. New code builds an answer with answer_list_add_sprintf() instead.
# The existing uses are being converted; until the last one is gone, this check keeps their number from growing.
#
# Counted are the names SGE_EVENT and SGE_EVENT_SIZE in code. Not counted: a longer name (SGE_EVENT_X,
# MY_SGE_EVENT), comments, string and character literals, the name a '#define' defines (the definitions in
# uti/sge_log.h) and code in an '#if 0' block up to its '#else', '#elif' or '#endif'.
#
# The allowlist names one entry per line: a path relative to <scan_root>, the number of uses the file may have,
# then optionally '#' and a remark. The check fails
#   - for a file with more uses than its entry permits, or with uses and no entry (a new use: build the answer
#     with answer_list_add_sprintf(), or log with the macros of uti/sge_log.h without reading the buffer back),
#   - for a file with fewer uses than its entry permits, and for an entry whose file has no use any more (lower
#     or remove the entry, so the list shrinks with every conversion).
# An allowlist line of another form and an entry given twice fail the check at once.
#
# Known gaps: raw string literals R"(...)" are not recognised, and '#if (0)' is not taken for '#if 0'.
#
# Run by run_code_check.sh, which hands over the candidate lines (every line that contains SGE_EVENT, found by
# grep as a fixed string) sorted by scan directory, file and line. Only the files with a candidate line are read.
# The comment and '#if 0' state is kept for every line, but a line is split into code and comment only if it is
# a candidate, opens a comment or closes the one that is open.

BEGIN {
   if (MODE == "patterns") {
      print "SGE_EVENT"
      exit 0
   }
   use_re = "(^|[^A-Za-z0-9_])SGE_EVENT(_SIZE)?([^A-Za-z0-9_]|$)"

   read_count_allowlist()

   nuses = 0
   nfiles = 0
   nfailed = 0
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

   # the entries whose file was not seen with a use: no use any more, or no such file in the scan directories
   for (i = 1; i <= n_entries; i++) {
      if (!(entry_list[i] in seen)) {
         nfailed++
         print "allowlist entry without a use of SGE_EVENT, remove it: " entry_list[i]
      }
   }
   if (nfailed > 0) {
      print "A new use of SGE_EVENT: build the answer with answer_list_add_sprintf() instead. A use that is gone: " \
            "lower or remove its entry in " ALLOWLIST "."
      print CHECK " failed"
      exit 1
   }
   print CHECK ": " nuses " uses of SGE_EVENT in " nfiles " files, as " ALLOWLIST " permits"
   exit 0
}

## @brief Reads the allowlist: "<path> <count> [# <remark>]" per line. Fills entry_list[1..n_entries] with the
# paths in the order of the allowlist and allowed[path] with their counts. An invalid line and an entry given
# twice fail the check at once.
# @return nothing; exits with status 2 if the allowlist cannot be read
function read_count_allowlist(    line, rc, path, n) {
   n_entries = 0
   while ((rc = (getline line < ALLOWLIST_PATH)) > 0) {
      sub(/#.*$/, "", line)
      line = strip(line)
      if (line == "") {
         continue
      }
      if (line !~ /^[^ \t]+[ \t]+[1-9][0-9]*$/) {
         fatal("allowlist line is not '<path> <count> # <remark>' with a count above 0: " line)
      }
      path = line
      sub(/[ \t].*$/, "", path)
      n = line
      sub(/^.*[ \t]/, "", n)
      if (path in allowed) {
         fatal("allowlist entry given twice: " path)
      }
      allowed[path] = n + 0
      entry_list[++n_entries] = path
   }
   if (rc < 0) {
      print CHECK ": cannot read the allowlist " ALLOWLIST
      exit 2
   }
   close(ALLOWLIST_PATH)
}

## @brief Scans one file with candidate lines (in the array cand), counts its uses of SGE_EVENT and compares them
# with its allowlist entry. A file with more or fewer uses than permitted is reported with every line that uses
# the buffer.
# @param f the file, relative to the scan root (the current directory)
# @return nothing
function scan_file(f,    rc, raw, line, lineno, directive, code, n, nline, permitted, i, lines) {
   n = 0
   nline = 0
   lineno = 0
   in_comment = 0
   if0_depth = 0
   while ((rc = (getline raw < f)) > 0) {
      lineno++
      # fast path: a line inside a comment that does not close it, and outside a comment a line that is no
      # candidate, opens no comment and is no preprocessor line, change no state and hold no use
      if (in_comment) {
         if (index(raw, "*/") == 0) {
            continue
         }
      } else if (!(lineno in cand) && index(raw, "/*") == 0 && index(raw, "#") == 0) {
         continue
      }
      line = mask(raw, 1)
      # code in an '#if 0' block is not compiled: skipped up to its '#else', '#elif' or '#endif'
      if (!in_comment && line ~ /^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)([^A-Za-z0-9_]|$)/) {
         directive = line
         sub(/^[ \t]*#[ \t]*/, "", directive)
         match(directive, /^[a-z]+/)
         directive = substr(directive, 1, RLENGTH)
         if (if0_depth > 0) {
            if (directive ~ /^if/) {
               if0_depth++
            } else if (directive == "endif" || if0_depth == 1) {
               if0_depth--
            }
            continue
         } else if (line ~ /^[ \t]*#[ \t]*if[ \t]+0([^A-Za-z0-9_]|$)/) {
            if0_depth = 1
            continue
         }
      }
      if (if0_depth > 0) {
         continue
      }
      if (!in_comment && !(lineno in cand) && index(raw, "/*") == 0) {
         continue
      }
      scan_line(line)
      code = SCAN_CODE
      # the name a macro defines is no use (#define SGE_EVENT ...), its replacement text is scanned
      sub(/^[ \t]*#[ \t]*define[ \t]+[A-Za-z_][A-Za-z0-9_]*/, "", code)

      i = 0
      while (match(code, use_re)) {
         i++
         # the character behind the name may start the next use (SGE_EVENT,SGE_EVENT_SIZE)
         code = substr(code, RSTART + RLENGTH - 1)
      }
      if (i > 0) {
         n += i
         lines[++nline] = "   " f ":" lineno ": " unmask(strip(line), 1)
      }
   }
   if (rc < 0) {
      print CHECK ": cannot read " f
      exit 2
   }
   close(f)

   if (n == 0) {
      return
   }
   nuses += n
   nfiles++
   seen[f] = 1
   permitted = (f in allowed) ? allowed[f] : 0
   if (n == permitted) {
      return
   }
   nfailed++
   if (n > permitted) {
      print f ": " n " uses of SGE_EVENT, the allowlist permits " permitted ":"
   } else {
      print f ": " n " uses of SGE_EVENT, the allowlist permits " permitted ", lower its entry:"
   }
   for (i = 1; i <= nline; i++) {
      print lines[i]
   }
}
