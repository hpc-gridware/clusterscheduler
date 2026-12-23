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

# start_proc_args of the parallel environment openmpi.pe
#
# For a job submitted with -binstance pe, the script writes the cores the job got on every host,
# as listed in the 4th column of the pe_hostfile, into the rankfile $TMPDIR/rankfile, one line
# per rank:
#
#    rank 0=host1 slot=0:0
#    rank 1=host1 slot=0:1
#
# The cores of a host are split evenly among the slots of the host. Start the ranks with
#
#    mpirun --rankfile $TMPDIR/rankfile <application>
#
# to have Open MPI bind every rank to its cores.
#
# For a job without -binstance pe the script does nothing. It always exits with 0, a missing
# rankfile does not prevent the job from starting.

if [ -z "$PE_HOSTFILE" ] || [ ! -r "$PE_HOSTFILE" ] || [ -z "$TMPDIR" ]; then
   exit 0
fi

# all hosts need cores in the 4th column, else the job did not request -binstance pe
if awk '$4 !~ /^[0-9]+:[0-9]+/ {missing = 1} END {exit missing}' "$PE_HOSTFILE"; then
   rankfile=$TMPDIR/rankfile
   awk '{
      ncores = split($4, cores, ",")
      per_rank = int(ncores / $2)
      if (per_rank < 1) {
         per_rank = 1
      }
      for (r = 0; r < $2; r++) {
         ids = ""
         for (j = 1; j <= per_rank; j++) {
            ids = ids (j > 1 ? "," : "") cores[(r * per_rank + j - 1) % ncores + 1]
         }
         printf "rank %d=%s slot=%s\n", rank++, $1, ids
      }
   }' "$PE_HOSTFILE" > "$rankfile" ||
      echo "pe_start_proc.sh: cannot write the rankfile $rankfile" >&2
fi
exit 0
