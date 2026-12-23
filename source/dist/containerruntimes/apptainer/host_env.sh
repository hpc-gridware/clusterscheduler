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

# Lets the qrsh of the cluster work inside an Apptainer container. To be sourced:
# sets APPTAINER_BIND and APPTAINER_CONTAINLIBS for the host it runs on.

# prints the path of a library of this host, without 32 bit libraries
host_library() {
    /sbin/ldconfig -p | awk -v name="$1" '$1 == name && $2 !~ /^\(libc6[,)]$/ {print $NF; exit}'
}

# only the libraries which the security mode needs, they hide those of the image
security_mode=$(awk '$1 == "security_mode" {print $2}' "$SGE_ROOT/${SGE_CELL:-default}/common/bootstrap")
libraries=
case "$security_mode" in *munge*) libraries=$(host_library libmunge.so.2) ;; esac
case "$security_mode" in
    *tls*)
        # like qrsh: OpenSSL 4 if the host has it, otherwise OpenSSL 3
        for version in 4 3; do
            ssl=$(host_library libssl.so.$version)
            [ -n "$ssl" ] || continue
            libraries="${libraries:+$libraries,}$ssl,$(host_library libcrypto.so.$version)"
            break
        done
        ;;
esac
export APPTAINER_CONTAINLIBS="$libraries"

unset SINGULARITY_BIND
export APPTAINER_BIND="$SGE_ROOT,$PWD"
[ -d /run/munge ] && APPTAINER_BIND="$APPTAINER_BIND,/run/munge"

# With full host names Open MPI does not recognise its own host where hostname
# prints the short name.
export OMPI_MCA_orte_keep_fqdn_hostnames=0 PRTE_MCA_prte_keep_fqdn_hostnames=0
