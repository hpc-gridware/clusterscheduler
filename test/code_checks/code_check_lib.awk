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

# Functions shared by the code checks check_*.awk, run by run_code_check.sh (CS-3420). POSIX awk only: no gawk
# extensions, so that GNU awk, mawk, busybox awk and the BSD/macOS awk give the same result.
#
# The checks read a line of C/C++ code after masking it: an escaped backslash, an escaped double quote, the
# character literal '"' and any other backslash are replaced by markers, so that string and character literals
# end at the right quote and can be blanked. The masked line is turned back for the report.

## @brief Removes leading and trailing white space (blank, tab, CR, LF, form feed, vertical tab).
# @param s the string
# @return s without leading and trailing white space
function strip(s,    ws) {
   ws = "[ \t\r\n" sprintf("%c%c", 12, 11) "]+"
   sub("^" ws, "", s)
   sub(ws "$", "", s)
   return s
}

## @brief Replaces every occurrence of a fixed string, from left to right and without overlaps.
# @param s the string
# @param from the fixed string to replace, not empty
# @param to its replacement
# @return s with every occurrence of from replaced by to
function replace_all(s, from, to,    out, pos, n) {
   n = length(from)
   out = ""
   while ((pos = index(s, from)) > 0) {
      out = out substr(s, 1, pos - 1) to
      s = substr(s, pos + n)
   }
   return out s
}

## @brief Masks a source line: escaped backslashes, escaped double quotes, the literal '"' and other backslashes,
# then ';', '[' and ']'.
# @param s the source line
# @param with_quote also mask an escaped single quote (\') and remove the digit separator of a number (1'000),
#        both of which would otherwise open a character literal
# @return the masked line
function mask(s, with_quote,    out) {
   s = replace_all(s, "\\\\", "@BB@")
   s = replace_all(s, "\\\"", "@Q@")
   s = replace_all(s, "'\"'", "@CQ@")
   s = replace_all(s, "\\", "@BS@")
   if (with_quote) {
      s = replace_all(s, "@BS@'", "@BSQ@")
      # a digit, the quote and a hex digit: the quote goes, the search goes on behind the hex digit
      out = ""
      while (match(s, /[0-9]'[0-9A-Fa-f]/)) {
         out = out substr(s, 1, RSTART) substr(s, RSTART + 2, 1)
         s = substr(s, RSTART + 3)
      }
      s = out s
   }
   s = replace_all(s, ";", "@SC@")
   s = replace_all(s, "[", "@LB@")
   s = replace_all(s, "]", "@RB@")
   return s
}

## @brief Turns a masked line back into source text for a report (a removed digit separator stays removed).
# @param s the masked line
# @param with_quote the line was masked with with_quote set
# @return the line as source text
function unmask(s, with_quote) {
   s = replace_all(s, "@BB@", "\\\\")
   s = replace_all(s, "@Q@", "\\\"")
   s = replace_all(s, "@CQ@", "'\"'")
   if (with_quote) {
      s = replace_all(s, "@BSQ@", "\\'")
   }
   s = replace_all(s, "@BS@", "\\")
   s = replace_all(s, "@SC@", ";")
   s = replace_all(s, "@LB@", "[")
   s = replace_all(s, "@RB@", "]")
   return s
}

## @brief Splits a masked line into code and comment text, from left to right. String and character literals are
# replaced by "" in the code, so that comment markers inside them do not count, and quotes inside a comment do
# not open a literal. A literal without its closing quote takes the rest of the line. Updates in_comment.
# @param rest the masked line
# @return nothing; the code is left in SCAN_CODE, the comment text in SCAN_COMMENT
function scan_line(rest,    pos) {
   SCAN_CODE = ""
   SCAN_COMMENT = ""
   while (rest != "") {
      if (in_comment) {
         pos = index(rest, "*/")
         if (pos == 0) {
            SCAN_COMMENT = SCAN_COMMENT " " rest
            rest = ""
         } else {
            SCAN_COMMENT = SCAN_COMMENT " " substr(rest, 1, pos - 1)
            rest = substr(rest, pos + 2)
            SCAN_CODE = SCAN_CODE " "
            in_comment = 0
         }
         continue
      }
      if (match(rest, /^[^"'\/]+/)) {
         SCAN_CODE = SCAN_CODE substr(rest, 1, RLENGTH)
         rest = substr(rest, RLENGTH + 1)
      }
      if (substr(rest, 1, 2) == "//") {
         SCAN_COMMENT = SCAN_COMMENT " " rest
         rest = ""
      } else if (substr(rest, 1, 2) == "/*") {
         rest = substr(rest, 3)
         in_comment = 1
      } else if (match(rest, /^("[^"]*"|'[^']*')/)) {
         rest = substr(rest, RLENGTH + 1)
         SCAN_CODE = SCAN_CODE "\"\""
      } else if (rest ~ /^["']/) {
         SCAN_CODE = SCAN_CODE "\"\""
         rest = ""
      } else if (rest != "") {
         # a "/" that opens no comment
         SCAN_CODE = SCAN_CODE "/"
         rest = substr(rest, 2)
      }
   }
}

## @brief Reads the allowlist of a check whose entries are paths: one path per line, '#' starts the reason, a path
# ending in '/' is a directory entry. Fills allowed_file[1..n_allowed_files], allowed_dir[1..n_allowed_dirs] and
# is_allowed_file[path].
# @return nothing; exits with status 2 if the allowlist cannot be read
function read_path_allowlist(    line, rc) {
   n_allowed_files = 0
   n_allowed_dirs = 0
   while ((rc = (getline line < ALLOWLIST_PATH)) > 0) {
      sub(/#.*$/, "", line)
      line = strip(line)
      if (line == "") {
         continue
      }
      if (line ~ /\/$/) {
         allowed_dir[++n_allowed_dirs] = line
      } else {
         allowed_file[++n_allowed_files] = line
         is_allowed_file[line] = 1
      }
   }
   if (rc < 0) {
      print CHECK ": cannot read the allowlist " ALLOWLIST
      exit 2
   }
   close(ALLOWLIST_PATH)
}

## @brief The first directory entry of the allowlist whose path is a prefix of a file path.
# @param f the file path, relative to the scan root
# @return the directory entry, or "" if none covers the file
function covering_dir(f,    i, d) {
   for (i = 1; i <= n_allowed_dirs; i++) {
      d = allowed_dir[i]
      if (substr(f, 1, length(d)) == d) {
         return d
      }
   }
   return ""
}

## @brief Splits a candidate record "<file>:<line>:<text>" of grep -n into CAND_FILE, CAND_LINE and CAND_TEXT.
# @param rec the record
# @return nothing
function split_candidate(rec,    pos) {
   pos = index(rec, ":")
   CAND_FILE = substr(rec, 1, pos - 1)
   rec = substr(rec, pos + 1)
   pos = index(rec, ":")
   CAND_LINE = substr(rec, 1, pos - 1) + 0
   CAND_TEXT = substr(rec, pos + 1)
}

## @brief Reports an error that fails the check at once (an invalid allowlist) and ends it with exit status 1.
# @param msg the message
# @return does not return
function fatal(msg) {
   print CHECK ": " msg
   exit 1
}

## @brief Sorts the array a[1..n] in place, byte-wise ascending (run under LC_ALL=C).
# @param a the array
# @param n its number of elements
# @return nothing
function sort_strings(a, n,    i, j, v) {
   for (i = 2; i <= n; i++) {
      v = a[i]
      for (j = i - 1; j >= 1 && (a[j] "") > (v ""); j--) {
         a[j + 1] = a[j]
      }
      a[j + 1] = v
   }
}
