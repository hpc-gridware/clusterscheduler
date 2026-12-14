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

# Checks the output and the exit status of infotext (CS-3543):
#
#   sh test_utilbin_infotext.sh <infotext binary>
#
# Exits with 0 if every case gives the expected output and exit status, 1 otherwise.

infotext=$1
failed=0
# trace output of the binary would end up in the compared output
unset SGE_DEBUG_LEVEL
tmp=${TMPDIR:-/tmp}/test_utilbin_infotext.$$
trap 'rm -f "$tmp".*' EXIT

## @brief Run infotext with some arguments and compare its output and exit status with the expected ones
#
# @param 1 the expected exit status
# @param 2 the expected output (stdout and stderr), a printf format without arguments
# @param ... the arguments of infotext
# @return nothing; a mismatch is reported and sets failed to 1
check() {
   expected_rc=$1
   expected_out=$2
   shift 2
   printf "$expected_out" > "$tmp.expected"
   "$infotext" "$@" > "$tmp.actual" 2>&1
   rc=$?
   if [ $rc -ne "$expected_rc" ] || ! cmp -s "$tmp.expected" "$tmp.actual"; then
      echo "FAILED: infotext $*: exit status $rc, expected $expected_rc; output:"
      od -c "$tmp.actual"
      echo "expected:"
      od -c "$tmp.expected"
      failed=1
   fi
}

check 0 'hello\n' hello
check 0 'Value 7\n' 'Value %s' 7
check 0 'abc' -n a b c
# "%" "s" joined without a blank counted as a %s, and the format string was searched for it past argv: a crash
check 0 '%% s\n' % s
check 10 'infotext: too few arguments\n' '%' 's %s'
# -raw prints the format string as it is
check 0 'x %%s' -raw -__eoc__ 'x %s'
# -raw without a format string printed argv[0]
check 10 'no format string\nsyntax error! Type infotext -help for usage!\n' -raw

[ $failed -eq 0 ] && echo "all infotext cases passed"
exit $failed
