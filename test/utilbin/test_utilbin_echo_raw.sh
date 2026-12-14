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

# Checks the output of echo_raw (CS-3543):
#
#   sh test_utilbin_echo_raw.sh <echo_raw binary>
#
# Exits with 0 if every case gives the expected output, 1 otherwise.

echo_raw=$1
failed=0
# trace output of the binary would end up in the compared output
unset SGE_DEBUG_LEVEL
tmp=${TMPDIR:-/tmp}/test_utilbin_echo_raw.$$
trap 'rm -f "$tmp".*' EXIT

## @brief Run echo_raw with some arguments and compare its output with the expected one
#
# @param 1 the expected output, a printf format without arguments
# @param ... the arguments of echo_raw
# @return nothing; a mismatch is reported and sets failed to 1
check() {
   expected_out=$1
   shift
   printf "$expected_out" > "$tmp.expected"
   "$echo_raw" "$@" > "$tmp.actual" 2>&1
   rc=$?
   if [ $rc -ne 0 ] || ! cmp -s "$tmp.expected" "$tmp.actual"; then
      echo "FAILED: echo_raw $*: exit status $rc; output:"
      od -c "$tmp.actual"
      echo "expected:"
      od -c "$tmp.expected"
      failed=1
   fi
}

check '\n'
check 'a b\n' a b
check 'a\\tb  c\n' 'a\tb' ' c'
# -e: no new line at the end, and the blank between the arguments in place; it printed " ab"
check 'a b' -e a b
check 'a\tb c d' -e 'a\tb' c d
check 'x\\q\\' -e 'x\q\'
check '' -e

[ $failed -eq 0 ] && echo "all echo_raw cases passed"
exit $failed
