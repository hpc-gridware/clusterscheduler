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

# Selects the GPUs which the scheduler granted to the job on this host. To be
# sourced by the starter method, on every host of the job.
# Sets APPTAINER_NV and CUDA_VISIBLE_DEVICES, or APPTAINER_ROCM and
# ROCR_VISIBLE_DEVICES.

# Names of the resource maps, the defaults are those of qgpu. Other names: set
# the two variables in $SGE_ROOT/$SGE_CELL/common/container_gpu.conf
nvidia_rsmap=NVIDIA_GPUS
amd_rsmap=AMD_GPUS
gpu_conf="$SGE_ROOT/${SGE_CELL:-default}/common/container_gpu.conf"
[ -r "$gpu_conf" ] && . "$gpu_conf"

gpu_fail() { echo "container queue: $1" >&2; exit 1; }

# prints the granted ids as a list for the GPU runtime, $2 is the device file
# of a GPU: "2 3" -> "2,3", shares of one GPU "0 0" -> "0"
gpu_list() {
    local ids id count
    for id in $1; do
        case "$id" in *[!0-9]*) return 1 ;; esac
    done
    ids=$(printf '%s\n' $1 | sort -nu)
    # With device isolation the runtime sees only the granted GPUs and numbers
    # them from 0.
    if grep -q '^enable_systemd=1' "$SGE_JOB_SPOOL_DIR/config" 2>/dev/null &&
        grep -q "^devices_allow=.*$2[0-9]" "$SGE_JOB_SPOOL_DIR/config"; then
        count=$(echo "$ids" | wc -l)
        ids=$(seq 0 $((count - 1)))
    fi
    echo $ids | tr ' ' ','
}

nvidia_grant=$(printenv "SGE_HGR_$nvidia_rsmap")
amd_grant=$(printenv "SGE_HGR_$amd_rsmap")
[ -n "$nvidia_grant" ] && [ -n "$amd_grant" ] && gpu_fail "request either $nvidia_rsmap or $amd_rsmap, not both"

# qrsh -V hands the GPUs of the first host to the other hosts. They are wrong
# there. On ROCm several of these variables would also restrict each other.
if [ -n "$SGE_PE_TASK_ID$nvidia_grant$amd_grant" ]; then
    for name in CUDA_VISIBLE_DEVICES NVIDIA_VISIBLE_DEVICES ROCR_VISIBLE_DEVICES \
        HIP_VISIBLE_DEVICES GPU_DEVICE_ORDINAL AMD_VISIBLE_DEVICES; do
        unset "$name" "APPTAINERENV_$name" "SINGULARITYENV_$name"
    done
    unset APPTAINER_NV APPTAINER_ROCM
fi

# Without a usable list the job would see all GPUs of the host.
if [ -n "$nvidia_grant" ]; then
    CUDA_VISIBLE_DEVICES=$(gpu_list "$nvidia_grant" /dev/nvidia) ||
        gpu_fail "the ids of $nvidia_rsmap must be numbers: $nvidia_grant"
    # count like nvidia-smi, by default CUDA counts the fastest GPU first
    export CUDA_VISIBLE_DEVICES CUDA_DEVICE_ORDER=PCI_BUS_ID APPTAINER_NV=1
elif [ -n "$amd_grant" ]; then
    ROCR_VISIBLE_DEVICES=$(gpu_list "$amd_grant" /dev/dri/renderD) ||
        gpu_fail "the ids of $amd_rsmap must be numbers: $amd_grant"
    export ROCR_VISIBLE_DEVICES APPTAINER_ROCM=1
fi
