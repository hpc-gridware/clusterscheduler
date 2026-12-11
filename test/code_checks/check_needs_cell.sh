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

# The label needs_cell marks the ctest tests that the testsuite runs after an installation, in module_test_cluster
# (CS-3493); tests run by other checks (test_spool, test_mir_basic, the DRMAA tests) need a cell too and carry no
# label:
#
#   sh check_needs_cell.sh <ctest> <build dir> <module_test_cluster check.exp>
#
# Every ctest test with the label needs_cell must be listed in the module_test_cluster check of the testsuite
# (a "lappend cluster_module_tests {<test> ...}" line), and every test listed there must carry the label. A build
# without that check.exp (the testsuite is not checked out next to the sources) skips the check.
#
# Exit status 0 when both sets are equal, 1 when they differ, 2 on a usage or ctest error, 77 when skipped.

LC_ALL=C
export LC_ALL

if [ $# -ne 3 ]; then
   echo "usage: sh check_needs_cell.sh <ctest> <build dir> <module_test_cluster check.exp>" >&2
   exit 2
fi
ctest=$1
build_dir=$2
check_exp=$3

if [ ! -f "$check_exp" ]; then
   echo "skipped: $check_exp does not exist"
   exit 77
fi

tmp_dir=$(mktemp -d "${TMPDIR:-/tmp}/check_needs_cell.XXXXXX") || exit 2
trap 'rm -rf "$tmp_dir"' 0
trap 'exit 2' 1 2 15
tmp=$tmp_dir/set

# "  Test  #12: test_foo" for every test with the label, disabled ones included
if ! (cd "$build_dir" && "$ctest" -N -L '^needs_cell$') > "$tmp".out 2>&1; then
   cat "$tmp".out >&2
   exit 2
fi
awk '$1 == "Test" && $2 ~ /^#[0-9]+:$/ { print $3 }' "$tmp".out | sort -u > "$tmp".labelled

# lappend cluster_module_tests {<test> <min_version>}
awk '$1 == "lappend" && $2 == "cluster_module_tests" {
        name = $3
        sub(/^\{/, "", name)
        sub(/\}$/, "", name)
        print name
     }' "$check_exp" | sort -u > "$tmp".listed

status=0
for test in $(comm -23 "$tmp".labelled "$tmp".listed); do
   echo "FAIL  $test has the label needs_cell but is not listed in $check_exp"
   status=1
done
for test in $(comm -13 "$tmp".labelled "$tmp".listed); do
   echo "FAIL  $test is listed in $check_exp but has no label needs_cell"
   status=1
done
if [ $status -eq 0 ]; then
   count=$(wc -l < "$tmp".labelled | tr -d ' ')
   echo "ok    $count tests with the label needs_cell, all listed in module_test_cluster"
fi
exit $status
