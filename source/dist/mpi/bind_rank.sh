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

# Binds one rank of a tightly integrated MPI job to its share of the CPUs the job got on the
# host the rank runs on, then starts the rank:
#
#    mpirun <options> $SGE_ROOT/mpi/bind_rank.sh <application> [<arguments>]
#
# The job has to be submitted with -binstance pe, then every task of the job gets the CPUs of its
# host in SGE_BINDING_CPUSET, while nothing is bound yet. The CPUs are sorted by socket and core
# and split evenly among the ranks of the host, in the order of their local rank. A rank gets at
# least one CPU; when there are more ranks than CPUs, ranks share a CPU.
#
# The MPI must not bind the ranks itself, and every rank must see the environment of its own
# host, not the one of mpirun:
#    Open MPI          mpirun --bind-to none
#    MPICH, MVAPICH    mpirun -genvnone
#    Intel MPI         mpirun -genvnone -genv I_MPI_PIN 0
#
# Without SGE_BINDING_CPUSET, without a local rank, or without taskset the application is started
# unbound.
#
# Set BIND_RANK_VERBOSE=1 to print the binding of every rank to stderr.

if [ $# -lt 1 ]; then
   echo "usage: $0 <application> [<arguments>]" >&2
   exit 1
fi

# the local rank and the number of ranks on this host, as set by the different MPIs
local_rank=${OMPI_COMM_WORLD_LOCAL_RANK:-${MPI_LOCALRANKID:-$MV2_COMM_WORLD_LOCAL_RANK}}
local_size=${OMPI_COMM_WORLD_LOCAL_SIZE:-${MPI_LOCALNRANKS:-$MV2_COMM_WORLD_LOCAL_SIZE}}

if [ -z "$SGE_BINDING_CPUSET" ]; then
   if [ "$BIND_RANK_VERBOSE" = 1 ]; then
      echo "bind_rank.sh: SGE_BINDING_CPUSET is not set, starting $1 unbound" >&2
   fi
   exec "$@"
fi
if [ -z "$local_rank" ]; then
   echo "bind_rank.sh: the MPI did not set the local rank, starting $1 unbound" >&2
   exec "$@"
fi
if ! type taskset >/dev/null 2>&1; then
   echo "bind_rank.sh: taskset is not available, starting $1 unbound" >&2
   exec "$@"
fi
if [ -z "$local_size" ]; then
   local_size=1
fi

# SGE_BINDING_CPUSET is a hwloc bitmap, 32 bit words in hex, the highest word first,
# e.g. 0x0000000e or 0x00000001,0x00000000
cpus=""
words=`echo "$SGE_BINDING_CPUSET" | tr ',' ' '`
nwords=`echo $words | wc -w`
offset=`expr \( $nwords - 1 \) \* 32`
for word in $words; do
   value=$(($word))
   bit=0
   while [ $value -ne 0 ]; do
      if [ $((value & 1)) -eq 1 ]; then
         cpus="$cpus $((offset + bit))"
      fi
      value=$((value >> 1))
      bit=$((bit + 1))
   done
   offset=$((offset - 32))
done

# sort the CPUs by socket and core, so that the threads of a core come one after the other
sysfs=/sys/devices/system/cpu
cpus=`for cpu in $cpus; do
   socket=\`cat $sysfs/cpu$cpu/topology/physical_package_id 2>/dev/null || echo 0\`
   core=\`cat $sysfs/cpu$cpu/topology/core_id 2>/dev/null || echo $cpu\`
   echo "$socket $core $cpu"
done | sort -n -k1,1 -k2,2 -k3,3 | awk '{print $3}'`
ncpus=`echo $cpus | wc -w`
if [ $ncpus -eq 0 ]; then
   echo "bind_rank.sh: no CPU in SGE_BINDING_CPUSET=$SGE_BINDING_CPUSET, starting $1 unbound" >&2
   exec "$@"
fi

# the share of this rank: ncpus / local_size CPUs, at least one
per_rank=$((ncpus / local_size))
if [ $per_rank -lt 1 ]; then
   per_rank=1
fi
first=$(((local_rank * per_rank) % ncpus))
cpu_list=`echo $cpus | tr ' ' '\n' | awk -v first=$first -v n=$per_rank \
   'NR > first && NR <= first + n {printf "%s%s", sep, $1; sep = ","}'`

if [ "$BIND_RANK_VERBOSE" = 1 ]; then
   echo "bind_rank.sh: `hostname`: local rank $local_rank of $local_size" \
        "bound to CPUs $cpu_list" >&2
fi
exec taskset -c "$cpu_list" "$@"
