#!/bin/sh
#
#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2025-2026 HPC-Gridware GmbH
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

# This git pre-commit hook will update the copyright headers in the files to be committed.
# It uses the master branch version of clusterscheduler/source/scripts/update_copyright.tcl, which is
# downloaded with every commit. If the download fails, the version downloaded last is used.
# The following tools need to be installed on the host doing the git commit:
#    - wget (to fetch the update_copyright.tcl file)
#    - /usr/bin/tclsh
UPDATE_COPYRIGHT_SOURCE="https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/refs/heads/master/source/scripts/update_copyright.tcl"
UPDATE_COPYRIGHT_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/ocs-commit"
UPDATE_COPYRIGHT="$UPDATE_COPYRIGHT_DIR/update_copyright.tcl"

CheckFetchUpdateCopyrightScript()
{
   mkdir -p "$UPDATE_COPYRIGHT_DIR" || exit 1
   echo "downloading $UPDATE_COPYRIGHT_SOURCE"
   if wget -q --tries=1 --timeout=10 -O "$UPDATE_COPYRIGHT.new" "$UPDATE_COPYRIGHT_SOURCE"; then
      chmod 755 "$UPDATE_COPYRIGHT.new"
      mv -f "$UPDATE_COPYRIGHT.new" "$UPDATE_COPYRIGHT"
   else
      rm -f "$UPDATE_COPYRIGHT.new"
      if [ ! -x "$UPDATE_COPYRIGHT" ]; then
         echo "failed to download $UPDATE_COPYRIGHT_SOURCE"
         exit 1
      fi
      echo "download failed, using the version downloaded last: $UPDATE_COPYRIGHT"
   fi
}

echo ""

# MAIN
CheckFetchUpdateCopyrightScript

# if individual files are specified, use them
# if no files are specified, or if no options are given at all,
# use all files that have been changed
STAGE_FILES=0
if [ $# -eq 0 ]; then
   #echo "no files specified, using all files marked to be committed"
   FILES=`git diff --cached --name-only`
   # the updated headers have to be staged again: this must not add changes which were left out
   for f in $FILES; do
      if ! git diff --quiet -- "$f"; then
         echo "$f has staged and unstaged changes, cannot update its copyright header"
         echo "stage or stash the unstaged changes first"
         exit 1
      fi
   done
   STAGE_FILES=1
elif [ $# -gt 0 -a $1 = "-a" ]; then
   #echo "using all files to be committed"
   FILES=`git diff HEAD --name-only`
else
   #echo "using specified files to update copyright header"
   FILES="$@"
fi

"$UPDATE_COPYRIGHT" --with-now $FILES
if [ $? -ne 0 ]; then
   echo "update_copyright.tcl failed"
   exit 1
fi
if [ $STAGE_FILES -eq 1 ] && [ -n "$FILES" ]; then
   git add -- $FILES || exit 1
fi

exec git commit "$@"

