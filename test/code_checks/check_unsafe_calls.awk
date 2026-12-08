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
#   sh run_code_check.sh unsafe_calls <scan_root> source,test <allowlist>
#
# The daemons are multi-threaded. The calls of the table below keep their result in a static buffer or work on
# global state (environment, locale, random seed, resolver), so a second thread can overwrite or break what the
# first one uses. Every call site is reported with the replacement to use instead.
#
# The allowlist names one entry per line: a path relative to <scan_root>, the call, then '#' and the reason. The
# call '*' stands for every call of the table; a path ending in '/' covers the whole directory. An entry allows
# every site of its call in its file. The check fails
#   - for a site that no entry covers, and
#   - for an entry that covers no site any more (remove it, so the list shrinks with every conversion).
# An allowlist line of another form, a call that is not in the table and an entry given twice fail the check at
# once.
#
# A call is a name of the table followed by '(', also qualified as ::name( or std::name(. Not a call: a longer
# name (strtok_r, sge_strtok), a member call (.rand(, ->rand(), a name qualified with another namespace or class
# (ocs::uti::rand(), comments, string and character literals and the name a '#define' defines.
#
# Code in an '#if 0' block is skipped up to its '#else', '#elif' or '#endif'.
#
# Once a '*' directory entry has a site, the further files below that directory are not scanned: their sites are
# not counted, and an entry of such a file for a single call is not seen in use.
#
# Known gaps: a call whose name and '(' are on different lines is not seen, raw string literals R"(...)" are not
# recognised, a call directly after '>' without a blank (a>rand()) is taken for a member call, a parenthesised name
# ((strerror)(e)) and a name passed as a function pointer are not seen (setlocale() handed to
# sge_init_language_func() and called through setlocale_func in sge_language.cc), and neither are the calls behind
# an own wrapper or macro (SGE_READDIR()): the wrapper's file is on the allowlist instead, except for the
# environment wrappers sge_putenv(), sge_setenv() and sge_unsetenv(), which are in the table themselves. A
# declaration of a function with a banned name (int rand();) is reported like a call, and '#if (0)' is not taken
# for '#if 0'. An allowlist entry for a path outside the scan directories counts as an entry without a site.
#
# Run by run_code_check.sh, which hands over the candidate lines (every line that contains a name of the table,
# found by grep as a fixed string) sorted by scan directory, file and line. Only the files with a candidate line
# are read. The comment and '#if 0' state is kept for every line, but a line is split into code and comment only
# if it is a candidate, opens a comment or closes the one that is open.

BEGIN {
   # --- the banned calls and what to use instead ---
   r_time = "the _r variant (localtime_r(), gmtime_r(), ctime_r(), asctime_r()) or std::chrono"
   r_rand = "a <random> engine owned by the thread, or rand_r() with a seed of its own"
   r_env = "only before the threads start or in a child after fork(), there add the file with that reason"
   r_host = "getaddrinfo()/getnameinfo(), sge_gethostbyname() or sge_gethostbyaddr()"
   hint["strtok"] = "ocs::uti::Tokenizer from uti/ocs_Tokenizer.h (CS-347)"
   hint["strerror"] = "ocs_strerror() from uti/ocs_strerror.h (the strerror() buffer is static on FreeBSD and macOS)"
   hint["strsignal"] = "sge_sig2str() or sge_sys_sig2str()"
   hint["localtime"] = r_time
   hint["gmtime"] = r_time
   hint["ctime"] = r_time
   hint["asctime"] = r_time
   hint["getpwnam"] = "getpwnam_r() or sge_getpwnam_r()"
   hint["getpwuid"] = "getpwuid_r() or ocs_getpwuid_r()"
   hint["getpwent"] = "getpwent_r(), or a single-threaded tool"
   hint["getgrnam"] = "getgrnam_r()"
   hint["getgrgid"] = "getgrgid_r() or ocs_getgrgid_r()"
   hint["getgrent"] = "getgrent_r(), or a single-threaded tool"
   hint["gethostbyname"] = r_host
   hint["gethostbyname2"] = r_host
   hint["gethostbyaddr"] = r_host
   hint["gethostent"] = "getaddrinfo()"
   hint["getservbyname"] = "getservbyname_r() or getaddrinfo()"
   hint["getservbyport"] = "getservbyport_r() or getnameinfo()"
   hint["getprotobyname"] = "getprotobyname_r()"
   hint["getprotobynumber"] = "getprotobynumber_r()"
   hint["getnetbyname"] = "getnetbyname_r()"
   hint["inet_ntoa"] = "inet_ntop()"
   hint["rand"] = r_rand
   hint["srand"] = r_rand
   hint["random"] = r_rand
   hint["srandom"] = r_rand
   hint["drand48"] = r_rand
   hint["lrand48"] = r_rand
   hint["mrand48"] = r_rand
   hint["srand48"] = r_rand
   hint["seed48"] = r_rand
   hint["lcong48"] = r_rand
   hint["getlogin"] = "getlogin_r()"
   hint["ptsname"] = "ptsname_r()"
   hint["ttyname"] = "ttyname_r()"
   hint["crypt"] = "crypt_r()"
   hint["tmpnam"] = "mkstemp() or sge_tmpnam()"
   hint["tempnam"] = "mkstemp() or sge_tmpnam()"
   hint["ecvt"] = "snprintf()"
   hint["fcvt"] = "snprintf()"
   hint["setenv"] = r_env
   hint["putenv"] = r_env
   hint["unsetenv"] = r_env
   hint["setlocale"] = r_env
   # the own wrappers of setenv(), putenv() and unsetenv() change the same global environment
   hint["sge_putenv"] = r_env
   hint["sge_setenv"] = r_env
   hint["sge_unsetenv"] = r_env
   hint["readdir64"] = "a DIR stream of its own per thread, there add the file with that reason"
   hint["readdir"] = "a DIR stream of its own per thread, there add the file with that reason"

   names = "strtok|strerror|strsignal|localtime|gmtime|ctime|asctime|getpwnam|getpwuid|getpwent|getgrnam|getgrgid"
   names = names "|getgrent|gethostbyname|gethostbyname2|gethostbyaddr|gethostent|getservbyname|getservbyport"
   names = names "|getprotobyname|getprotobynumber|getnetbyname|inet_ntoa|rand|srand|random|srandom|drand48"
   names = names "|lrand48|mrand48|srand48|seed48|lcong48|getlogin|ptsname|ttyname|crypt|tmpnam|tempnam|ecvt"
   names = names "|fcvt|setenv|putenv|unsetenv|setlocale|readdir|readdir64|sge_putenv|sge_setenv|sge_unsetenv"
   if (MODE == "patterns") {
      # the names without their trailing digits: the masking drops a digit separator (drand4'8 is drand48)
      n = split(names, name_list, "|")
      for (i = 1; i <= n; i++) {
         sub(/[0-9]+$/, "", name_list[i])
         print name_list[i]
      }
      exit 0
   }
   # a plain call (also after a single ':' as in 'c ? 0:rand()'), ::name(, std::name( or ::std::name(, but not a
   # member call and not a name of another namespace or class
   call_re = "(^|[^A-Za-z0-9_.>:]|(^|[^:]):|(^|[^A-Za-z0-9_:])(::)?(std)?::)(" names ")[ \t]*\\("

   read_call_allowlist()

   nviol = 0
   nsites = 0
   file = ""
   n_cand = 0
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

   failed = 0
   if (nviol > 0) {
      failed = 1
      print nviol " calls that are not thread safe outside the allowlist. Replace them, or add '<file> <call>' " \
            "with the reason to the allowlist if the call cannot race (environment set up before the threads " \
            "start, a child after fork(), a single-threaded tool)."
   }
   nused = 0
   for (i = 1; i <= n_entries; i++) {
      if (entry_list[i] in used) {
         nused++
         continue
      }
      failed = 1
      split(entry_list[i], parts, SUBSEP)
      print "allowlist entry without a site, remove it: " parts[1] " " parts[2]
   }
   if (failed) {
      print CHECK " failed"
      exit 1
   }
   print CHECK ": " nsites " allowed calls that are not thread safe, in the " nused " allowlist entries"
   exit 0
}

## @brief Reads the allowlist: "<path> <call> # <reason>" per line. Fills entry_list[1..n_entries] with the keys
# path SUBSEP call in the order of the allowlist, is_entry[key] and dir_entry[1..n_dir_entries]. An invalid line,
# an unknown call and an entry given twice fail the check at once.
# @return nothing
function read_call_allowlist(    line, rc, path, call, key) {
   n_entries = 0
   n_dir_entries = 0
   while ((rc = (getline line < ALLOWLIST_PATH)) > 0) {
      sub(/#.*$/, "", line)
      line = strip(line)
      if (line == "") {
         continue
      }
      if (line !~ /^[^ \t]+[ \t]+[A-Za-z0-9_*]+$/) {
         fatal("allowlist line is not '<path> <call> # <reason>': " line)
      }
      path = line
      sub(/[ \t].*$/, "", path)
      call = line
      sub(/^.*[ \t]/, "", call)
      if (call != "*" && !(call in hint)) {
         fatal("allowlist names a call that is not checked: " line)
      }
      key = path SUBSEP call
      if (key in is_entry) {
         fatal("allowlist entry given twice: " path " " call)
      }
      is_entry[key] = 1
      entry_list[++n_entries] = key
      if (path ~ /\/$/) {
         dir_entry[++n_dir_entries] = key
         dir_entry_path[n_dir_entries] = path
         dir_entry_call[n_dir_entries] = call
      }
   }
   if (rc < 0) {
      print CHECK ": cannot read the allowlist " ALLOWLIST
      exit 2
   }
   close(ALLOWLIST_PATH)
}

## @brief Scans one file with candidate lines (in the array cand) and reports its sites that no entry covers.
# @param f the file, relative to the scan root (the current directory)
# @return nothing
function scan_file(f,    i, n_fde, fde, skip, rc, raw, line, lineno, directive, code, m, call, covered) {
   # the directory entries covering the file; a '*' entry whose site was seen needs no scan of the file
   n_fde = 0
   skip = 0
   for (i = 1; i <= n_dir_entries; i++) {
      if (substr(f, 1, length(dir_entry_path[i])) == dir_entry_path[i]) {
         fde[++n_fde] = i
         if (dir_entry_call[i] == "*" && (dir_entry[i] in used)) {
            skip = 1
         }
      }
   }
   if (skip) {
      return
   }

   lineno = 0
   in_comment = 0
   if0_depth = 0
   while ((rc = (getline raw < f)) > 0) {
      lineno++
      # fast path: a line inside a comment that does not close it, and outside a comment a line that is no
      # candidate, opens no comment and is no preprocessor line, change no state and hold no site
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
      # the name a macro defines is no call (#define strtok(s, d) ...), its replacement text is scanned
      sub(/^[ \t]*#[ \t]*define[ \t]+[A-Za-z_][A-Za-z0-9_]*/, "", code)

      # a blank after every '(' keeps the context character of a call directly inside another call's parentheses
      # (srand(rand())) out of the previous match
      code = replace_all(code, "(", "( ")
      while (match(code, call_re)) {
         m = substr(code, RSTART, RLENGTH)
         code = substr(code, RSTART + RLENGTH)
         match(m, /[A-Za-z0-9_]+[ \t]*\($/)
         call = substr(m, RSTART, RLENGTH)
         sub(/[ \t]*\($/, "", call)
         covered = ""
         if ((f SUBSEP call) in is_entry) {
            covered = f SUBSEP call
         } else if ((f SUBSEP "*") in is_entry) {
            covered = f SUBSEP "*"
         } else {
            for (i = 1; i <= n_fde; i++) {
               if (dir_entry_call[fde[i]] == call || dir_entry_call[fde[i]] == "*") {
                  covered = dir_entry[fde[i]]
                  break
               }
            }
         }
         if (covered != "") {
            used[covered] = 1
            # sites of third-party code are not counted, its files are not all read
            split(covered, parts, SUBSEP)
            if (parts[2] != "*") {
               nsites++
            }
            continue
         }
         if (nviol == 0) {
            print "calls that are not thread safe, in files that are not in " ALLOWLIST " for them:"
         }
         nviol++
         print "   " f ":" lineno ": " call "() is not thread safe, use " hint[call]
         print "      " unmask(strip(line), 1)
      }
   }
   if (rc < 0) {
      print CHECK ": cannot read " f
      exit 2
   }
   close(f)
}
