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

# Adds the queue container.q, which runs every job inside the Apptainer image
# named in OCS_IMAGE. Also adds, if missing, the PE openmpi.pe and the resource
# "container". The resource is FORCED: only jobs submitted with -l container get
# into the queue, all others would fail there.
# Run as a manager. The new queue is a copy of the source queue (default all.q),
# except for its complex_values.
# Usage: setup-container-queue.sh [source_queue]
set -eu

[ -n "${SGE_ROOT:-}" ] || { echo "SGE_ROOT is not set" >&2; exit 2; }
source_queue=${1:-all.q}
starter=$SGE_ROOT/containerruntimes/apptainer/container_starter.sh
# keep long lists on one line, so that sed can replace them
export SGE_SINGLE_LINE=1

fail() { echo "$1, nothing changed" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# all checks come before the first change
[ -x "$starter" ] || fail "$starter is missing or not executable"
qconf -sql > "$work/queues"
qconf -spl > "$work/pes" || true
qconf -sc > "$work/complexes"
grep -qx container.q "$work/queues" && fail "container.q exists already"
qconf -sq "$source_queue" > "$work/source" || fail "cannot read the queue $source_queue"
if grep -qx openmpi.pe "$work/pes"; then
    qconf -sp openmpi.pe | grep -q '^control_slaves *TRUE' ||
        fail "the existing openmpi.pe needs control_slaves TRUE"
fi
resource=$(awk '$1 == "container" || $2 == "container" {print $1, $3, $5}' "$work/complexes")
case "$resource" in
    ""|"container BOOL FORCED") ;;
    *) fail "another resource named container exists" ;;
esac

if [ -z "$resource" ]; then
    cat > "$work/resource" <<'END'
name        container
shortcut    container
type        BOOL
relop       ==
requestable FORCED
consumable  NO
default     0
urgency     0
END
    # qconf -Ace can exit with 1 although it added the resource (seen with 9.1.9)
    qconf -Ace "$work/resource" || true
    qconf -sc | grep -q '^container ' || { echo "cannot add the resource container" >&2; exit 1; }
fi
if ! grep -qx openmpi.pe "$work/pes"; then
    qconf -Ap "$SGE_ROOT/mpi/openmpi/openmpi.pe"
fi
sed -e 's/^qname .*/qname container.q/' \
    -e "s#^starter_method .*#starter_method $starter#" \
    -e 's/^complex_values .*/complex_values container=TRUE/' \
    -e 's/^pe_list .*/pe_list openmpi.pe/' "$work/source" > "$work/container.q"
qconf -Aq "$work/container.q"
