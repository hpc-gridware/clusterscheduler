# Multi-node MPI jobs in Apptainer containers

The user names an image and an `mpirun` command. Cluster Scheduler starts the job in the image, and
everything Open MPI starts on the other nodes runs in the same image. Open MPI is only needed in the
image, not on the hosts. The job is tightly integrated: limits, accounting and `qdel` cover all nodes.

```sh
qsub -l container -pe openmpi.pe 6 -par 2 -bamount 1 -bunit C -cwd -j y \
     -v OCS_IMAGE=/shared/images/openmpi5.sif -b y mpirun my_program
```

| File | Content |
|---|---|
| `setup-container-queue.sh` | adds the queue `container.q` |
| `container_starter.sh` | the `starter_method` of that queue |
| `container_job.sh` | job script for the queue |
| `gpu_env.sh` | selects the granted GPUs, used by the starter method |
| `pytorch_job.sh`, `train.py` | PyTorch on several nodes with GPUs |
| `mpi_qrsh.sh` | job script without the queue, tightly integrated |
| `mpi_ssh.sh` | job script for images in which `qrsh` does not work, loosely integrated |
| `host_env.sh` | makes the `qrsh` of the cluster work in a container, used by the files above |
| `openmpi4.def`, `openmpi5.def` | image recipes for Open MPI 4.1 and 5.0 |
| `pytorch-rocm.def` | image recipe for PyTorch on AMD GPUs |

## Setup (administrator)

1. Install [Apptainer](https://apptainer.org) on every execution host. Its standard package needs
   user namespaces (`sysctl user.max_user_namespaces` greater than 0).
2. As a manager, add the queue:

   ```sh
   $SGE_ROOT/containerruntimes/apptainer/setup-container-queue.sh
   ```

   `container.q` is a copy of `all.q`; name another queue as argument if that fits better. The script
   also adds the PE `openmpi.pe` and the resource `container` if they do not exist. Existing objects
   are not changed.

The resource `container` is defined as FORCED. Only jobs with `-l container` run in `container.q`,
other jobs stay out.

Known problem in 9.1.9 (CS-3735): when identical parallel jobs start at the same time, some of them can get
a queue which does not fit them. Name the queue to avoid this: `-l container -q container.q` for container
jobs, `-q all.q` (or your queue) for other parallel jobs.

`container.q` has its own slots, next to those of the other queues. To keep all queues together from
overloading a host, limit its slots: `qconf -mattr exechost complex_values slots=<cores> <host>`.

An update of Cluster Scheduler replaces the files in this directory. For own changes, copy
`container_starter.sh` to another directory and set the copy as `starter_method` of `container.q`.

Undo (the last two only if nothing else uses them):

```sh
qconf -dq container.q
qconf -dce container
qconf -dp openmpi.pe
```

## Jobs (user)

The image and the working directory must be on storage which all nodes share.

- `-pe openmpi.pe 6 -par 2` starts 6 processes, 2 per node.
- `-bamount 1 -bunit C` gives each process its own core. Without it, two Open MPI jobs on one node can
  bind their processes to the same cores.
- As a script: copy and edit `container_job.sh`. The whole script runs in the image. Write the full path
  of the image, `$HOME` is not expanded in `#$` lines.
- Jobs without MPI work as well: leave out the options `-pe`, `-par`, `-bamount` and `-bunit`.
- For a shell in the image: `qrsh -pty y -l container -cwd -v OCS_IMAGE=/shared/images/openmpi5.sif bash`.
  A `qrsh` without a command and `qlogin` give a shell on the host, not in the image.
- The container sees the working directory, and what Apptainer always adds, for example the home
  directory. For more directories:

  ```sh
  export OCS_BIND=/data,/scratch
  qsub -l container -v OCS_IMAGE=/shared/images/openmpi5.sif -v OCS_BIND ...
  ```

- Paths of images and directories must not contain spaces, commas or colons.

To check that a job uses all nodes, run `mpirun hostname`, and after the job `qacct -j <job_id>`: it shows
a record for each node.

## Images

The image needs Open MPI 4 or 5. In the container queue it does not matter if it was built with Grid
Engine support, the starter method gives Open MPI the nodes of the job. `mpi_qrsh.sh` needs that support,
this command must then print a line:

```sh
apptainer exec my.sif ompi_info | grep gridengine
```

The Open MPI packages of Ubuntu 24.04 have it. Own builds need `configure --with-sge`. To build an image
with a recipe:

```sh
apptainer build openmpi5.sif $SGE_ROOT/containerruntimes/apptainer/openmpi5.def
```

If the cluster uses MUNGE or TLS, the image gets the MUNGE and OpenSSL libraries of the host. The image
must therefore not be much older than the operating system of the hosts. With Rocky Linux 9 hosts, images
based on Ubuntu 22.04 and 24.04, Debian 12, Rocky Linux 9 and openSUSE Leap 15.6 work. Ubuntu 20.04,
Rocky Linux 8 and Alpine do not, use `mpi_ssh.sh` for them.

## GPUs

A job requests GPUs per process. With 4 processes on 2 nodes this gives 2 GPUs on each node:

```sh
qsub -l container -l NVIDIA_GPUS=1 -pe openmpi.pe 4 -par 2 -cwd -j y \
     -v OCS_IMAGE=/shared/images/pytorch.sif -b y mpirun --bind-to none my_gpu_program
```

On every node the starter method lends the GPU driver of the host to the image and selects the GPUs which
the scheduler granted there:

| Resource | Variable | Apptainer |
|---|---|---|
| `NVIDIA_GPUS` | `CUDA_VISIBLE_DEVICES` | as with `--nv` |
| `AMD_GPUS` | `ROCR_VISIBLE_DEVICES` | as with `--rocm` |

- All processes of a job on one node see all GPUs of the job on this node, numbered from 0. PyTorch and most
  MPI programs choose by the local rank (`OMPI_COMM_WORLD_LOCAL_RANK`).
- The variables are a hint for the program. Only device isolation prevents the use of other GPUs, see the
  chapter about GPUs in the Admin Guide.
- `nvidia-smi` in the container ignores the variable and lists all GPUs of the host.
- Tested with NVIDIA GPUs on two nodes: the unmodified images `nvcr.io/nvidia/pytorch:25.08-py3` and
  `nvcr.io/hpc/lammps:patch_15Jun2023`. AMD GPUs are supported, but have not been tested with real hardware yet.
- No core binding for GPU jobs: the scheduler does not select cores close to the granted GPU, so the cores could be
  on another NUMA node. Leave out `-bamount` and `-bunit`, and use `mpirun --bind-to none`, because Open MPI binds
  processes to cores by default.
- PyTorch: copy `pytorch_job.sh` and `train.py`, and edit the name of the image.

**Setup (administrator):** the hosts need the GPU driver and the resource maps `NVIDIA_GPUS` or `AMD_GPUS`,
which `qgpu` creates. The ids must be the numbers of the GPUs (0, 1, ...). `container.q` must include the
GPU hosts. If the resource maps have other names, set these in `$SGE_ROOT/$SGE_CELL/common/container_gpu.conf`:

```sh
nvidia_rsmap=gpu
amd_rsmap=amdgpu
```

The qgpu prolog runs on the first node of a job only. It is not needed to select GPUs in the container
queue, but for GPU accounting and health checks on that node.

## Without the container queue

Copy `mpi_qrsh.sh` or `mpi_ssh.sh` and edit the two lines at the top. They run in ordinary queues, which
need the PE:

```sh
qconf -aattr queue pe_list openmpi.pe all.q
```

They do not select GPUs.

`mpi_ssh.sh` works with any image that has Open MPI and an ssh client, but limits and accounting cover
only the first node, and `qdel` may leave processes on the others. It needs ssh without password between
the nodes, and their host keys in `~/.ssh/known_hosts` of the user.

## Problems

| Message or symptom | Cause and solution |
|---|---|
| job stays pending | `-l container` is missing together with `-q container.q` |
| `container queue: submit with -v OCS_IMAGE=...` | variable missing, or the image is not readable on that node |
| `GLIBC_... not found` | the image is too old for the libraries of the host: newer image, or `mpi_ssh.sh` |
| `can't open shared library libmunge.so.2` | the library is missing on the host, or the image has no glibc (Alpine) |
| only one record in `qacct` | the job used one node only, or ssh: use the container queue, or an image whose Open MPI has Grid Engine support |
| program finds no GPU | GPU not requested, no driver on the host, or the resource map has another name (`container_gpu.conf`) |
| `the ids of ... must be numbers` | the resource map has ids like `gpu0`, use the numbers of the GPUs |
| `request either ... or ..., not both` | a job can use NVIDIA or AMD GPUs, not both |
| programs not found on the other nodes | pass the environment: `mpirun -x PATH -x LD_LIBRARY_PATH ...` |
| processes left after `qdel` | seen on hosts without systemd |
| image build fails with `install: cannot stat` | do not build in `/tmp` in a recipe, it is the `/tmp` of the host |
