#!/bin/bash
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

# starter_method of container.q: runs every part of a job inside $OCS_IMAGE,
# the job itself and the helpers an MPI starts on the other nodes.
# Extra directories: export OCS_BIND=/data,/scratch and submit with -v OCS_BIND
# Setup and use: README.md in this directory

[ -r "$OCS_IMAGE" ] || { echo "container queue: submit with -v OCS_IMAGE=/path/to/image.sif" >&2; exit 1; }
# binding "/" would hide the image behind the host
[ "$PWD" = / ] && { echo "container queue: do not submit from /" >&2; exit 1; }

. "$SGE_ROOT/containerruntimes/apptainer/host_env.sh" || exit 1
APPTAINER_BIND="$APPTAINER_BIND,$SGE_JOB_SPOOL_DIR${OCS_BIND:+,$OCS_BIND}"

# a job script lies in the local spool directory of the host
case "$1" in */job_scripts/*) APPTAINER_BIND="$APPTAINER_BIND,$(dirname "$1")" ;; esac

if [ -n "$SGE_PE_TASK_ID" ]; then
    # started with qrsh -inherit: the arguments are one shell command line
    exec apptainer -q exec "$OCS_IMAGE" /bin/sh -c "$*"
fi
exec apptainer -q exec "$OCS_IMAGE" "$@"
