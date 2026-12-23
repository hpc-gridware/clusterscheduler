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
#$ -N mpi_qrsh
#$ -cwd
#$ -j y
#$ -pe openmpi.pe 6
#$ -par 2
#$ -bamount 1
#$ -bunit C

# ---- EDIT ----
IMAGE=${IMAGE:-/shared/images/openmpi5.sif}
PROGRAM=${PROGRAM:-my_program}
# --------------

# the list of nodes must be visible in the container
cp "$PE_HOSTFILE" "hosts.$JOB_ID"
export PE_HOSTFILE="$PWD/hosts.$JOB_ID"

# Open MPI in the container starts its helpers with qrsh, in the same image
. "$SGE_ROOT/containerruntimes/apptainer/host_env.sh" || exit 1
export OMPI_MCA_orte_launch_agent="apptainer -q exec $IMAGE orted"   # Open MPI 4
export PRTE_MCA_prte_launch_agent="apptainer -q exec $IMAGE prted"   # Open MPI 5

apptainer -q exec "$IMAGE" mpirun -np "$NSLOTS" $PROGRAM
status=$?
rm -f "hosts.$JOB_ID"
exit $status
