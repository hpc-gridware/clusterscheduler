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

# start_proc_args of the parallel environments mpich.pe and mvapich.pe
#
# For a job submitted with -binstance pe, the script writes the cores the job got on every host,
# as listed in the 4th column of the pe_hostfile, as CPU IDs into the Hydra host file
# $TMPDIR/hostfile and sets HYDRA_HOST_FILE in the job environment:
#
#    host1:2 binding=user:0,1
#    host2:1 binding=user:2+3
#
# The cores of a host are split evenly among the slots of the host, the CPUs of a rank are joined
# by +, the ranks by ,. mpirun of MPICH and MVAPICH reads the host file from HYDRA_HOST_FILE and
# binds every rank to its CPUs, the job starts the ranks without further options:
#
#    mpirun -np $NSLOTS <application>
#
# The CPU IDs are taken from the topology string of every host in the load value m_topology,
# numbered in the order of the topology string. This matches the CPU IDs of the operating system
# on hosts which number the CPUs in that order. The script calls qhost to get the topology
# strings, so the master host of the job must be a submit host.
#
# For a job without -binstance pe the script does nothing. When the host file cannot be written,
# the script writes a message to stderr and does not set HYDRA_HOST_FILE, the ranks run unbound.
# It always exits with 0.

if [ -z "$PE_HOSTFILE" ] || [ ! -r "$PE_HOSTFILE" ] || [ -z "$TMPDIR" ] ||
   [ -z "$SGE_JOB_SPOOL_DIR" ]; then
   exit 0
fi

# all hosts need cores in the 4th column, else the job did not request -binstance pe
if ! awk '$4 !~ /^[0-9]+:[0-9]+/ {missing = 1} END {exit missing}' "$PE_HOSTFILE"; then
   exit 0
fi

error() {
   echo "pe_start_proc.sh: $*, the MPI ranks are not bound" >&2
   rm -f "$hostfile"
   exit 0
}

ARCH=`$SGE_ROOT/util/arch`
hostfile=$TMPDIR/hostfile
: > "$hostfile" || error "cannot write the host file $hostfile"

# prints the m_topology of host $1, without the topology in use qhost appends in brackets
host_topology() {
   $SGE_ROOT/bin/$ARCH/qhost -F m_topology -h $1 </dev/null |
      awk -F= '/m_topology=/ {split($2, t, " "); print t[1]}'
}

# prints the CPU IDs of the cores $2 (socket:core,...) of the topology $1, split into $3 groups
# of the same number of cores, one group per rank: the CPUs of a group are joined by +, the groups
# by ,
cores2cpus() {
   echo "$1 $2 $3" | awk '{
      topology = $1
      ncores = split($2, cores, ",")
      groups = $3
      socket = -1
      cpu = 0
      for (i = 1; i <= length(topology); i++) {
         c = toupper(substr(topology, i, 1))
         if (c == "S") {
            socket++
            core = -1
         } else if (c == "C" || c == "E") {
            core++
            key = socket ":" core
            threads = 0
            while (toupper(substr(topology, i + 1, 1)) == "T") {
               i++
               cpus[key] = cpus[key] (threads++ > 0 ? "+" : "") cpu++
            }
            if (threads == 0) {
               cpus[key] = cpu++
            }
         }
      }
      for (k = 1; k <= ncores; k++) {
         if (!(cores[k] in cpus)) {
            exit 1
         }
      }
      per_group = int(ncores / groups)
      if (per_group < 1) {
         per_group = 1
      }
      out = ""
      for (g = 0; g < groups; g++) {
         group = ""
         for (j = 1; j <= per_group; j++) {
            group = group (j > 1 ? "+" : "") cpus[cores[(g * per_group + j - 1) % ncores + 1]]
         }
         out = out (g > 0 ? "," : "") group
      }
      print out
   }'
}

while read host slots queue cores rest; do
   topology=`host_topology $host`
   if [ -z "$topology" ]; then
      error "cannot get the topology of host $host with qhost"
   fi
   cpus=`cores2cpus "$topology" $cores $slots` ||
      error "cannot find the cores $cores in the topology $topology of host $host"
   echo "$host:$slots binding=user:$cpus" >> "$hostfile" ||
      error "cannot write the host file $hostfile"
done < "$PE_HOSTFILE"

echo "HYDRA_HOST_FILE=$hostfile" >> "$SGE_JOB_SPOOL_DIR/environment" ||
   error "cannot add HYDRA_HOST_FILE to the job environment"
exit 0
