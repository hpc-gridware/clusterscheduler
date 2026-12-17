#!/bin/sh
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

# Runs one check of the source code itself (CS-3420):
#
#   sh run_code_check.sh <check> [--enforce] <scan_root> <scan_dirs> <allowlist>
#
#   <check>      c_alloc_sites (CS-3105), raw_locks (CS-3261), unsafe_calls (CS-3405) or log_buffer (CS-609); the
#                rules are in the header of check_<check>.awk
#   --enforce    raw_locks only: every manual lock site fails the check (without it the sites are only counted)
#   <scan_root>  the repository whose files are scanned; paths are reported and listed relative to it
#   <scan_dirs>  the directories below <scan_root> to scan, separated by ',' (e.g. source,test)
#   <allowlist>  the allowlist of the check, relative to the current directory or absolute
#
# Exit status 0 when the check passed, 1 when it failed, 2 on a usage or I/O error.
#
# Only POSIX sh, find, grep -F, sort and awk are used, so the check runs on every build host (GNU awk, mawk,
# busybox awk, the BSD and macOS awk). grep finds the lines holding a name the check looks for, as a fixed string;
# awk reads only the files with such a line and applies the exact rules. A regular expression alternation in grep
# would be slow with the BSD grep.

LC_ALL=C
export LC_ALL

## @brief Prints the usage and ends the script with exit status 2.
# @return does not return
usage() {
   echo "usage: sh run_code_check.sh c_alloc_sites|raw_locks|unsafe_calls|log_buffer [--enforce] <scan_root>" \
        "<scan_dirs> <allowlist>" >&2
   exit 2
}

[ $# -ge 1 ] || usage
check=$1
shift
case "$check" in
   c_alloc_sites|raw_locks|unsafe_calls|log_buffer) ;;
   *) usage ;;
esac
enforce=0
if [ "$1" = "--enforce" ]; then
   enforce=1
   shift
fi
[ $# -eq 3 ] || usage
scan_root=$1
scan_dirs=$2
allowlist=$3

here=$(cd "$(dirname "$0")" && pwd) || exit 2
awk_lib="$here/code_check_lib.awk"
awk_check="$here/check_$check.awk"

# the allowlist is reported as given, but read after the cd into the scan root
case "$allowlist" in
   /*) allowlist_path=$allowlist ;;
   *) allowlist_path="$(pwd)/$allowlist" ;;
esac
if [ ! -r "$allowlist_path" ]; then
   echo "check_$check: cannot read the allowlist $allowlist" >&2
   exit 2
fi
cd "$scan_root" || exit 2

tmp=$(mktemp -d "${TMPDIR:-/tmp}/code_check.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'exit 2' HUP INT TERM

# the fixed strings that every line with a site contains
awk -v MODE=patterns -f "$awk_lib" -f "$awk_check" > "$tmp/patterns" || exit 2

# "<file>:<line>:<text>" of every candidate line, per scan directory sorted by file and line, as the files of a
# directory are scanned in the sorted order of their paths
: > "$tmp/candidates"
old_ifs=$IFS
IFS=',;'
set -f
for dir in $scan_dirs; do
   IFS=$old_ifs
   [ -n "$dir" ] && [ -d "$dir" ] || continue
   find "$dir" \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hh' -o -name '*.hpp' \) \
        \( -type f -o -type l \) -exec grep -naHF -f "$tmp/patterns" {} + > "$tmp/grep" 2> "$tmp/grep_err"
   if [ -s "$tmp/grep_err" ]; then
      cat "$tmp/grep_err" >&2
      exit 2
   fi
   sort -t: -k1,1 -k2,2n "$tmp/grep" >> "$tmp/candidates" || exit 2
done
set +f
IFS=$old_ifs

awk -v CHECK="check_$check" -v ALLOWLIST="$allowlist" -v ALLOWLIST_PATH="$allowlist_path" \
    -v CANDIDATES="$tmp/candidates" -v ENFORCE="$enforce" -f "$awk_lib" -f "$awk_check"
