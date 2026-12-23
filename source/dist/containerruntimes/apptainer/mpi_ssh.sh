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
#$ -N mpi_ssh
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

awk '{n[$1] += $2} END {for (h in n) print h " slots=" n[h]}' "$PE_HOSTFILE" > "$TMPDIR/hosts"
unset PE_HOSTFILE                       # Open MPI then uses ssh, not qrsh

export APPTAINER_BIND="$PWD"
export OMPI_MCA_orte_keep_fqdn_hostnames=0 PRTE_MCA_prte_keep_fqdn_hostnames=0
export OMPI_MCA_orte_launch_agent="apptainer -q exec $IMAGE orted"   # Open MPI 4
export PRTE_MCA_prte_launch_agent="apptainer -q exec $IMAGE prted"   # Open MPI 5

apptainer -q exec --bind "$TMPDIR" "$IMAGE" mpirun -np "$NSLOTS" --hostfile "$TMPDIR/hosts" $PROGRAM
