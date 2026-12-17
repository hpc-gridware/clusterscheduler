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

# Tests a code check on its fixture (CS-3420):
#
#   sh run_fixtures.sh <check>
#
# fixtures/<check>/tree holds the source files of the fixture with an extra suffix '.in', so that the code checks
# of the repository itself do not scan them; they are copied without that suffix. Every line
# "<case> <scan dirs> <allowlist> [--enforce]" of fixtures/<check>/cases runs the check on the copy with the
# allowlist of fixtures/<check>; its output and exit status must be fixtures/<check>/expected_<case>.txt.
#
# Exit status 0 when every case gave the expected output, 1 otherwise.

LC_ALL=C
export LC_ALL

if [ $# -ne 1 ]; then
   echo "usage: sh run_fixtures.sh c_alloc_sites|raw_locks|unsafe_calls|log_buffer" >&2
   exit 2
fi
check=$1
here=$(cd "$(dirname "$0")" && pwd) || exit 2
fixture="$here/fixtures/$check"
[ -f "$fixture/cases" ] || { echo "no fixture for $check" >&2; exit 2; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/code_check_fixture.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'exit 2' HUP INT TERM

cp -R "$fixture/tree" "$tmp/tree" || exit 2
find "$tmp/tree" -name '*.in' -type f | while read -r f; do
   mv "$f" "${f%.in}" || exit 2
done || exit 2

failed=0
ncases=0
cd "$fixture" || exit 2
while read -r name dirs allowlist enforce; do
   case "$name" in
      ''|'#'*) continue ;;
   esac
   ncases=$((ncases + 1))
   sh "$here/run_code_check.sh" "$check" $enforce "$tmp/tree" "$dirs" "$allowlist" > "$tmp/out" 2>&1
   echo "exit=$?" >> "$tmp/out"
   if diff "expected_$name.txt" "$tmp/out" > "$tmp/diff"; then
      echo "$check fixture $name: ok"
   else
      echo "$check fixture $name: FAILED, the difference to expected_$name.txt is"
      cat "$tmp/diff"
      failed=1
   fi
done < cases
if [ $ncases -eq 0 ]; then
   echo "$check fixture: no case in $fixture/cases"
   failed=1
fi
exit $failed
