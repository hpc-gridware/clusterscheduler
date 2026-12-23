# Cluster Scheduler Parallel Job Support for MPI

This directory contains templates of parallel environments (PE) and scripts
for the integration of Cluster Scheduler with various MPI implementations,
as well as an example MPI job which can be used for testing purposes.

## Note on the Cluster Scheduler Parallel Job Integration Modes

Parallel jobs can be run in Cluster Scheduler with loose integration or with tight integration.

Loose integration means that the master task (the job script) of the parallel job is started
by Cluster Scheduler, but that the
slave tasks are not controlled by Cluster Scheduler. This means that the
parallel tasks are not accounted, and that the resource limits are not
enforced for the parallel tasks.

It is in the responsibility of the application to start the tasks based on a generated host file
and to make sure that they are terminated correctly.
Usually the start of slave tasks on remote hosts is done by using `ssh`.

With tight integration, the parallel tasks are started under Cluster Scheduler
controll. This means that the parallel tasks
are accounted, and that the resource limits are enforced for the parallel tasks.
Cluster Scheduler also makes sure that the parallel tasks are terminated correctly.

The parallel tasks must be started by using the `qrsh -inherit <hostname> <cmd> <args>` command.

Most MPI implementations support tight integration with Cluster Scheduler.
It uses the same interface as the former Sun Grid Engine (SGE) implementation.

For cases where an MPI implementation (or another parallel application) does not
support SGE tight integration, Cluster Scheduler provides a template for a parallel
environment (PE) which installs a wrapper for the
`ssh` command, which in turn calls `qrsh -inherit` instead of `ssh`.

## Binding the MPI Ranks to the Granted Cores

A parallel job which requests core binding with the binding instance `pe`, e.g.
`-bamount 1 -bunit C -binstance pe`, gets cores on every host it runs on, but Cluster Scheduler
does not bind its tasks. Instead, it provides the granted cores in two ways:

- The fourth column of the `pe_hostfile` lists the cores granted on the host of the line as
  logical socket and core IDs, e.g. `0:1,0:2` for the cores 1 and 2 on socket 0.
- Every task of the job, also every task started with `qrsh -inherit`, finds the CPUs granted
  on its own host in the environment variable `SGE_BINDING_CPUSET`, a hwloc bitmap such as
  `0x00000006` for the CPUs 1 and 2.

The MPI implementations do not evaluate the fourth column of the `pe_hostfile` themselves. There
are three ways to bind the MPI ranks to the granted cores:

- The parallel environment templates of Open MPI, MPICH and MVAPICH contain a `start_proc_args`
  script which converts the cores in the `pe_hostfile` into a file the MPI implementation binds
  the ranks with.
- The script `bind_rank.sh` binds every rank it starts according to `SGE_BINDING_CPUSET`. It works
  with all MPI implementations, also with Intel MPI.
- The job script converts the cores in the `pe_hostfile` into the binding options of the MPI
  implementation, as shown for Intel MPI below.

### Binding with the Parallel Environment Templates

The `start_proc_args` scripts of the templates `openmpi.pe`, `mpich.pe` and `mvapich.pe` do
nothing for jobs without `-binstance pe`. They always exit with 0, problems are reported in the
error file of the parallel environment (`<job_name>.pe<job_id>`), and the ranks run unbound.

Parallel environments which were added from older templates get the scripts with:

```bash
qconf -mattr pe start_proc_args '$sge_root/mpi/openmpi/pe_start_proc.sh' openmpi.pe
qconf -mattr pe start_proc_args '$sge_root/mpi/mpich/pe_start_proc.sh' mpich.pe
qconf -mattr pe start_proc_args '$sge_root/mpi/mpich/pe_start_proc.sh' mvapich.pe
```

`$SGE_ROOT/mpi/openmpi/pe_start_proc.sh` writes the rankfile `$TMPDIR/rankfile` on the master
host, one line per rank with the cores of the rank as socket and core IDs:

```text
rank 0=host1 slot=0:0
rank 1=host1 slot=0:1
rank 2=host2 slot=0:1
```

Pass the rankfile to `mpirun`, Open MPI then binds every rank to its cores:

```bash
mpirun --rankfile $TMPDIR/rankfile -np $NSLOTS <application>
```

`$SGE_ROOT/mpi/mpich/pe_start_proc.sh` writes the host file `$TMPDIR/hostfile` on the master
host with the CPU IDs of every host, the CPUs of a rank are joined by `+`, the ranks by `,`:

```text
host1:2 binding=user:0,1
host2:1 binding=user:1
```

It sets the environment variable `HYDRA_HOST_FILE` of the job to this file. `mpirun` of MPICH and
MVAPICH reads the host file from `HYDRA_HOST_FILE` and binds every rank to its CPUs without
further options:

```bash
mpirun -np $NSLOTS <application>
```

The script gets the topology string of every host with `qhost -F m_topology`, so the master
host of the job has to be a submit host. See below how it converts the cores into CPU IDs.

### Binding with bind_rank.sh

`$SGE_ROOT/mpi/bind_rank.sh` binds the rank it starts to its share of the CPUs in
`SGE_BINDING_CPUSET`. It sorts the CPUs by socket and core and splits them evenly among the ranks
on the host, in the order of the local rank which the MPI implementation sets for every rank.
It binds with `taskset`, so it works on Linux only.

Start the ranks with `bind_rank.sh` in front of the application:

```bash
mpirun <options> -np $NSLOTS $SGE_ROOT/mpi/bind_rank.sh <application> [<arguments>]
```

The MPI implementation must not bind the ranks itself, and every rank must get the environment
of the task on its own host. The MPI implementations based on Hydra (MPICH, MVAPICH, Intel MPI)
pass the environment of `mpirun` to all ranks by default, so the ranks on the other hosts would
see `SGE_BINDING_CPUSET` of the master host. With `-genvnone` the ranks get the environment of
the task started with `qrsh -inherit` on their host, which contains the job environment as well.

| MPI implementation | mpirun options                     |
|--------------------|------------------------------------|
| Open MPI           | `--bind-to none`                   |
| MPICH, MVAPICH     | `-genvnone`                        |
| Intel MPI          | `-genvnone -genv I_MPI_PIN 0`      |

With the `start_proc_args` script of `mpich.pe` or `mvapich.pe`, unset `HYDRA_HOST_FILE` in the
job script before calling `mpirun`, so that only `bind_rank.sh` binds the ranks.

Set `BIND_RANK_VERBOSE=1` in the job environment to have every rank print its binding to stderr.

### Binding Intel MPI with the pe_hostfile

Intel MPI does not take a binding in the host file. The job script can start the ranks of every
host in an own section and pass the CPUs of every rank as hex mask in `I_MPI_PIN_DOMAIN`:

```bash
mpirun -genvnone -n 2 -host host1 -env I_MPI_PIN_DOMAIN [0x1,0x2] <application> : \
                 -n 1 -host host2 -env I_MPI_PIN_DOMAIN [0x2] <application>
```

### CPU IDs of the Granted Cores

MPICH, MVAPICH and Intel MPI need CPU IDs instead of socket and core IDs. The topology string of
a host in its load value `m_topology` (`qhost -F m_topology`) shows the order of the sockets,
cores and threads. Counting the threads of the cores in this order, or the cores without threads,
gives the CPU IDs on hosts where the operating system numbers the CPUs in that order. On hosts
which number the threads of a core differently, e.g. with the first threads of all cores first,
check the CPU IDs with `SGE_BINDING_CPUSET` of a task on the host.

## Examples

In the `examples` directory you will find an example of a MPI job (written in the C language)
as well as a job script and a template for a checkpointing environment.
The MPI test application comes with its own Readme.md file, which describes how to build and run it.

## intel-mpi

The [Intel MPI Library](https://www.intel.com/content/www/us/en/developer/tools/oneapi/mpi-library.html) is
Intel's implementation of the Message Passing Interface (MPI) standard. It is
a high-performance, low-latency implementation of MPI that is optimized for
Intel architectures. The Intel MPI Library is part of the Intel oneAPI
toolkit, which provides a comprehensive set of tools and libraries for
developing high-performance applications.

Install the parallel environment for Intel MPI and add it to a queue with the following commands:

```bash
qconf -Ap $SGE_ROOT/mpi/intel-mpi/intel-mpi.pe
qconf -aattr queue pe_list intel-mpi.pe <queue_name>
```

Beginning with version 2021.19, the Intel MPI Library no longer contains libfabric, which it
needs to communicate between hosts. libfabric is a separate component of the oneAPI
installation. Jobs which run on more than one host fail in `MPI_Init` with the message
`failed to load libfabric.so.1` unless the job environment contains the libfabric settings.
Set up the environment in the job script, for example by sourcing the `setvars.sh` script of
the oneAPI installation, or the `env/vars.sh` scripts of both the MPI and the libfabric
component:

```bash
. <oneapi_dir>/mpi/latest/env/vars.sh
. <oneapi_dir>/libfabric/latest/env/vars.sh
```

## mpich
The [MPICH](https://www.mpich.org/) implementation of the Message Passing Interface (MPI) standard is a high-performance,
open-source implementation of the MPI standard. It is designed to be portable and efficient, and it is widely used in high-performance computing (HPC) environments.
MPICH is the reference implementation of the MPI standard and serves as a foundation for many other MPI implementations.
MPICH is designed to be highly portable and can run on a wide range of platforms, including clusters, supercomputers, and cloud environments. It supports various network interconnects, including Ethernet, InfiniBand, and shared memory.

The `mpich` directory contains a PE template and a build script which can be used to build and install arbitrary versions of MPICH. Modify the build script, especially the options passed to `configure`, to suit your needs. The build script will download the source code, build it, and install it in the specified directory.

To install the parallel environment for MPICH and add it to a queue, use the following commands:

```bash
qconf -Ap $SGE_ROOT/mpi/mpich/mpich.pe
qconf -aattr queue pe_list mpich.pe <queue_name>
```

`mpirun` of MPICH is not one of the ranks, it starts a proxy on every host of the job, also on
the master host. When it does not recognize the master host as local, e.g. because the
`pe_hostfile` contains fully qualified host names, it starts this proxy with `qrsh -inherit`.
Therefore the template sets `job_is_first_task` to FALSE: the job script does not use one of the
slots the job got on the master host, and the proxy can be started there. Parallel environments
which were added from older templates get this setting with:

```bash
qconf -mattr pe job_is_first_task FALSE mpich.pe
```

## mvapich

The [MVAPICH](https://mvapich.cse.ohio-state.edu/) implementation of the Message Passing Interface (MPI) standard is a high-performance,
open-source implementation of the MPI standard. It is designed to be portable and efficient, and it is widely used in high-performance computing (HPC) environments.
MVAPICH is based on the MPICH implementation and is optimized for high-performance networks, such as InfiniBand and Omni-Path. It provides support for both shared memory and distributed memory programming models, making it suitable for a wide range of applications.

The `mvapich` directory contains a PE template and a build script which can be used to build and install arbitrary versions of MVAPICH. Modify the build script, especially the options passed to `configure`, to suit your needs. The build script will download the source code, build it, and install it in the specified directory.

To install the parallel environment for MVAPICH and add it to a queue, use the following commands:

```bash
qconf -Ap $SGE_ROOT/mpi/mvapich/mvapich.pe
qconf -aattr queue pe_list mvapich.pe <queue_name>
```

`mpirun` of MVAPICH is not one of the ranks, it starts a proxy on every host of the job, also on
the master host. When it does not recognize the master host as local, e.g. because the
`pe_hostfile` contains fully qualified host names, it starts this proxy with `qrsh -inherit`.
Therefore the template sets `job_is_first_task` to FALSE: the job script does not use one of the
slots the job got on the master host, and the proxy can be started there. Parallel environments
which were added from older templates get this setting with:

```bash
qconf -mattr pe job_is_first_task FALSE mvapich.pe
```

## openmpi

The [Open MPI](https://www.open-mpi.org/) implementation of the Message Passing Interface (MPI) standard is a high-performance,
open-source implementation of the MPI standard. It is designed to be portable and efficient, and it is widely used in high-performance computing (HPC) environments.
Open MPI is a collaborative project that combines the efforts of several research and academic institutions, as well as commercial vendors. It is designed to be modular and extensible, allowing users to customize the implementation for their specific needs. Open MPI supports a wide range of network interconnects, including Ethernet, InfiniBand, and shared memory, making it suitable for various computing environments.

The `openmpi` directory contains a PE template and a build script which can be used to build and install arbitrary versions of Open MPI. Modify the build script, especially the options passed to `configure`, to suit your needs. The build script will download the source code, build it, and install it in the specified directory.

To install the parallel environment for Open MPI and add it to a queue, use the following commands:

```bash
qconf -Ap $SGE_ROOT/mpi/openmpi/openmpi.pe
qconf -aattr queue pe_list openmpi.pe <queue_name>
```

To run Open MPI from an Apptainer container image, see `$SGE_ROOT/containerruntimes/apptainer/README.md`.


## ssh-wrapper

The `ssh-wrapper` is a script that replaces the `ssh` command with a wrapper that uses the `qrsh -inherit` command instead. This allows for tight integration of parallel jobs with Cluster Scheduler, ensuring that the parallel tasks are accounted and resource limits are enforced.

Use it for applications which are not integrated with Cluster Scheduler and which start tasks on remote hosts using `ssh`.

To install the parallel environment for the `ssh-wrapper` and add it to a queue, use the following commands:

```bash
qconf -Ap $SGE_ROOT/mpi/ssh-wrapper/ssh-wrapper.pe
qconf -aattr queue pe_list ssh-wrapper.pe <queue_name>
```


