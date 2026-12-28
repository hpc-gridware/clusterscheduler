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

# PyTorch on several nodes: one process per GPU, here 2 nodes with 2 GPUs each.
# Submit: qsub pytorch_job.sh (with train.py in the same directory)
# AMD GPUs: request AMD_GPUS instead of NVIDIA_GPUS, image: pytorch-rocm.def

#$ -N pytorch
#$ -l container
#$ -pe openmpi.pe 4
#$ -par 2
#$ -l NVIDIA_GPUS=1
#$ -cwd
#$ -j y
#$ -v OCS_IMAGE=/shared/images/pytorch.sif

# where the processes meet: a port on the first node
export MASTER_ADDR=$(awk 'NR == 1 {print $1}' "$PE_HOSTFILE")
export MASTER_PORT=$((20000 + JOB_ID % 10000))

# no core binding: the cores could be far away from the granted GPU (other NUMA node)
mpirun --bind-to none -x MASTER_ADDR -x MASTER_PORT sh -c '
    export RANK=$OMPI_COMM_WORLD_RANK WORLD_SIZE=$OMPI_COMM_WORLD_SIZE
    export LOCAL_RANK=$OMPI_COMM_WORLD_LOCAL_RANK
    exec python3 train.py'
