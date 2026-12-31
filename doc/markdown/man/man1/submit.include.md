# NAME

`qsub` - submit a batch job to xxQS_NAMExx.

`qsh` - submit an interactive X-windows session to xxQS_NAMExx.

`qlogin` - submit an interactive login session to xxQS_NAMExx.

`qrsh` - submit an interactive remote shell session to xxQS_NAMExx.

`qalter` - modify a pending or running batch job of xxQS_NAMExx.

`qresub` - submit a copy of an existing xxQS_NAMExx job.

# SYNTAX

`qsub` \[ *options* \] \[ *command* \[ *command_args* \] \| \-\- \[ *command_args* \]\]

`qsh` \[ *options* \] \[ \-\- *xterm_args* \]

`qlogin` \[ *options* \]

`qrsh` \[ *options* \] \[ *command* \[ *command_args* \]\]

`qalter` \[ *options* \] *wc_job_range_list* \[ \-\- \[ *command_args* \]\]

`qalter` \[ *options* \] `-u` *user_list* \| -`uall` \[ \-\- \[ *command_args* \]\]

`qresub` \[ *options* \] *job_id_list*

# DESCRIPTION

`qsub` submits batch jobs to the xxQS_NAMExx queuing system. xxQS_NAMExx supports single- and multiple-node jobs. 
*Command* can be a path to a binary or a script (see `-b` below) which contains the commands to be run by the job 
using a shell (for example, sh(1) or csh(1)). Arguments to the command are given as *command_args* to `qsub`. If
*command* is handled as a script then it is possible to embed flags in the script. If the first two characters of 
a script line either match '#$' or are equal to the prefix string defined with the `-C` option described below, 
the line is parsed for embedded command flags.

`Qsh` submits an interactive X-windows session to xxQS_NAMExx. A xterm(1) is brought up from the executing machine 
with the display directed either to the X-server indicated by the DISPLAY environment variable or as specified with 
the `-display` `qsh` option. Interactive jobs are not spooled if no resource is available to execute them. They
are either dispatched to a suitable machine for execution immediately or the user submitting the job is notified by 
`qsh` that appropriate resources to execute the job are not available. *xterm_args* are passed to the xterm(1) 
executable. Note, however, that the `-e` and `-ls` xterm options do not work with `qsh`.

`qlogin` is similar to *qsh* in that it submits an interactive job to the queuing system. It does not open a xterm(1) 
window on the X display, but uses the current terminal for user I/O. By default `qlogin` carries the session over 
the xxQS_NAMExx commlib, which needs no configuration. An external transport such as `ssh` can be used instead by 
setting the *qlogin_daemon* (server-side) and *qlogin_command* (client-side) parameters in the global and local 
configuration settings of xxqs_name_sxx_conf(5); see INTERACTIVE JOBS OVER SSH under EXAMPLES below. `qlogin` is 
invoked exactly like `qsh` and its jobs can only run on INTERACTIVE queues. `qlogin` jobs can only be used if the 
xxqs_name_sxx_execd(8) is running under the root account.

`qrsh` is similar to `qlogin` in that it submits an interactive job to the queuing system. It uses the current 
terminal for user I/O. If a command is given to `qrsh` it is run on the remote host; if none is given, an 
interactive shell is started there instead. Like `qlogin`, `qrsh` carries the session over the xxQS_NAMExx commlib 
by default. The two cases are configured separately: *rsh_daemon* and *rsh_command* apply when a command is given, 
*rlogin_daemon* and *rlogin_command* when none is, both in the global and local configuration settings of 
xxqs_name_sxx_conf(5). See INTERACTIVE JOBS OVER SSH under EXAMPLES below.

As rsh(1) and ssh(1) do, `qrsh` joins the command and its arguments with blanks into one command
line and runs it with `-c` in the user's login shell on the execution host. The shell parses this
command line again: quotes are removed, variables and wildcards are expanded on the execution host,
and characters like `;`, `&&` or `>` take effect there. This also applies to tasks started with
`qrsh -inherit`. To pass the arguments to the command unchanged, use the `-noshell` option.

`qrsh` jobs can only run in INTERACTIVE queues unless the option `-now no` is used (see below). They can also only be 
run if the xxqs_name_sxx_execd(8) is running under the root account.

`qrsh` provides an additional useful feature for integrating with interactive tools providing a specific command 
shell. If the environment variable *QRSH_WRAPPER* is set when `qrsh` is invoked, the command interpreter pointed 
to by *QRSH_WRAPPER* will be executed to run `qrsh` commands instead of the users login shell or any shell specified
in the `qrsh` command-line.

`qalter` can be used to change the attributes of pending jobs. For array jobs with a mix of running and pending 
tasks (see the `-t` option below), modification with `qalter` only affects the pending tasks. `qalter` can change 
most of the characteristics of a job (see the corresponding statements in the OPTIONS section below), including those
which were defined as embedded flags in the script file (see above). Some submit options, such as the job script, 
cannot be changed with `qalter`.

`qresub` allows the user to create jobs as copies of existing pending or running jobs. The copied jobs will have 
exactly the same attributes as the ones from which they were copied, except with a new job ID and with
a cleared hold state. The only modification to the copied jobs supported by `qresub` is assignment of a new hold 
state with the `-h` option. This option can be used to first copy a job and then change its attributes via `qalter`.

Only a manager can use `qresub` on jobs submitted by another user. Regular users can only use `qresub` on their own jobs.

For `qsub`, `qsh`, `qrsh`, and `qlogin` the administrator and the user may define default request files (see 
xxqs_name_sxx_request(5)) which can contain any of the options described below. If an option in a default request 
file is understood by `qsub` and `qlogin` but not by `qsh` the option is silently ignored if `qsh` is invoked. 
Thus you can maintain shared default request files for both `qsub` and `qsh`.

A cluster wide default request file may be placed under $xxQS_NAME_Sxx_ROOT/$xxQS_NAME_Sxx_CELL/common/xxqs_name_sxx_request.
User private default request files are processed under the locations $HOME/.xxqs_name_sxx_request and 
$cwd/.xxqs_name_sxx_request. The working directory local default request file has the highest precedence,
then the home directory located file and then the cluster global file. The option arguments, the embedded script 
flags and the options in the default request files are processed in the following order:

* left to right in the script line, 
* left to right in the default request files, 
* from top to bottom of the script file (`qsub` only), 
* from top to bottom of default request files, 
* from left to right of the command line.

In other words, the command line can be used to override the embedded flags and the default request settings. 
The embedded flags, however, will override the default settings.

Note, that the `-clear` option can be used to discard any previous settings at any time in a default request file, 
in the embedded script flags, or in a command-line option. It is, however, not available with `qalter`.

The options described below can be requested either hard or soft. By default, all requests are considered hard 
until the `-soft` option (see below) is encountered. The hard/soft status remains in effect until its counterpart 
is encountered again. If all the hard requests for a job cannot be met, the job will not be scheduled. Jobs which 
cannot be run at the present time remain spooled.

# OPTIONS

## -@ *optionfile*

Forces `qsub`, `qrsh`, `qsh`, or `qlogin` to use the options contained in *optionfile*. The indicated file may 
contain all valid options. Comment lines must start with a "#" sign.

## -a *date_time*

Available for `qsub` and `qalter` only.

Defines or redefines the time and date at which a job is eligible for execution. *Date_time* conforms to 

    [[CC]]YY]MMDDhhmm[.SS]

For the details, please see *date_time* in: xxqs_name_sxx_types(1).

If this option is used with `qsub` then a parameter named *a* and the value in the format CCYYMMDDhhmm.SS will be 
passed to the defined JSV instances (see `-jsv` option below or find more information concerning JSV in 
xxqs_name_sxx_jsv(1))

## -ac *variable*\[=*value*\],...

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Adds the given name/value pair(s) to the job's context. *Value* may be omitted. xxQS_NAMExx appends the given 
argument to the list of context variables for the job. Multiple `-ac`, `-dc`, and `-sc` options may be given. 
The order is important here.

Names and values of context variables must not contain a line break; such a job is rejected, and so is a `qalter`
request that would add one. Backslashes and other characters are kept as they are.

The outcome of the evaluation of all `-ac`, `-dc`, and `-sc` is passed to defined JSV instances as parameter with the 
name *ac*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

`qlater` allows changing this option even while the job executes.

## -ar *ar_id*  

Available for `qsub`, `qalter`, `qrsh`, `qsh`, or `qlogin` only.

Assigns the submitted job to be a part of an existing Advance Reservation. The complete list of existing 
Advance Reservations can be obtained using the qrstat(1) command.

Note that the `-ar` option adds implicitly the `-w e` option if not otherwise requested.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*ar*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -A *account_string*

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Identifies the account to which the resource consumption of the job should be charged. The *account_string* should 
conform to the *name* definition in xxqs_name_sxx_types(1) . In the absence of this parameter xxQS_NAMExx will place 
the default account string "ocs" in the accounting record of the job.

`qalter` allows changing this option even while the job executes.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*A*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -bamount *binding_amount*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, and `qalter` only.

Specifies the number of binding units to be bound to each parallel task or  
job/task *slot* or *host*.

A value of `0` (default) means no binding is requested and allows `qalter` to
remove any existing binding request. The default corresponds to the legacy
behavior of no CPU binding. Negative values are not permitted.  

Whether *slot* (default) or *host* binding applies can be controlled with  
the `-btype` option.  The unit type (default `C`) can be specified using  
the `-bunit` option.

    qsub -bamount 2 job.sh

The job requests 2 binding units (here 2 CPU cores) for the job.  This is  
meaningful if `job.sh` starts two processes or threads that can run  
concurrently.

    qsub -pe mpi 8 -bamount 2 -bunit T job.sh

The job requests 8 slots in the parallel environment *mpi*.  Each slot  
will be bound to 2 hardware threads per slot/task.

    qsub -pe mpi_8 16 -bamount 1 -bunit X -btype host job.sh

Assume that the *mpi_8* PE specifies a fixed allocation rule of 8 so that  
the 16 parallel tasks are distributed across two hosts.  In this case,  
the job is split into two task groups with 8 tasks each.  Each task group  
requests one binding unit of type `X` per host, meaning that each group is  
bound to one Die (within a single NUMA node).

All *`-b...`* switches, including `-bamount`, can be
modified dynamically through the JSV interface to adapt job placement
policy without user intervention. (see `-jsv` option below or find more
information concerning JSV in xxqs_name_sxx_jsv(1))

If a server JSV script is present, all attempts to modify binding-specific parameters using 
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -binstance *instance*

The -binstance switch defines the binding instance that realizes core binding on a machine.
Jobs can identify the selected binding method by evaluating the environment variable 
SGE_BINDING_INSTANCE, which is exported into the job environment and shows the name of the 
selected instance.
Additionally, the SGE_BINDING_CPUSET or SGE_BINDING_TOPOLOGY variables are set that show
a CPU mask (as hexadecimal string) or a topology string representing the actual binding 
of the job. Lower case letters in the topology string indicate that the corresponding units are 
reserved for this job.

Instances:

* set — Binding is applied by the Cluster Scheduler using the operating system’s native mechanism (usually HWLOC)
* env — Binding is user-defined; the scheduler provides binding information in GCS_BINDING_CPUSET and SGE_BINDING_TOPOLOGY, but no binding is performed automatically.
* pe — Binding is MPI-defined; binding data is written to the fourth column of the pe_hostfile as socket:core\[,socket:core...\], with numbering starting at 0 (e.g. 0:0,0:1 = cores 0 and 1 on socket 0). Depending on the MPI implementation, this additional column may be evaluated automatically to perform binding. Some MPI runtimes require additional switches, environment variables, or conversion of the socket/core format for use via runtime options or a rankfile mechanism. Consult your MPI documentation for details.

All *`-b...`* switches, including `-binstance`, can be modified dynamically
through the JSV interface to adapt job placement policy without user
intervention. (see `-jsv` option below or find more information concerning
JSV in xxqs_name_sxx_jsv(1)).

If a server JSV script is present, all attempts to modify binding-specific parameters using
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -btype *binding_type*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, and `qalter` only.

Defines the *binding target* that determines the granularity at which
binding is applied.  This specifies whether the requested binding amount
and unit type apply per *slot* (default) or per *host*.

**slot**  
Binding is applied individually to each job slot or task.  Each slot
receives the number of binding units specified by `-bamount`.  This mode
is suitable for loosely coupled or independent workloads, where tasks do
not need to share cache or memory locality and isolation between slots is
preferred.

**host**  
Binding is applied per host.  All tasks assigned to the same host share
the same binding region.  This mode is typically used for tightly coupled
applications that benefit from shared cache and NUMA locality, since all
tasks on the host remain within one die or NUMA node.  Host binding
minimizes inter-task communication latency and improves cache sharing
within a NUMA region.

When *host* binding is used with a parallel environment, the binding amount
applies per host, not per slot.  

Example — per-slot binding:

    qsub -bamount 2 -btype slot -bunit C job.sh

Each task or slot is bound to two CPU cores.

Example — per-host binding:

    qsub -pe mpi 16 -bamount 1 -bunit X -btype host job.sh

All slots scheduled on a given host share one binding unit of type `X`,
typically representing one Die or NUMA region.  This placement is well
suited for tightly coupled MPI or hybrid jobs that exchange data
frequently.

Choosing *host* binding may, however, reduce scheduling flexibility.
Host-level binding usually requests larger units such as Dies or Sockets
(`-bunit X` or `-bunit S`).  These allocations can be more difficult for
the scheduler to place when resources are fragmented, leading to longer
queue times.  In contrast, slot-level binding with smaller units such as
Cores or Threads (`-bunit C` or `-bunit T`) fits more easily into partial
host resources but provides less cache locality.

All *`-b...`* switches, including `-btype`, can be
modified dynamically through the JSV interface to adapt job placement
policy without user intervention. (see `-jsv` option below or find more
information concerning JSV in xxqs_name_sxx_jsv(1))

If a server JSV script is present, all attempts to modify binding-specific parameters using
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -bunit *binding_unit*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, and `qalter` only.

Specifies the hardware topology level on which CPU binding is performed.
Each binding unit defines the physical entity that one *binding amount*
(`-bamount`) represents.  OCS and GCS distinguish between **performance**
(power) and **efficiency** domains on hybrid systems.  Efficiency units
are prefixed with **E** (for example, `ET`, `E`, `ES`, `EX`, `EY`, `EN`).

Hardware-based units (`T`, `C`, `S`) and their efficiency counterparts
(`ET`, `E`, `ES`) are available in **both OCS and GCS**.  Cache and
memory-domain units (`X`, `Y`, `N`) and their efficiency variants (`EX`,
`EY`, `EN`) are **available in GCS only**.  The default binding unit is `C`
(core).  

**T / ET — Hardware thread**  
Represents one logical hardware thread.  `T` refers to a performance
thread, while `ET` denotes an efficiency-thread context.  Useful for
fine-grained parallelism or oversubscription testing on SMT systems.

**C / E — Core**  
Represents one CPU core.  `C` binds to a performance core; `E` targets an
efficiency core.  This is the default binding unit when none is specified
(with `C`).  Appropriate for general-purpose applications that use one
process per core.

**X / EX — Second-level cache domain**  
Represents a group of cores sharing an L2 cache.  On some hardware this
may coincide with a die or a core cluster.  `X` selects a performance L2
domain, `EX` its efficiency counterpart.  Provides high data locality.
Available in GCS only.

**Y / EY — Third-level cache domain**  
Represents a group of cores sharing an L3 cache.  Depending on processor
design, this domain may correspond to a die or socket.  `Y` denotes a
performance L3 region, and `EY` an efficiency L3 region.  Available in
GCS only.

**S / ES — Socket**  
Represents a full processor socket (package).  `S` binds to a performance
socket, `ES` to an efficiency socket.  Suitable for applications using
shared memory across all cores within a package.  Available in OCS and
GCS.

**N / EN — NUMA node**  
Represents a complete NUMA memory domain.  `N` binds to a performance
NUMA node, while `EN` refers to an efficiency NUMA region.  Ensures that
all threads of a task operate within one memory locality domain.  Available
in GCS only.

If a job requests a memory or cache domain unit and the execution host
does not report that unit type, a fallback unit is selected according to
the following mappings.

**CX — All power cores sharing a third-level cache**  
Fallback: **CS — Power cores of a socket**

**EX — All efficiency cores sharing a third-level cache**  
Fallback: **ES — Efficiency cores of a socket**

**CY — All power cores sharing a second-level cache**  
Fallback: **C — Power core**

**EY — All efficiency cores sharing a second-level cache**  
Fallback: **E — Efficiency core**

**CN / N — All power cores of one NUMA node**  
(usually one socket or multiple sockets forming a NUMA node)  
Fallback: **CS — Power cores of a socket**

**EN — All efficiency cores of one NUMA node**  
Fallback: **ES — Efficiency cores of a socket**

The scheduler applies these fallbacks only when the requested unit class is
not present in the host’s reported topology.  When a fallback is used, the
binding region is derived from the nearest coarser hardware domain that is
available on the host.

The product will **never exchange performance and efficiency requests**.
If a job requests an efficiency unit (for example, `E`, `EX`, `EN`) and no
efficiency resources are reported by the host, the job remains pending.
The same rule applies in reverse: a request for performance units will not
be satisfied with efficiency units.

All *`-b...`* switches, including `-bunit`, can be modified dynamically
through the JSV interface to adapt job placement policy without user
intervention. (see `-jsv` option below or find more information concerning
JSV in xxqs_name_sxx_jsv(1))

If a server JSV script is present, all attempts to modify binding-specific parameters using
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -bfilter *filter_expression*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, and `qalter` only.

Selects which binding units are **eligible** before ordering and placement
are applied.  The filter is evaluated after topology discovery and global
policy filters, and before sorting (`-bsort`) and range selection
(`-bstart`, `-bstop`).  Only units that pass this filter are considered for
binding.

The *filter_expression* is a **topology string**.  Unit tokens in this
string must be written **lowercase** to denote unit classes that are **not
available** for scheduling on the host (and are therefore excluded).  By
convention, **uppercase** unit tokens indicate the unit classes that are
available or eligible after topology discovery and policy filtering.

In heterogeneous clusters, the specified filter must match the topology of
the potential target host.  A mismatch between the filter expression and
the host’s topology prevents the job from being scheduled on that host.  A
filter expression that excludes all eligible units results in the job
remaining pending until suitable resources become available.

Filter out the first core of each socket on dual-socket, quad-core hosts:

    qsub -bunit C -bfilter "ScCCCScCCC" -bamount 1 job.sh

Here, the topology string models two sockets (`S … S …`), each with four
cores.  Lowercase `c` marks the first core on each socket as **not
available** for scheduling, while uppercase `C` marks the remaining three
cores as **eligible**.  Hosts whose topology does not match this pattern
will not be considered for scheduling.

Please note that there are also filter options that can be set
cluster-wide in the global configuration (`xxqs_name_sxx_conf(5)`).
If a global binding filter is configured, the binding filter specified
with this option will be applied **in addition to** the global filter.

All *`-b...`* switches, including `-bfilter`, can be modified dynamically
through the JSV interface to adapt job placement policy without user
intervention. (see `-jsv` option below or find more information concerning
JSV in xxqs_name_sxx_jsv(1))

If a server JSV script is present, all attempts to modify binding-specific parameters using
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -bsort *binding_sort_order*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, and `qalter` only.

Defines how **eligible binding units** (after `-bfilter`) are **ordered**
before assignment.

The *binding_sort_order* is a **string of unit letters** that specifies
which topology levels to sort and in which precedence.  Valid letters are
`S`, `C`, `E`, `X`, `Y`, and `N` (availability depends on product and host
topology).  **Letters not present on a host are ignored.**

Sorting semantics:

- **Uppercase** letters move the **least-loaded** units **to the front** for
  that node type.
- **Lowercase** letters move **already-utilized** units **to the front**,
  allowing jobs to fill partially used resources first.

Sorting is applied **once per job** when a host is first examined.  It is
performed **per specified node type** and **in the order** the letters
appear in the string (left-to-right).  Node types **omitted** from the
string are **not re-ordered**.  When multiple node types are listed,
sorting is applied hierarchically in the specified order.  If none of the
listed node types exist on a host, sorting is skipped and the original
topology order is used.  For PE jobs, the scheduler does not re-sort after
some tasks have been placed.

If `-bsort` is not given, the reported hardware topology order is used
(usually as provided by HWLOC).

Prefer **free sockets first**, then cores within those sockets:

    qsub -bsort "SC" ...

Here `S` orders sockets by least load; `C` then orders cores within each
socket by least load.  Multiple subsequent jobs submitted with this
pattern will be distributed across sockets first and then across cores
within those sockets.

Prefer **filling partially used sockets first**, then cores:

    qsub -bsort "sC" ...

Lowercase `s` prioritizes sockets already in use, helping to keep other
sockets completely free.  `C` then orders cores within those sockets by
least load.  As a consequence, sockets are filled up while cores within
those sockets are used in least-loaded order.

In GCS, where cache and memory domains are supported, more complex sorting
patterns are possible.  For example, to prefer filling partially used L3
cache domains first, then sockets, then cores:

    qsub -bsort "nSyC" ...

Here `n` prioritizes partially used NUMA nodes, `S` sorts sockets within
those nodes by least load, and `y` then orders L3 cache domains and cores
within each socket according to utilization.  The selected ordering defines
how subsequent binding decisions (`-bstart`, `-bstop`) traverse the
topology.

The options `-bsort`, `-bstart`, and `-bstop` define the **fill-up
patterns** that determine how jobs occupy resources within a host and
across a cluster.  Together they describe the sequence and locality in
which binding units are selected and can therefore be used to implement
various **cluster-level optimization strategies**.

These switches are particularly relevant when combined with global
policies or site-specific JSV (Job Submission Verifier) rules.  Because
they directly influence the physical distribution of load, they may be
adjusted or overridden by JSV scripts to enforce consistent cluster-wide
placement behavior.

Typical use cases described in the documentation include:

- **Energy- and Power-Aware Scheduling**
- **Thermal and Power-Density Balancing**
- **Cache Entitlement Optimization**
- **License- and Cost-Aware Scheduling**
- **Memory-Bandwidth & NUMA Balancing**

All *`-b...`* switches, including `-bsort`, can be modified dynamically
through the **JSV interface** to adapt job placement policy without user
intervention (see the `-jsv` option below or refer to
`xxqs_name_sxx_jsv(1)` for more information).

If a server JSV script is present, all attempts to modify binding-specific parameters using
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -bstart *unit*, -bstop *unit*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, and `qalter` only.

Specifies the **first** (`-bstart`) and **last** (`-bstop`) unit
within a topology string that is used to determine the range of topology
nodes available for binding decisions.

Before applying the start/stop window, the topology string is filtered
(using `-bfilter`, if specified) and sorted (using `-bsort`, if specified).

Valid values for *unit* are the letters used for nodes in topology
strings.  The letters can be written in either **uppercase** or
**lowercase** form.  Uppercase letters denote nodes that are **completely
unutilized**, whereas lowercase letters refer to nodes that are **partially
or fully utilized**.  Both OCS and GCS support `S`, `C`, and `E`.  GCS
additionally supports the memory and cache domain units `N`, `X`, and `Y`.

`-bstart` specifies the **first node** within the filtered and sorted
topology string where binding begins.  `-bstop` defines the **first node
after the start position** where binding must end.  The stop unit itself is
not part of the binding range.  If multiple occurrences of the start or
stop unit exist, only the first matching pair is used.

If `-bstart` is omitted, the starting point defaults to the **beginning of
the topology string**.  If `-bstop` is omitted, the implicit end is the
**end of the topology string**.

Binding can occur only **within the defined range** and only if enough
`-bunit` units are available in that range to satisfy the requested
`-bamount`.

Assume the following **unsorted** topology string (mixed utilization):

    NSCCccSCCCCSCCCCSCcCC

Uppercase letters denote **unutilized**, lowercase letters are in use.
This means that two sockets have some utilized cores.

After sorting sockets by utilization the topology looks as follows:

    -bsort S   →   NSCCCCSCCCCSCcCCSCCss

Applying a start/stop window (shown with brackets):

    -bstart S -bstop s   →   N[SCCCCSCCCC]SCcCCSCCss

selects all nodes between the first `S` and the following first partially
used socket.

Reversing the range:

    -bstart s -bstop S   →   NSCCCCSCCCC[SCcCCSCCss]

selects the nodes from the first `s` up to the end of the topology string,
because there is no following socket that is unutilized.

All *`-b...`* switches, including `-bstart` and `-bstop`, can be modified
dynamically through the JSV interface to adapt job placement policy without
user intervention. (see `-jsv` option below or find more information
concerning JSV in xxqs_name_sxx_jsv(1))

If a server JSV script is present, all attempts to modify binding-specific parameters using
`qalter` are rejected unless the *allowed_mod* entry of *jsv_params* in the global
configuration (see xxqs_name_sxx_conf(5)) includes the entry *binding*.

## -bstrategy *strategy*

Available for `qsub`, `qrsh`, `qsh`, `qlogin`, `qalter`, and `qrsub` only.

Selects the strategy used to pick topology nodes once the topology string has been
filtered (`-bfilter`), sorted (`-bsort`) and narrowed to a window
(`-bstart` / `-bstop`).

Valid values for *strategy* are:

* `packed` — choose the nodes as closely together as the remaining topology allows.
* `NONE` — no explicit strategy; the implementation falls back to `packed`.

If the option is omitted, `packed` is used as well, so specifying it only matters
when a future strategy is to be selected explicitly.

## -binding [ *binding_instance* ] *binding_strategy*

Not available anymore. Use the following options instead: `-bunit`, `-bamount`, `-btype`, `-bfilter`, `-binstance`.
Gridware Cluster Scheduler additionally provides: `-bsort`, `-bstart`, `-bstop`.

Starting with **OCS 9.0.1** and **GCS 9.1**, CPU binding is managed directly by the scheduler.  
Binding requests are treated as **resource requirements**; jobs start only when
the requested topology region can be guaranteed.  
This approach treats CPU components such as sockets, dies, cores, threads, and memory
units (NUMA nodes and L2/L3 caches) as consumable resources managed by the scheduler.

## -b *y\[es\]* \| *n\[o\]*

Available for `qsub`, `qrsh` only. `qalter` does not allow changing this option. This option cannot be embedded 
in the script file itself.

Gives the user the possibility to indicate explicitly whether *command* should be treated as binary or script. 
If the value of `-b` is 'y', then *command* may be a binary or script. The *command* might not be accessible from 
the submission host. Nothing except the path of the *command* will be transferred from the submission host to the 
execution host. Path aliasing will be applied to the path of *command* before *command* will be executed.

If the value of `-b` is 'n' then *command* needs to be a script, and it will be handled as script. The script file 
has to be accessible by the submission host. It will be transferred to the execution host. `qsub`/`qrsh` will search 
directive prefixes within script.

`qsub` will implicitly use `-b n` whereas `qrsh` will apply the `-b y` option if nothing else is specified.

The value specified with this option will only be passed to defined JSV instances if the value is *yes*. The name of 
the parameter will be *b*. The value will be *y* also when then long form *yes* was specified during submission. 
(see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

Please note that submission of *command* as script (`-b n`) can have a significant performance impact, especially for 
short running jobs and big job scripts. Script submission adds a number of operations to the submission process: The 
job script needs to be

* parsed at client side (for special comments)
* transferred from submit client to qmaster
* spooled in qmaster
* transferred to execd at job execution
* spooled in execd
* removed from spooling both in execd and qmaster once the job is done

If job scripts are available on the execution nodes, e.g. via NFS, binary submission can be the better choice.

## -c *occasion_specifier*

Available for `qsub` and `qalter` only.

Defines or redefines whether the job should be checkpointed, and if so, under what circumstances. The specification 
of the checkpointing occasions with this option overwrites the definitions of the *when* parameter in the 
checkpointing environment (see xxqs_name_sxx_ckpt(5)) referenced by the `qsub -ckpt` switch. Possible values for
*occasion_specifier* are

* n	- no checkpoint is performed. 
* s	- checkpoint when batch server is shut down.
* m	- checkpoint at minimum CPU interval.
* x	- checkpoint when job gets suspended.
* \<interval\> - checkpoint in the specified time interval.

The minimum CPU interval is defined in the queue configuration (see xxqs_name_sxx_queue_conf(5) for details). 
\<interval\> has to be specified in the format hh:mm:ss. The maximum of \<interval\> and the queue's minimum CPU
interval is used if \<interval> is specified. This is done to ensure that a machine is not overloaded by 
checkpoints being generated too frequently.

The value specified with this option will be passed to defined JSV instances. The \<interval> will be available as 
parameter with the name *c_interval*. The character sequence specified will be available as parameter with the
name *c_occasion*. Please note that if you change *c_occasion* via JSV then the last setting of *c_interval* will 
be overwritten and vice versa. (see **-jsv** option below or find more information concerning JSV 
in xxqs_name_sxx_jsv(1))

## -ckpt *ckpt_name*

Available for `qsub` and `qalter` only.

Selects the checkpointing environment (see xxqs_name_sxx_checkpoint(5)) to be used for checkpointing the job. Also 
declares the job to be a checkpointing job.

If this option then this value will be passed to defined JSV instances as parameter with the name *ckpt*. 
(see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -clear  

Available for `qsub`, `qsh`, `qrsh`, and `qlogin` only.

Causes all elements of the job to be reset to the initial default status prior to applying any modifications 
(if any) appearing in this specific command.

## -cwd  

Available for `qsub`, `qsh`, `qrsh` and `qalter` only.

Execute the job from the current working directory. This switch will activate xxQS_NAMExx's path aliasing facility, 
if the corresponding configuration files are present (see xxqs_name_sxx_aliases(5)).

In the case of `qalter`, the previous definition of the current working directory will be overwritten if `qalter` 
is executed from a different directory than the preceding `qsub` or `qalter`. Like `qsub`, `qalter -cwd` takes the 
current working directory of the user who runs `qalter`, which is not necessarily the job owner, e.g. when a 
manager modifies the job. The directory is expressed relative to that user's `$HOME`, and the path aliases of the 
job are replaced by the ones of that user, read from the `.xxqs_name_sxx_aliases` file in the home directory of the 
user's password entry (see `-wd` below).

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect after 
a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*cwd*. The value of this parameter will be the absolute path to the current working directory. JSV scripts can 
remove the path from jobs during the verification process by setting the value of this parameter
to an empty string. As a result the job behaves as if `-cwd` was not specified during job submission. (see `-jsv` 
option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -C *prefix_string*

Available for `qsub` and `qrsh` with script submission (`-b n`).

*Prefix_string* defines the prefix that declares a directive in the job's command. The prefix is not a job attribute, 
but affects the behavior of `qsub` and `qrsh`. If *prefix* is a null string, the command will not be scanned for 
embedded directives. The directive prefix consists of two ASCII characters which, when appearing in the first 
two bytes of a script line, indicate that what follows is an xxQS_NAMExx command. The default is "#$". The user 
should be aware that changing the first delimiting character can produce unforeseen side effects. If the script 
file contains anything other than a "#" character in the first byte position of the line, the shell processor for 
the job will reject the line and may exit the job prematurely. If the `-C` option is present in the script file, 
it is ignored.

## -dc *variable*,...  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Removes the given variable(s) from the job's context. Multiple `-ac`, `-dc`, and `-sc` options may be given. 
The order is important.

`qalter` allows changing this option even while the job executes.

The outcome of the evaluation of all `-ac`, `-dc`, and `-sc` options are passed to defined JSV instances as 
parameter with the name **ac**. (see `-jsv` option below or find more information concerning JSV 
in xxqs_name_sxx_jsv(1))

## -dept *department_name*

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Specifies the department to which this job is assigned.

Usually, the department name is used to group users into a department. If a user belongs to exactly one department,
then jobs submitted by this user automatically belong to this department. If a user belongs to more than one
department, then the user can specify the department name with the `-dept` switch of the submit command,
otherwise the job will be automatically assigned to the first found department where the user belongs to.

The assignment of a job to a department is used for scheduling purposes, accounting, and it can define 
visibility of the job. Find more information about departments in xxqs_name_sxx_access\_list(1).

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*dept*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx\_jsv(1)).

## -display *display_specifier*

Available for `qsh` and `qrsh (with command)`.

Directs xterm(1) to use *display_specifier* in order to contact the X server. The *display_specifier* has to contain 
the hostname part of the display name (e.g. myhost:1). Local display names (e.g. :0) cannot be used in grid 
environments. Values set with the `-display` option overwrite settings from the submission environment and from `-v`
command line options.

If this option is specified, then this value will be passed to defined JSV instances as parameter with the name
*display*. This value will also be available in the job environment which might optionally be passed to JSV scripts. 
The variable name will be *DISPLAY*. (see `-jsv` option below or find more information concerning JSV 
in xxqs_name_sxx_jsv(1))

## -dl *date_time* 

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Specifies the deadline initiation time in 

    [[CC]YY]MMDDhhmm[.SS]

format (see `-a` option above). The deadline initiation time is the time at which a deadline job has to reach 
top priority to be able to complete within a given deadline. Before the deadline initiation time the priority 
of a deadline job will be raised steadily until it reaches the maximum as configured by the xxQS_NAMExx administrator.

This option is applicable only for users allowed to submit deadline jobs.

If this option or a corresponding value in `qmon` is specified then this value will be passed to defined JSV 
instances as parameter with the name `dl`. The format for the date_time value is CCYYMMDDhhmm.SS (see `-jsv` 
option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -e \[\[hostname\]:\]path,...  

Available for *qsub*, *qsh*, *qrsh*, *qlogin* and *qalter* only.

Defines or redefines the path used for the standard error stream of the job. For `qsh`, `qrsh` and `qlogin` only 
the standard error stream of prolog and epilog is redirected. If the *path* constitutes an absolute path name, 
the error-path attribute of the job is set to *path*, including the *hostname*. If the path name is relative, 
xxQS_NAMExx expands *path* either with the current working directory path (if the *-cwd* switch (see above) 
is also specified) or with the home directory path. If *hostname* is present, the standard error stream will be 
placed in the corresponding location only if the job runs on the specified host. If the path contains a ":" without 
a *hostname*, a leading ":" has to be specified.

As default the file name for interactive jobs is */dev/null*. For batch jobs the default file name has the form 
*<job_name>.e<job_id>* and *<job_name>.e<job_id>*. *task_id* for array job tasks (see `-t` option below).

If *path* is a directory, the standard error stream of the job will be put in this directory under the default 
file name. If the pathname contains certain pseudo environment variables, their value will be expanded at runtime 
of the job and will be used to constitute the standard error stream path name. The following pseudo environment
variables are supported currently:

* $HOME - home directory on execution machine
* $USER	- user ID of job owner
* $JOB_ID - current job ID
* $JOB_NAME	- current job name (see -N option)
* $HOSTNAME	- name of the execution host
* $TASK_ID - array job task index number

Alternatively to $HOME the tilde sign "\~" can be used as common in csh(1) or ksh(1). Note, that the "\~" sign also 
works in combination with usernames, so that "\~\<user>" expands to the home directory of \<user>. Using another 
user ID than that of the job owner requires corresponding permissions, of course.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*e*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))
   
## -hard  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Signifies that all `-q` and `-l` resource requirements following in the command line will be hard requirements 
and must be satisfied in full before a job can be scheduled. As xxQS_NAMExx scans the command line and script file 
for xxQS_NAMExx options and parameters it builds a list of resources required by a job.
All such resource requests are considered as absolutely essential for the job to commence. If the `-soft` option 
(see below) is encountered during the scan then all following resources are designated as "soft
requirements" for execution, or "nice-to-have, but not essential". If the `-hard` flag is encountered at a 
later stage of the scan, all resource requests following it once again become "essential". The `-hard` and `-soft` 
options in effect act as "toggles" during the scan.

If this option is specified then the corresponding `-q` and `-l` resource requirements will be passed to
defined JSV instances as parameter with the names *\<scope\>\_q\_hard* and *\<scope\>\_l\_hard*. \<scope\> will be 
replaced by the scope of the resource request (e.g *global*, *master* or *slave*).

Find more information in the sections describing *-q*, *-l* and *-scope*. (see *-jsv* option below or find more 
information concerning JSV in xxqs_name_sxx_jsv(1))

## -h \| -h {u\|s\|o\|n\|U\|O\|S}...  

Available for `qsub` (only `-h`), `qrsh`, `qalter` and `qresub` (hold state is removed when not set explicitly).

List of holds to place on a job, a task or some tasks of a job.

* *u* denotes a user hold.
* *s* denotes a system hold.
* *o* denotes a operator hold.
* *n* denotes no hold (requires manager privileges).

As long as any hold other than *n* is assigned to the job, the job is not eligible for execution. Holds can 
be released via `qalter` and `qrls`. In case of *qalter* this is supported by the following additional option 
specifiers for the `-h` switch:

* *U* removes a user hold.
* *S* removes a system hold.
* *O* removes a operator hold.

xxQS_NAMExx managers can assign and remove all hold types, xxQS_NAMExx operators can assign and remove user and 
operator holds, and users can only assign or remove user holds.

In the case of *qsub* only user holds can be placed on a job and thus only the first form of the option with the 
`-h` switch alone is allowed. As opposed to this, *qalter* requires the second form described above.

An alternate means to assign hold is provided by the `qhold` facility.

If the job is an array job (see the `-t` option below), all tasks specified via `-t` are affected by the 
`-h` operation simultaneously.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

If this option is specified with `qsub` then the parameter *h* with the value *u* will be
passed to the defined JSV instances indicating that the job will be in user hold after the submission finishes. 
(see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -help  

Prints a listing of all options.

## -hold_jid *wc_job_list*  

Available for `qsub`, `qrsh`, and `qalter` only. See xxqs_name_sxx_types(1). for *wc_job_list* definition.

Defines or redefines the job dependency list of the submitted job. A reference by job name or pattern is only accepted 
if the referenced job is owned by the same user as the referring job. The submitted job is not eligible for execution 
unless all jobs referenced in the comma-separated job id and/or job name list have completed. If any of the referenced
jobs exits with exit code 100, the submitted job will remain ineligible for execution.

With the help of job names or regular pattern one can specify a job dependency on multiple jobs satisfying the regular 
pattern or on all jobs with the requested name. The name dependencies are resolved at submit time and can only be 
changed via qalter. New jobs or name changes of other jobs will not be taken into account.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect after 
a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*hold_jid*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -hold_jid_ad *wc_job_list*  

Available for `qsub`, `qrsh`, and `qalter` only. See xxqs_name_sxx_types(1) for *wc_job_list* definition.

Defines or redefines the job array dependency list of the submitted job. A reference by job name or pattern is only 
accepted if the referenced job is owned by the same user as the referring job. Each sub-task of the submitted job is 
not eligible for execution unless the corresponding sub-tasks of all jobs referenced in the comma-separated job id 
and/or job name list have completed. If any array task of the referenced jobs exits with exit code 100, the dependent 
tasks of the submitted job will remain ineligible for execution.

With the help of job names or regular pattern one can specify a job dependency on multiple jobs satisfying the 
regular pattern or on all jobs with the requested name. The name dependencies are resolved at submit time and can 
only be changed via qalter. New jobs or name changes of other jobs will not be taken into account.

If either the submitted job or any job in *wc_job_list* are not array jobs with the same range of sub-tasks (see `-t` 
option below), the request list will be rejected and the job create or modify operation will error.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect after 
a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*hold_jid_ad*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -i \[\[hostname\]:\]file,...  

Available for `qsub`, and `qalter` only.

Defines or redefines the file used for the standard input stream of the job. If the *file* constitutes an absolute 
filename, the input-path attribute of the job is set to *path*, including the *hostname*. If the path name is 
relative, xxQS_NAMExx expands *path* either with the current working directory path (if the `-cwd` switch (see above) 
is also specified) or with the home directory path. If *hostname* is present, the standard input stream will be placed 
in the corresponding location only if the job runs on the specified host. If the path contains a ":" without a 
*hostname*, a leading ":" has to be specified.

By default, /dev/null is the input stream for the job.

It is possible to use certain pseudo variables, whose values will be expanded at runtime of the job and will be used 
to express the standard input stream as described in the `-e` option for the standard error stream.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect after 
a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*i*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -inherit  

Available only for `qrsh` and `qmake`.

`qrsh` allows the user to start a task in an already scheduled parallel job. The option `-inherit` tells `qrsh` to 
read a job id from the environment variable *JOB_ID* and start the specified command as a task in this job. Please 
note that in this case, the hostname of the host where the command will be executed must precede the command to 
execute; the syntax changes to

    `qrsh -inherit` \[ *other options* \] *hostname command* \[*command_args* \]

Note also, that in combination with `-inherit`, most other command line options will be ignored. Only the 
options `-verbose`, `-v` and `-V` will be interpreted. As a replacement to option `-cwd` please use `-v PWD`.

Usually a task should have the same environment (including the current working directory) as the corresponding job, 
so specifying the option `-V` should be suitable for most applications.

Note: If in your system the qmaster tcp port is not configured as a service, but rather via the environment variable
xxQS_NAME_Sxx_QMASTER_PORT, make sure that this variable is set in the environment when calling `qrsh` or `qmake` with 
the `-inherit` option. If you call `qrsh` or `qmake` with the `-inherit` option from within a job script, export 
xxQS_NAME_Sxx_QMASTER_PORT with the option `-v xxQS_NAME_Sxx_QMASTER_PORT` either as a command argument or an embedded
directive.

This parameter is not available in the JSV context. (see `-jsv` option below or find more information concerning 
JSV in xxqs_name_sxx_jsv(1))

## -j y\[es\]\|n\[o\]  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Specifies whether the standard error stream of the job is merged into the standard output stream. If both the `-j y` 
and the `-e` options are present, xxQS_NAMExx sets but ignores the error-path attribute.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

The value specified with this option will only be passed to defined JSV instances if the value is *yes*. The name of 
the parameter will be *j*. The value will be *y* also when then long form *yes* was specified during submission. 
(see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -js job_share  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Defines or redefines the job share of the job relative to other jobs. Job share is an unsigned integer value. 
The default job share value for jobs is 0.

The job share influences the Share Tree Policy and the Functional Policy. It has no effect on the Urgency and 
Override Policies (see xxqs_name_sxx_share_tree(5) and xxqs_name_sxx_sched_conf(5)).

In case of the Share Tree Policy, users can distribute the tickets to which they are currently entitled among their 
jobs using different shares assigned via `-js`. If all jobs have the same job share value, the tickets are distributed 
evenly. Otherwise, jobs receive tickets relative to the different job shares. Job shares are treated like an
additional level in the share tree in the latter case.

In connection with the Functional Policy, the job share can be used to weight jobs within the functional job category. 
Tickets are distributed relative to any uneven job share distribution treated as a virtual share distribution level 
underneath the functional job category.

If both the Share Tree and the Functional Policy are active, the job shares will have an effect in both policies, and 
the tickets independently derived in each of them are added to the total number of tickets for each job.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*js*. (see `-jsv` option below or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -jsv jsv_url  

Available for `qsub`, `qsh`, `qrsh` and `qlogin` only.

Defines a client JSV instance which will be executed to verify the job specification before the job is sent to qmaster.

In contrast to other options this switch will not be overwritten if it is also used in sge_request files. Instead,
all specified JSV instances will be executed to verify the job to be submitted.

The JSV instance which is directly passed with the command-line of a client is executed as first to verify the job 
specification. After that the JSV instance which might have been defined in various sge_request files will be 
triggered to check the job. Find more details in man page xxqs_name_sxx_jsv(1) and xxqs_name_sxx_request(5).

The syntax of the *jsv_url* is specified in xxqs_name_sxx_types(1).

## -l *resource*=*value*, ...  

Available for `qsub`, `qsh`, `qrsh`, `qlogin*` and `qalter` only.

Launch the job in a xxQS_NAMExx queue meeting the given resource request list. In case of `qalter` the previous 
definition is replaced by the specified one.

xxqs_name_sxx_complex(5) describes how a list of available resources and their associated valid value specifiers
can be obtained.

There may be multiple `-l` switches in a single command. You may request multiple `-l` options to be soft or hard 
both in the same command line. In case of a serial job multiple `-l` switches refine the definition for the sought 
queue.

Options can arrive from different sources (default request files, script special comments, the command line, and
— for DRMAA submissions — *DRMAA_NATIVE_SPECIFICATION* and DRMAA job template attributes; see xxqs_name_sxx_request(5)
for the full precedence order). Within one source, comma-separated `-l` entries and repeated `-l` switches are
unioned. Across sources, the "last one wins" per resource variable: if the same resource variable (for example
*h_rt*) is set at multiple sources, the highest-precedence source's value for that variable replaces every lower
source's value; variables that appear only at lower sources are kept.

With parallel jobs (see `-pe` option above) the `-l` option can be applied to the whole job, to the master tasks 
or to the slave tasks only by using the `-scope` option.

`qalter` allows changing the value of this option even while the job is running, but only if the initial list of 
resources does not contain a resource that is marked as consumable. However, the modification will only be 
effective after a restart or migration of the job.

If this option is specified then these hard and soft resource requirements will be passed to defined JSV instances 
as parameter with the names *\<scope>\_l_hard* and *\<scope>\_l_hard*. \<scope> will be replaced by the scope of 
the resource request (e.g. *global*, *master* or *slave*). If regular expressions will be used for resource requests, 
then these expressions will be passed to JSV as they are. Also shortcut names for resources will not be expanded.

For compatibility with older versions and flavours of Grid Engine, the parameters names *l_hard* and *l_soft* 
can be used instead of *global_l_hard* and *global_l_soft*. Please note that the JSV behaviour is undefined 
if the use of old and new names is mixed within one JSV script.

Find more information in the sections describing `-hard`, `-soft`, `-q` and `-scope`. (see `-jsv` option below or 
find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -m b\|e\|a\|s\|n,...  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Defines or redefines under which circumstances mail is to be sent to the job owner or to the users defined with the 
`-M` option described below. The option arguments have the following meaning:

* *b*     Mail is sent at the beginning of the job. 
* *e*     Mail is sent at the end of the job.
* *a*     Mail is sent when the job is aborted or rescheduled.
* *s*     Mail is sent when the job is suspended.
* *n*     No mail is sent.

Currently, no mail is sent when a job is suspended.

`qalter` allows changing the *b*, *e*, and *a* option arguments even while the job executes. The modification of the 
*b* option argument will only be in effect after a restart or migration of the job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*m*. (see `-jsv` option above or find more information concerning JSV in

## -M user\[@host\],...  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Defines or redefines the list of users to which the server that executes the job has to send mail, if the server 
sends mail about the job. Default is the job owner at the originating host.

Each recipient is checked when the job is submitted or altered. The *user* part and the optional
*host* part may contain only letters, digits and the characters ".", "-", "_", "+", "%" and "@",
and must not begin with a "-". A recipient that contains any other character is rejected, so that
it cannot be interpreted by the mail delivery agent (see *mailer* in xxqs_name_sxx_conf(5)) as an
option, a pipe to a command, or a file name.

`qalter` allows changing this option even while the job executes.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*M*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -masterq *wc_queue_list*

NOTE: This option is deprecated. Use the `-scope master -q we_queue_list` instead, see `-scope` option below.

Available for `qsub`, `qrsh`, `qsh`, `qlogin` and `qalter`. Only meaningful for parallel jobs, i.e. together 
with the `-pe` option.

Defines or redefines a list of cluster queues, queue domains and queue instances which may be used to become the 
so-called *master queue* of a parallel job. A more detailed description of *wc_queue_list* can be found in 
xxqs_name_sxx_types(1). The *master queue* is defined as the queue where the parallel job is started. 
The other queues to which the parallel job spawns tasks are called *slave queues*. A parallel job only
has one *master queue*.

This parameter has all the properties of a resource request and will be merged with requirements derived from the 
`-l` option described above.

`Qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

If this option is specified the hard resource requirement will be passed to defined JSV instances as
parameter with the name *master_q_hard*. (see `-jsv` option above or find more information concerning JSV in 
xxqs_name_sxx_jsv(1))

For compatibility with older versions and flavours of Grid Engine, the parameters name *masterq* can be used 
instead of *master_q_hard*. Please note that the JSV behaviour is undefined if the use of the old and new names 
is mixed within one JSV script

## -notify  

Available for `qsub`, `qrsh` (with command) and `qalter` only.

This flag, when set causes xxQS_NAMExx to send "warning" signals to a running job prior to sending the signals 
themselves. If a SIGSTOP is pending, the job will receive a SIGUSR1 several seconds before the SIGSTOP. If a SIGKILL 
is pending, the job will receive a SIGUSR2 several seconds before the SIGKILL. This option provides the running job, 
before receiving the SIGSTOP or SIGKILL, a configured time interval to do e.g. cleanup operations. The amount of time 
delay is controlled by the *notify* parameter in each queue configuration (see xxqs_name_sxx_queue_conf(5)).

Note that the Linux operating system "misused" the user signals SIGUSR1 and SIGUSR2 in some early Posix thread 
implementations. You might not want to use the `-notify` option if you are running multithreaded applications in 
your jobs under Linux, particularly on 2.0 or earlier kernels.

`qalter` allows changing this option even while the job executes.

Only if this option is used the parameter named *notify* with the value *y* will be passed to defined JSV instances. 
(see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

# -now y\[es\]\|n\[o\]  

Available for `qsub`, `qsh`, `qlogin` and `qrsh`.

`-now y` tries to start the job immediately or not at all. The command returns 0 on success, or 1 on failure (also 
if the job could not be scheduled immediately). For array jobs submitted with the `-now` option, if all tasks cannot 
be immediately scheduled, no tasks are scheduled.

Jobs submitted with `-now y` option, can ONLY run on INTERACTIVE queues. `-now y` is default for `qsh`, `qlogin` and `qrsh`

With the `-now n` option, the job will be put into the pending queue if it cannot be executed immediately. `-now n` is 
default for `qsub`.

The value specified with this option will only be passed to defined JSV instances if the value is *yes*. The name 
of the parameter will be *now*. The value will be *y* also when then long form *yes* was specified during
submission. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -N name 

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

The name of the job. The name should follow the *name* definition in xxqs_name_sxx_types(1). Invalid job names will 
be denied at submit time.

If the `-N` option is not present, xxQS_NAMExx assigns the name of the job script to the job after any directory 
pathname has been removed from the script-name. If the script is read from standard input, the job name
defaults to STDIN.

In the case of `qsh` or `qlogin` with the `-N` option is absent, the string *INTERACT* is assigned to the job.

In the case of `qrsh` if the `-N` option is absent, the resulting job name is determined from the `qrsh` command 
line by using the argument string up to the first occurrence of a semicolon or whitespace and removing the 
directory pathname.

`qalter` allows changing this option even while the job executes.

The value specified with this option will be passed to defined JSV instances as parameter with the name `N`. 
(see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -now *y*\[*es*\]\|*n*\[*o*\]

`-now y` submits the job as an **immediate** job: it is either started right away or
rejected, it is never queued for later. `-now n` submits an ordinary job that waits in
the queue until resources become available.

The default differs by command: for the interactive commands `qrsh`, `qsh` and `qlogin`
immediate scheduling is **on** — a session that cannot start now is of little use — and
`-now n` turns it off. For `qsub` the default is `-now n`.

An immediate job that cannot be scheduled is reported to the user right away and does
not appear in `qstat`.

## -noshell  

Available only for `qrsh` with a command line.

Do not start the command line given to `qrsh` in a user's login shell, i.e. execute it without the wrapping shell.

This option can be used to speed up execution as some overhead, like the shell startup and sourcing the shell 
resource files, is avoided.

This option can only be used if no shell-specific command line parsing is required. If the command line contains 
shell syntax like environment variable substitution or (back) quoting, a shell must be started. In this case, either 
do not use the *-noshell* option or include the shell call in the command line.

`-noshell` is also the way to keep the boundaries of the arguments: the command is started with
exactly the arguments given to `qrsh`, even if an argument contains blanks or shell syntax. Without
`-noshell`, the arguments are joined into one command line that the shell parses again, so such an
argument is split up or interpreted.

Example:

    qrsh echo '$HOSTNAME'  

Alternative call with the `-noshell` option  

    qrsh -noshell /bin/tcsh -f -c 'echo $HOSTNAME'

Running a shell command line that is passed as a single argument:

    qrsh -noshell /bin/sh -c 'sleep 60; echo done'

Without `-noshell`, the shell on the execution host gets the command line
`/bin/sh -c sleep 60; echo done` and runs `sleep` without an argument.

## -nostdin 

Available only for `qrsh`.

Suppress the input stream STDIN. Where an external *rsh_command* is configured, the option `-n` is passed on to 
it. This is especially useful if multiple tasks are executed in parallel using `qrsh`, e.g. in a qmake(1) 
process - it would be undefined which process would get the input.

## -o \[\[hostname\]:\]path,...  
Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

The path used for the standard output stream of the job. The *path* is handled as described in the `-e` option for 
the standard error stream.

By default, the file name for standard output has the form 

    <job_name>.*o*<job_id> 

and 

    <job_name>.*o*<job_id>.<task_id> 

for array job tasks (see `-t` option below).

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

If this option specified then this value will be passed to defined JSV instances as parameter with the name
*o*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -ot *override_tickets*

Available for `qalter` only.

Changes the number of override tickets for the specified job. Requires manager/operator privileges.

## -P *project_name*

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Specifies the project to which this job is assigned. The administrator needs to give permission to individual users 
to submit jobs to a specific project. (see `-aprj` option to qconf(1)).

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*P*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1)).

## -p priority  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Defines or redefines the priority of the job relative to other jobs. Priority is an integer in the range -1023 to 1024. 
The default priority value for jobs is 0.

Users may only decrease the priority of their jobs. xxQS_NAMExx managers and administrators may also increase the 
priority associated with jobs. If a pending job has higher priority, it is earlier eligible for being
dispatched by the xxQS_NAMExx scheduler.

If this option is specified and the priority is not 0 then this value will be passed to defined JSV
instances as parameter with the name *p*. (see `-jsv` option above or find more information concerning JSV in 
xxqs_name_sxx_jsv(1))

## -par *allocation_rule*

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Allows overwriting the allocation rule defined in the parallel environment, see xxqs_name_sxx_pe(1), attribute `allocation_rule`.

The allocation rule can be overwritten globally, as well as for master and/or slave scope, when combined with the `-scope` option.

Examples:

`qsub -pe <pe_name> 4 -par $round_robin` will overwrite the allocation rule defined in the PE globally.

`qsub -pe <pe_name> 4 -scope master -par 1` will overwrite the allocation rule defined in the PE for the master scope.

`qsub -pe <pe_name> 5 -scope master -par 1 -q master.q -scope slave -par 4 -q slave.q` will overwrite the allocation rule defined in the PE
with `1` for the master scope, and `4` for the slave scope. This is a typical use case for jobs which requires
the master task to run on a separate host / in a different queue instance than the slave tasks.

## -pe *parallel_environment* n\[-\[m\]\]\|\[-\]m,...  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Parallel programming environment (PE) to instantiate. For more detail about PEs, please see the xxqs_name_sxx_types(1).

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect after 
a restart or migration of the job, however.

If this option is specified then the parameters *pe_name*, *pe_min* and *pe_max* will be passed to configured JSV 
instances where *pe_name* will be the name of the parallel environment and the values *pe_min* and *pe_max* 
represent the values *n* and *m* which have been provided with the `-pe` option. A missing specification of *m* will 
be expanded as value 9999999 in JSV scripts, and it represents the value infinity. (see `-jsv` option above
or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -X

Available for `qrsh` and `qlogin` only (builtin IJS mode).

Enables X11 display forwarding for interactive sessions that use the builtin commlib
transport (i.e. when `rsh_command` is set to `builtin` in the global configuration).

When `-X` is specified, `qrsh` / `qlogin` extracts the MIT-MAGIC-COOKIE-1 authentication
token for the local `$DISPLAY` from `xauth`, transmits it to the shepherd on the
execution host over the encrypted commlib channel, and registers it there via `xauth`.
The shepherd then creates a proxy X11 display socket (e.g. `:10.0`) on the execution host.
X11 connections from the job are tunneled back to the submitting client's real X server.

`-X` is silently ignored when the legacy ssh/rsh transport is used; for that case rely on
`ssh -X` or `ssh -Y` in your `rsh_command` configuration.

The forwarding belongs to the client that started the session. When that client goes
away and the session is taken over with `-reconnect`, the proxy display is gone and is
**not** re-established: the shell keeps its old `DISPLAY`, and X clients started from
then on fail with "unable to open display". Everything else about the session resumes
normally.

See xxqs_name_sxx_ijs(5) for the transport this option builds on.

This parameter is not available in the JSV context. (see `-jsv` option above or find
more information concerning JSV in xxqs_name_sxx_jsv(1))

## -pty y\[es\]\|n\[o\] 

Available for `qrsh` and `qlogin` only.

`-pty yes` enforces the job to be started in a pseudo terminal (pty). If no pty is available, the job start fails. 
See xxqs_name_sxx_ijs(5) for what the pty is used for in the builtin transport. 
`-pty no` enforces the job to be started without a pty. By default, `qrsh` without a command and `qlogin` start the 
job in a pty, `qrsh` with a command starts the job without a pty.

Use `-pty yes` only for applications that explicitly require a pseudo terminal and can handle its behavior, e.g., by properly reacting to signals like `SIGHUP`. Many non-terminal-aware applications do not handle `SIGHUP` and may exit unexpectedly when such signals occur.

This parameter is not available in the JSV context. (see `-jsv` option above or find more information concerning JSV 
in xxqs_name_sxx_jsv(1))

## -q *wc_queue_list*  

Available for `qsub`, `qrsh`, `qsh`, `qlogin` and `qalter`.

Defines or redefines a list of cluster queues, queue domains or queue instances which may be used to execute 
this job. Please find a description of *wc_queue_list* in xxqs_name_sxx_types(1). This parameter
has all the properties of a resource request and will be merged with requirements derived from the `-l` option
described above.

Options can arrive from different sources (default request files, script special comments, the command line, and
— for DRMAA submissions — *DRMAA_NATIVE_SPECIFICATION* and DRMAA job template attributes; see xxqs_name_sxx_request(5)
for the full precedence order). Within one source, comma-separated queue references and repeated `-q` switches are
unioned into a single queue list. Across sources, the highest-precedence source that specifies `-q` at all replaces
the `-q` list from every lower source — the lists are *not* unioned. This mirrors the behaviour of the
xxqs_name_sxx_request(5) default request files and applies uniformly to qsub(1)-family submissions and to DRMAA
submissions since release 9.1.4.

With parallel jobs (see `-pe` option above) the `-q` option can be applied to the whole job, to the master queue 
or to the slave queues by using the `-scope` option.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.
If this option is specified then these hard and soft queue requests will be passed to defined JSV instances
as parameter with the names *\<scope>\_q_hard* and *\<scope>\_q_soft*. \<scope> will be replaced by the scope of
the resource request (e.g. *global*, *master* or *slave*).

For compatibility with older versions and flavours of Grid Engine, the parameters names *q_hard*, *q_soft*
and *masterq* can be used instead of *global_q_hard*, *global_q_soft* and *master_q_hard*. Please note that the
JSV behaviour is undefined if the use of old and new names is mixed within one JSV script.

Find more information in the sections describing `-hard`, `-soft`, `-l` and `-scope`. (see `-jsv` option below or
find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -reconnect *job_id*

Available for `qrsh` and `qlogin` only. Cannot be combined with normal job-submission options;
when `-reconnect` is given, the client does not submit a new job and instead reattaches to an
existing running interactive job.

Reconnects to a running interactive session that has lost its client connection. The caller
must be the owner of the job referenced by *job_id*. Reconnects are only possible while the
shepherd is inside the configured reconnect grace period — see *ijs_reconnect_timeout* in
xxqs_name_sxx_conf(5) and the reconnect handshake description in xxqs_name_sxx_ijs(5). When
the parameter is unset (or `0`, the default), the grace period is disabled and `-reconnect`
will always fail with "job not in reconnect-wait state".

The reconnect handshake is brokered by the qmaster: it validates ownership, issues a
single-use token to the requesting client, and relays the new client's listen address and
the token to the execd that runs the job. The waiting shepherd opens a fresh commlib
connection back to the new client, presents the token, and on a match `SIGCONT`s the job
and resumes the PTY bridge. From that point on, keystrokes and output flow to the new
terminal; the original client is fully replaced.

"Fully replaced" covers the terminal session — input, output, signals and window size.
X11 forwarding is not part of it: a session started with `-X` continues without a usable
display after the reconnect (see `-X` above).

See xxqs_name_sxx_ijs(5) for the reconnect handshake and the grace period.

The reconnect uses TLS-protected commlib (since 9.1.0) and respects the configured
*port_range*, so existing firewall rules continue to apply. Because the token is
single-use, a second client attempting to reconnect to the same job in parallel is
rejected.

Example:

    # Original session — terminal/laptop dies unexpectedly.
    $ qrsh
    Your interactive job 1234 has been successfully submitted
    ... user is working in shell when the VPN drops ...

    # Reconnect from any submit host owned by the same user, within the grace period.
    $ qrsh -reconnect 1234
    ... same shell, same working directory, same processes still running ...

`qlogin -reconnect *job_id*` works the same way for sessions that were originally started
with `qlogin`.

This option only takes effect when the builtin IJS mode is configured (`rsh_command builtin`
or `qlogin_command builtin` in the global configuration). It is not available with the
legacy ssh/rsh transport.

## -R y\[es\]\|n\[o\]  

Available for `qsub`, `qrsh`, `qsh`, `qlogin` and `qalter`.

Indicates whether a reservation for this job should be done. Reservation is never done for immediate jobs, i.e. 
jobs submitted using the `-now yes` option. Please note that regardless of the reservation request, job reservation 
might be disabled using max_reservation in xxqs_namme_sxx_sched_conf(5) and might be limited only to a certain 
number of high priority jobs.

By default, jobs are submitted with the `-R n` option.

The value specified with this option will only be passed to defined JSV instances if the value is *yes*. The name 
of the parameter will be *R*. The value will be *y* also when then long form *yes* was specified during
submission. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -r y\[es\]\|n\[o\]  

Available for `qsub` and `qalter` only.

Identifies the ability of a job to be rerun or not. If the value of `-r` is *yes*, the job will be rerun if the job 
was aborted without leaving a consistent exit state. (This is typically the case if the node on which the job is 
running crashes). If `-r` is *no*, the job will not be rerun under any circumstances.
Interactive jobs submitted with `qsh`, `qrsh` or `qlogin` are not re-runnable.

`qalter` allows changing this option even while the job executes.

The value specified with this option will only be passed to defined JSV instances if the value is *yes*. The name 
of the parameter will be *r*. The value will be *y* also when then long form *yes* was specified during
submission. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -sc variable\[=value\],...  

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Sets the given name/value pairs as the job's context. Value may be omitted. xxQS_NAMExx replaces the job's 
previously defined context with the one given as the argument. Multiple `-ac`, `-dc`, and `-sc` options may
be given. The order is important.

Contexts provide a way to dynamically attach and remove meta-information to and from a job. The context variables 
are not passed to the job's execution context in its environment.

`qalter` allows changing this option even while the job executes.

The outcome of the evaluation of all `-ac`, `-dc`, and `-sc` options is passed to defined JSV** instances as
parameter with the name *ac*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -scope *global* \| *master* \| *slave*

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Defines the scope of the `-l` and `-q` options when submitting parallel jobs (see option `-pe` above).  
The default scope is the *global* scope. The global scope applies the `-l` and `-q` options to the whole job 
and all its tasks. The master scope applies the `-l` and `-q` only to the master task of the job (usually 
the job script). The slave scope applies the `-l` and `-q` options only to the slave tasks of the job.

Example:
```
qsub -pe mpi 16 -l h_rt=3600 -scope master -q io.q -l memory=1G \
-scope slave -q compute.q -l memory=4G,gpu=1 my_mpi_job.sh
```

We submit a 16 times parallel job using the mpi parallel environment. The job runtime is (globally) limited to 
1 hour. The master task shall run in the io.q queue with a memory limit of 1G. The slave tasks shall run in 
the compute.q queue with a memory limit of 4G and one GPU.

Using the `-scope` switch has a few constraints:
* It cannot be used with sequential jobs.
* Soft queue (`-q`) or resource requests (`-l`) are only allowed in the *global* scope.
* Resource requests (`-l` option) for a specific variable can be done either in the *global* scope, 
  or in *master* and *slave* scope.
* Per host resource requests on a specific variable can only be done in
  one scope, either in *global*, in *master* or in *slave* scope.

`Qalter` allows changing this option even while the job executes. The modified parameter will only be in 
effect after a restart or migration of the job, however.

The request `-scope master -q wc_queue_list` replaces the deprecated `-masterq wc_queue_list` option.

If this option is specified then these hard and soft resource and queue requests will be passed to defined 
JSV instances as parameter of the form *\<scope>\_\<l-or-q>\_\<hard-or-soft>*. \<scope> will be replaced by 
the scope of the specified scope (e.g. *global*, *master* or *slave*).

The arguments of the job submission from the example above will be passed to JSV instances as follows: 
*global_l_hard* will show the runtime (`-l h_rt=3600`), *master_q_hard* and *master_l_hard* will allow to 
access the queue and memory request for the master task (`-scope master -q io.q -l memory=1G`) and 
*slave_q_hard* and *slave_l_hard* will provide the queue and memory request for the slave tasks 
(`-scope slave -q compute.q -l memory=4G,gpu=1`).

Find more information in the sections describing `-hard`, `-soft`, `-l` and `-q`. (see `-jsv` option below or
find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -shell y\[es\]\|n\[o\]  
Available only for `qsub`.

`-shell n` causes qsub to execute the command line directly, as if by exec(2). No command shell will be executed 
for the job. This option only applies when `-b y` is also used. Without `-b y`, `-shell n` has no effect.

This option can be used to speed up execution as some overhead, like the shell startup and sourcing the shell 
resource files is avoided.

This option can only be used if no shell-specific command line parsing is required. If the command line contains 
shell syntax, like environment variable substitution or (back) quoting, a shell must be started. In this case either 
do not use the `-shell n` option or execute the shell as the command line and pass the path to the executable as 
a parameter.

If a job executed with the `-shell n` option fails due to a user error, such as an invalid path to the executable, 
the job will enter the error state.

`-shell y` cancels the effect of a previous `-shell n`. Otherwise, it has no effect.

See `-b` and `-noshell` for more information.

The value specified with this option will only be passed to defined JSV instances if the value is *yes*. The name of 
the parameter will be shell. The value will be *y* also when then long form *yes* was specified during
submission. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -soft 

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter` only.

Signifies that all resource requirements following in the command line will be soft requirements and are to be 
filled on an "as available" basis.  
As xxQS_NAMExx scans the command line and script file for xxQS_NAMExx options and parameters, it builds a list 
of resources required by the job. All such resource requests are considered as absolutely essential for the 
job to commence. If the `-soft` option is encountered during the scan then all following resources are designated 
as "soft requirements" for execution, or "nice-to-have, but not essential". If the `-hard` flag (see above) is 
encountered at a later stage of the scan, all resource requests following it once again become "essential".
The `-hard` and `-soft` options in effect act as "toggles" during the scan.

If this option is specified then the corresponding `-q` and `-l` resource requirements will be passed to
defined JSV instances as parameter with the names *global_q_soft* and *global_l_soft*. 

Find more information in the sections describing *-q*, *-l* and *-scope*. (see *-jsv* option below or find more
information concerning JSV in xxqs_name_sxx_jsv(1))

## -suspend_remote y\[es\]\|n\[o\]

Available for `qrsh` and `qlogin` only.

Controls whether pressing Ctrl+Z in an interactive session additionally delivers an explicit `SIGSTOP` to the whole remote job process tree.

Without this option (default, `-suspend_remote no`), the raw Ctrl+Z byte (`0x1a`) is forwarded to the exec-side pseudo terminal, whose `ISIG` line discipline delivers `SIGTSTP` to the remote *foreground process group*. The interactive client then also raises `SIGTSTP` on itself, so the parent shell sees both ends paused; `fg` in that shell resumes them. This is sufficient for jobs whose work runs entirely in the foreground process group.

With `-suspend_remote yes`, the interactive client *additionally* sends an explicit suspend control message to the shepherd, which delivers `SIGSTOP` to the entire job process tree — including children that detached from the foreground process group (daemonised helpers, MPI side-channel processes, etc.). The PTY's `ISIG` layer alone does not reach such children; the shepherd-driven `SIGSTOP` does.

On resume (`fg`), `SIGCONT` is delivered to the whole job process tree regardless of the flag, so resuming works symmetrically in both modes.

The value is a job attribute. It is shown in the `effective_submit_cmd_line` of `qstat -j` when it was specified, and the shepherd delivers the explicit `SIGSTOP` only when the job's value is *yes* - whatever the interactive client asks for. A value changed by a JSV therefore takes effect for the session. Tasks started with `qrsh -inherit` follow the job's value if the job has one; in a job without it, the `-suspend_remote` option of `qrsh -inherit` decides.

`qrsh -reconnect` and `qlogin -reconnect` use the value of the job. Specifying `-suspend_remote` together with `-reconnect` is allowed only with the job's value; a different value is rejected and the session is left untouched. A job without the option counts as `-suspend_remote no`.

`qsub` and `qalter` do not accept the option.

The value will be passed to defined JSV instances as parameter with the name *suspend_remote* and the value *y* or *n*, if the option was specified. A JSV can set it to *y* or *n*, or delete it to get the default behavior. For jobs other than `qrsh` and `qlogin` jobs a value set by a JSV is ignored. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -sync r|x|n (or y\[es\]\|n\[o\])  

Available for `qsub`.

The `-sync` option *yes* and *no* are deprecated. Use *r*, *x* and *n* instead. `qsub -sync yes` is equivalent to
`qsub -sync x` and `qsub -sync no` is equivalent to `qsub -sync n`.

`-sync` causes `qsub` to wait for one or multiple job states to be reached before exiting. The option argument
specifies the job state(s) to wait for. 

If `-sync r` is used `qsub` will wait for the job to leave the *qw* state before it terminates. 
If `-sync r` is used in conjunction with `-t n[-m[:s]]`, `qsub` will wait for at least one task of the array job to 
leave the queues-waiting state. A task is considered to leave the queues-waiting state if it enters the running 
state or if it is deleted before start.

`-sync x` causes `qsub` to wait for the job to complete before exiting. If the job completes successfully, 
The exit code of `qsub` will be that of the completed job. If the job fails to complete successfully,
`qsub` will print out an error message indicating why the job failed and will have an exit code of 1. If `qsub` 
is interrupted, e.g. with CTRL-C, before the job completes, the job will be canceled.

If `-sync x` is used in conjunction with `-t n[-m[:s]]`, `qsub` will wait for all the job's tasks to complete
before exiting. If all the job's tasks complete successfully, The exit code ob `qsub` will be that of the first
completed job tasks with a non-zero exit code, or 0 if all job tasks exited with an exit code of 0. If any of the
job's tasks fail to complete successfully, `qsub` will print out an error message indicating why the job task(s)
failed and will have an exit code of 1. If `qsub` is interrupted, e.g. with CTRL-C, before the job completes,
all the job's tasks will be canceled.

With the `-sync n` option (default if nothing else is specified), `qsub` will exit with an exit code of 0 as soon as 
the job is submitted successfully. 

If `-sync rx` is used, `qsub` will behave as though only `-sync r` were given until the job has been started,
after which time `qsub` will behave as though only `-sync x` were given. If `-sync ...` is used in conjunction with 
`-now y`, `qsub` will behave as though only `-now y` were given until the job has been successfully scheduled, 
after which time `qsub` will behave as though only `-sync ...` were given.  

Information that this switch was specified during submission is not available in the JSV context. (see `-jsv` option 
above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -S \[\[hostname\]:\]pathname,...  

Available for `qsub`, `qsh` and `qalter`.

Specifies the interpreting shell for the job. Only one *pathname* component without a host specifier is valid and 
only one path name for a given host is allowed. Shell paths with host assignments define the interpreting shell 
for the job if the host is the execution host. The shell path without host specification is used if the execution host
matches none of the hosts in the list.

Furthermore, the pathname can be constructed with pseudo environment variables as described for the `-e` option above.

In the case of `qsh` the specified shell path is used to execute the corresponding command interpreter in the 
xterm(1) (via its `-e` option) started on behalf of the interactive job. `qalter` allows changing this option 
even while the job executes. The modified parameter will only be in effect after a restart or migration of the 
job, however.

If this option is specified then this value will be passed to defined JSV instances as parameter with the
name *S*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -t n\[-m\[:s\]\]  

Available for `qsub` and `qalter` only.

Submits a so-called Array Job, i.e. an array of identical tasks being differentiated only by an index number 
and being treated by xxQS_NAMExx almost like a series of jobs. The option argument to `-t` specifies the number 
of array job tasks and the index number which will be associated with the tasks. The index numbers will be exported 
to the job tasks via the environment variable xxQS_NAME_Sxx_TASK_ID. The option arguments n, m and s will be 
available through the environment variables xxQS_NAME_Sxx_TASK_FIRST, xxQS_NAME_Sxx_TASK_LAST and
xxQS_NAME_Sxx_TASK_STEPSIZE.

Following restrictions apply to the values n and m:

    1 <= n <= MIN(2^31-1, max_aj_tasks)
    1 <= m <= MIN(2^31-1, max_aj_tasks)
    n <= m

*max_aj_tasks* is defined in the cluster configuration (see xxqs_name_sxx_conf(5))

The task id range specified in the option argument may be a single number, a simple range of the form *n-m* or a 
range with a step size. Hence, the task id range specified by 2-10:2 would result in the task id indexes 2, 4, 6, 8, 
and 10, for a total of 5 identical tasks, each with the environment variable xxQS_NAME_Sxx_TASK_ID containing 
one of the 5 index numbers.

All array job tasks inherit the same resource requests and attribute definitions as specified in the `qsub` or 
`qalter` command line, except for the `-t` option. The tasks are scheduled independently and, provided enough 
resources exist, concurrently, very much like separate jobs. However, an array job or a sub-array there of can be 
accessed as a single unit by commands like `qmod` or `qdel`. See the corresponding manual pages for further detail.

Array jobs are commonly used to execute the same type of operation on varying input data sets correlated with the 
task index number. The number of tasks in a array job is unlimited.

STDOUT and STDERR of array job tasks will be written into different files with the default location

    <jobname>.['e'|'o']<job_id>'.'<task_id>

In order to change this default, the `-e` and `-o` options (see above) can be used together with the pseudo 
environment variables \$HOME, \$USER, \$JOB_ID, \$JOB_NAME, \$HOSTNAME, and \$xxQS_NAME_Sxx_TASK_ID.

Note, that you can use the output redirection to divert the output of all tasks into the same file, but the 
result of this is undefined.

If this option is specified then this value will be passed to defined JSV instances as parameters with
the name *t_min*, *t_max* and *t_step* (see `-jsv` option above or find more information concerning JSV in
xxqs_name_sxx_jsv(1)).

## -tc *max_running_tasks*

Available for `qsub` and `qalter` only.

Can be used in conjunction with array jobs (see `-t` option) to set a self-imposed limit on the maximum number 
of concurrently running tasks per job.

If this option is specified then this value will be passed to defined JSV instances as parameter with the name
*tc*. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

If the task concurrency limit is increased with `qalter` then additional tasks can be started in the next scheduling interval.
If it is decreased below the number of currently running tasks, no tasks will be stopped. The new limit will be effective
when tasks complete or are deleted.

The task concurrency can also be limited by the administrator using the *max_aj_tasks* parameter in the global configuration
(see xxqs_name_sxx_conf(5)).

## -terse 

Available for `qsub` only.

`-terse` causes the `qsub` to display only the job-id of the job being submitted rather than the regular 
"Your job ..." string. In case of an error the error is reported on stderr as usual. This can be helpful for 
scripts which need to parse `qsub` output to get the job-id.

Information that this switch was specified during submission is not available in the JSV context. (see `-jsv` 
option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -u username,...  

Available for `qalter` only. Changes are only made on those jobs which were submitted by users specified in the 
list of usernames. For manager, it is possible to use the `qalter -u *` command to modify all jobs of all users.

If you use the `-u` switch it is not permitted to specify an additional *wc_job_range_list*.

## -v variable\[=value\],...  
Available for `qsub`, `qrsh`, `qlogin`, `qsh`, and `qalter`.

Defines or redefines the environment variables to be exported to the execution context of the job. If the `-v` 
option is present xxQS_NAMExx will add the environment variables defined as arguments to the switch and, optionally, 
values of specified variables, to the execution context of the job.

In case of `qlogin` and `qrsh` (without a command) the `-v` option can only be specified when the underlying
transport mechanism is configured as `builtin`.
See also xxqs_name_sxx_conf(5), attributes `*_command` and `*_daemon` for more information on the transport mechanism.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

The values reach the job unchanged, including backslashes and line breaks: a value `a\nb` arrives as the four
characters `a`, `\`, `n`, `b`, a value with a real line break as two lines.

All environment variables specified with `-v`, `-V` or the *DISPLAY* variable provided with `-display` will be 
exported to the defined JSV instances only optionally when this is requested explicitly during the job submission 
verification. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -verbose  
Available only for `qrsh` and `qmake`.

Unlike `qsh` and `qlogin`, `qrsh` does not output any informational messages while establishing the session. 
If the option `-verbose` is set, `qrsh` behaves like the `qsh` and `qlogin` commands, printing information about 
the process of establishing the session.

## -verify  
Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter`.

Instead of submitting a job, prints detailed information about the would-be job as though `qstat` -j were used, 
including the effects of command-line parameters and the external environment.

## -V  
Available for `qsub`, `qsh`, `qrsh`, `qlogin`, and `qalter`.

Specifies that all environment variables active within the `qsub` utility be exported to the context of the job.

In case of `qlogin` and `qrsh` (without a command) the `-v` option can only be specified when the underlying
transport mechanism is configured as `builtin`.
See also xxqs_name_sxx_conf(5), attributes `*_command` and `*_daemon` for more information on the transport mechanism.

All environment variables specified with `-v`, `-V` or the *DISPLAY* variable provided with `-display` will be 
exported to the defined JSV instances only optionally when this is requested explicitly during the job submission 
verification. (see `-jsv` option above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -w e\|w\|n\|p\|v 

Available for `qsub`, `qsh`, `qrsh`, `qlogin` and `qalter`.

Specifies a validation level applied to the job to be submitted (`qsub`, `qlogin`, and `qsh`) or the specified 
queued job (`qalter`). With *e*, *w* and *v* the information displayed indicates whether the job can possibly be 
scheduled assuming an empty system with no other jobs. With *p* it indicates whether the job could be started in the 
current state of the system. Resource requests exceeding the configured maximal thresholds or requesting 
unavailable resource attributes are possible causes for jobs to fail this validation.

The specifiers *e*, *w*, *n*, *p* and *v* define the following validation modes:

* *e*	error - jobs with invalid requests will be rejected.
* *w*	warning - only a warning will be displayed for invalid requests.
* *n*	none - switches off validation; the default for `qsub`, `qalter`, `qrsh`, `qsh` and `qlogin`.
* *p*	poke - does not submit the job but prints a validation report based on a cluster as is with all resource utilization's in place. 
* *v*	verify - does not submit the job but prints a validation report based on an empty cluster.

Note, that the necessary checks are performance consuming and hence the checking is switched off by default. It 
should also be noted that *e*, *w* and *v* do not take load values into account that change over time, since they are 
assumed to be too volatile. Static load values like *arch* are considered. To cause -w e verification to be passed at
submission time, it is possible to specify non-volatile values (non-consumables) or maximum values (consumables) in
complex_values.

The validation with *p* considers running and suspended jobs, Advance Reservations, resource quotas, calendars, the state
of the queues and the current load values the job requests. A job that requests an Advance Reservation can be started only
if that reservation is active. The result can differ from the decision of the scheduler because the following is not
considered:

* load thresholds and suspend thresholds of queues. A queue that exceeds one of them is reported as available.
* *job_load_adjustments* (see xxqs_name_sxx_sched_conf(5)).
* consumables of a host of which less is left according to the load value than according to the running jobs.
* other pending jobs, including resources the scheduler keeps free for them (see `-R`).
* everything that keeps the job itself waiting independent of the resources: a start time in the future (`-a`), a hold
  (`-h`) and jobs it has to wait for (`-hold_jid`).
* limits for the number of running jobs and tasks: *maxujobs* (see xxqs_name_sxx_sched_conf(5)), *max_aj_instances*
  (see xxqs_name_sxx_conf(5)) and the limit of an array job for tasks that run at the same time (`-tc`).

## -wd *working_dir* 

Available for `qsub`, `qsh`, `qrsh` and `qalter` only.

Execute the job from the directory specified in working_dir. This switch will activate xxQS_NAMExx's path aliasing 
facility, if the corresponding configuration files are present (see xxqs_name_sxx_aliases(5)). An empty 
working_dir is rejected.

`qalter -wd` and `qalter -cwd` read the global path alias file and the one of the user running `qalter`, as `qsub` 
does. If one of these files exists but cannot be read or contains an invalid entry, `qalter` reports the error and 
does not modify the job. The working directory is verified as at submission: a value that `qsub` rejects is 
rejected by `qalter` with the same message.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however. 

The parameter value will be available in defined JSV instances as parameter with the name *cwd* (see `-cwd` 
switch above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## -when *now|on_reschedule*

This switch is available in Gridware Cluster Scheduler only.

Available for `qalter` only.

This option affects modifications of consumable resource requests.

The default is *on_reschedule*. When resource requests of a job are modified with `qalter`, then the changes will
not effect an already running job, but will be effective when the job is rescheduled.

If the option is set to *now*, then the changes will be effective immediately.
This can only be used to *reduce* the resource requirements of a job.

Examples:

   * When a job does no longer require a license, the license request can be removed with qalter. 
   * When a job requires significantly less memory during a post processing step, it can make sense to reduce a memory request, allowing other jobs on the same host to start.

## command  
Available for `qsub` and `qrsh` only.

The job's script file or binary. If not present or if the operand is the single-character string '-', `qsub` reads 
the script from standard input.

The command will be available in defined JSV instances as parameter with the name *CMDNAME* (see `-jsv` option 
above or find more information concerning JSV in xxqs_name_sxx_jsv(1))

## command_args  
Available for `qsub`, `qrsh` and `qalter` only.

Arguments to the job. Not valid if the script is entered from standard input.

`qalter` allows changing this option even while the job executes. The modified parameter will only be in effect 
after a restart or migration of the job, however.

The number of command arguments is provided to configured JSV instances as parameter with the name *CMDARGS*. 
Also the argument values can by accessed. Argument names have the format *CMDARG\<number>* where \<number> is 
a integer between 0 and CMDARGS - 1. (see `-jsv` option above or find more information concerning JSV 
in xxqs_name_sxx_jsv(1))

## xterm_args  
Available for `qsh` only.

Arguments to the xterm(1) executable, as defined in the configuration. For details, refer to xxqs_name_sxx_conf(5)).

Information concerning *xterm_args* will be available in JSV context as parameters with the name *CMDARGS* and 
*CMDARG\<number>*. Find more information above in section *command_args*. (see `-jsv` option above or find more 
information concerning JSV in xxqs_name_sxx_jsv(1))

# ENVIRONMENTAL VARIABLES

For a complete list of common environment variables used by all xxQS_NAMExx commands, see xxqs_name_sxx_intro(1).

## DISPLAY  
For `qsh` jobs the *DISPLAY* has to be specified at job submission. If the *DISPLAY* is not set by using the 
`-display` or the `-v` switch, the contents of the DISPLAY environment variable are used as default.

In addition to those environment variables specified to be exported to the job via the `-v` or the `-V` option
(see above) `qsub`, `qsh`, and `qlogin` add the following variables with the indicated values to the variable list:

## SGE\_BINDING\_INSTANCE
Shows the selected binding instance or NONE if no binding is applied.

## SGE\_BINDING\_TOPOLOGY
Shows the topology string of the host where the job or task is running. Bound units are indicated in lowercase letters. If no binding is applied, NONE is shown.

## SGE\_BINDING\_CPUSET
Shows the cpuset string (as printed by HWLOC) or 0x0 if no binding affinity is applied.

## SGE\_O\_HOME  
the home directory of the submitting client.

## SGE\_O\_HOST  
the name of the host on which the submitting client is running.

## SGE\_O\_LOGNAME  
the *LOGNAME* of the submitting client.

## SGE\_O\_MAIL  
the *MAIL* of the submitting client. This is the mail directory of the submitting client.

## SGE\_O\_PATH  
the executable search path of the submitting client.

## SGE\_O\_SHELL  
the *SHELL* of the submitting client.

## SGE\_O\_TZ  
the time zone of the submitting client.

## SGE\_O\_WORKDIR  
the absolute path of the current working directory of the submitting client.

Furthermore, xxQS_NAMExx sets additional variables into the job's environment, as listed below.

## SGE_ARCH  
The xxQS_NAMExx architecture name of the node on which the job is running. The name is compiled-in into the 
xxqs_name_sxx_execd(8) binary.

## SGE_BINDING  
This variable contains the selected operating system internal processor numbers. They might be more than selected 
cores in presence of SMT or CMT because each core could be represented by multiple processor identifiers. The processor 
numbers are space separated.

## SGE_CKPT_ENV  
Specifies the checkpointing environment (as selected with the `-ckpt` option) under which a checkpointing job 
executes. Only set for checkpointing jobs.

## SGE_CKPT_DIR  
Only set for checkpointing jobs. Contains path *ckpt_dir* (see xxqs_name_sxx_checkpoint(5) ) of the checkpoint interface.

## SGE_CWD_PATH  
Specifies the current working directory where the job was started.

## SGE_STDERR_PATH  
the pathname of the file to which the standard error stream of the job is diverted. Commonly used for enhancing the 
output with error messages from prolog, epilog, parallel environment start/stop or checkpointing scripts.

## SGE_STDOUT_PATH  
the pathname of the file to which the standard output stream of the job is diverted. Commonly used for enhancing 
the output with messages from prolog, epilog, parallel environment start/stop or checkpointing scripts.

## SGE_STDIN_PATH  
the pathname of the file from which the standard input stream of the job is taken. This variable might be used in 
combination with xxQS_NAME_Sxx_O_HOST in prolog/epilog scripts to transfer the input file from the submit host to 
the execution host.

## SGE_JOB_SPOOL_DIR  
The directory used by xxqs_name_sxx_shepherd(8) to store job related data during job execution. This directory is 
owned by root or by a xxQS_NAMExx administrative account and commonly is not open for read or write access to regular 
users.

## SGE_JOB_SCOPE
The name of the systemd scope the job runs in, e.g. `ocs6444.25.scope`. Each task of a tightly integrated parallel
job runs in a scope of its own, and the variable contains the name of the scope of that task. The variable is only set
on hosts where the jobs run under systemd control, see *ENABLE_SYSTEMD* in xxqs_name_sxx_conf(5). It is also set for
the prolog and the epilog, which can query the scope with systemctl(1), e.g. its usage or the result of the job, see
*epilog* in xxqs_name_sxx_conf(5).

## SGE_TASK_ID  
The index number of the current array job task (see `-t option` above). This is a unique number in each array job 
and can be used to reference different input data records, for example. This environment variable is set to 
"undefined" for non-array jobs. It is possible to change the predefined value of this variable with `-v` or `-V` (see
options above).

## SGE_TASK_FIRST  
The index number of the first array job task (see `-t` option above). It is possible to change the predefined 
value of this variable with `-v` or `-V` (see options above).

## SGE_TASK_LAST  
The index number of the last array job task (see `-t` option above). It is possible to change the predefined value 
of this variable with `-v` or `-V` (see options above).

## SGE_TASK_STEPSIZE  
The step size of the array job specification (see `-t` option above). It is possible to change the predefined value 
of this variable with `-v` or `-V` (see options above).

## ENVIRONMENT  
The ENVIRONMENT variable is set to BATCH to identify that the job is being executed under xxQS_NAMExx control.

## HOME  
The user's home directory.

## HOSTNAME  
The hostname of the node on which the job is running.

## JOB_ID  
A unique identifier assigned by the xxqs_name_sxx_qmaster(8) when the job was submitted. The job ID is a decimal integer in the range 1 to 2147483647 (INT32_MAX).

## JOB_NAME  
The job name. For batch jobs or jobs submitted by `qrsh` with a command, the job name is built as basename of 
the `qsub` script filename resp. the `qrsh` command. For interactive jobs it is set to *INTERACTIVE* for `qsh` 
jobs, *QLOGIN* for `qlogin` jobs and *QRLOGIN* for `qrsh` jobs without a command.

This default may be overwritten by the `-N.` option.

## JOB_SCRIPT  
The path to the job script which is executed. The value can not be overwritten by the `-v` or `-V` option.

## LOGNAME  
The user's login name.

## NHOSTS  
The number of hosts in use by a parallel job.

## NQUEUES  
The number of queues allocated for the job (always 1 for serial jobs).

## NSLOTS  
The number of queue slots in use by a parallel job.

## PATH  
A default shell search path of:  

/usr/local/bin:/usr/ucb:/bin:/usr/bin

## SGE_BINARY_PATH  
The path where the xxQS_NAMExx binaries are installed. The value is the concatenation of the cluster configuration 
value *binary_path* and the architecture name *$SGE_ARCH* environment variable.

## PE  
The parallel environment under which the job executes (for parallel jobs only).

## PE_HOSTFILE  
The path of a file containing the definition of the virtual parallel machine assigned to a parallel job by 
xxQS_NAMExx. See the description of the *$pe_hostfile* parameter in xxqs_name_sxx_pe(5) for details on the format 
of this file. The environment variable is only available for parallel jobs.

## SGE_PE_TASK_ID
A task of a tightly integrated parallel job is uniquely identified by the JOB_ID, the SGE_TASK_ID and the SGE_PE_TASK_ID.  
The SGE_PE_TASK_ID consists of a running number, a dot (`.`) and the host name, e.g. `4.host-123`.

## QUEUE  
The name of the cluster queue in which the job is running.

## REQUEST  
Available for batch jobs only.

The request name of a job as specified with the `-N` switch (see above) or taken as the name of the job script file.

## RESTARTED  
This variable is set to 1 if a job was restarted either after a system crash or after a migration in case of a 
checkpointing job. The variable has the value 0 otherwise.

## SHELL  
The user's login shell. Note: This is not necessarily the shell in use for the job.

## TERM
For interactive jobs (`qrsh`, `qlogin`) the `TERM` environment variable is set to the value of `TERM`
from the environment of the shell from which the job was started.

If `TERM` is not set in the environment of the shell from which the job was started,
the `TERM` variable is inherited from the `sge_execd`'s environment, unless `execd_param INHERIT_ENV=FALSE` is set.

## TMPDIR  
The absolute path to the job's temporary working directory.

## TMP  
The same as TMPDIR; provided for compatibility with NQS.

## TZ  
The time zone variable imported from xxqs_name_sxx_execd(8) if set.

## USER  
The user's login name.

## SGE_JSV_TIMEOUT  
If the response time of the client JSV is greater than this timeout value, then the JSV will attempt to be 
re-started. The default value is 10 seconds, and this value must be greater than 0. If the timeout has been 
reached, the JSV will only try to re-start once, if the timeout is reached again an error will occur.

# RESTRICTIONS

There is no controlling terminal for batch jobs under xxQS_NAMExx, and any tests or actions on a controlling 
terminal will fail. If these operations are in your login file (e.g .login or .cshrc), they may cause your job to
abort.

Insert the following test before any commands that are not pertinent to batch jobs in your .login:

    if ( $?JOB_NAME) then
    echo "xxQS_NAMExx spooled job"
    exit 0
    endif

Don't forget to set your shell's search path in your shell start-up
before this code.

# EXIT STATUS

The following exit values are returned:

* *0*   Operation was executed successfully.
* *1*   It was not possible to register a new job according to the configured *max_u\_jobs* or *max_jobs* limit. Additional information may be found in sge_conf(5)
* \>0   Error occurred.

# EXAMPLES

The following is the simplest form of a xxQS_NAMExx script file.

    =====================================================

    #!/bin/csh
       a.out

    =====================================================

The next example is a more complex xxQS_NAMExx script.

    =====================================================

    #!/bin/csh                           
                            
    # Which account to be charged cpu time 
    #$ -A santa_claus

    # date-time to run, format [[CC]yy]MMDDhhmm[.SS]
    #$ -a 12241200                   

    # to run I want 6 or more parallel processes
    # under the PE pvm. the processes require
    # 128M of memory
    #$ -pe pvm 6- -l mem=128

    # If I run on dec_x put stderr in /tmp/foo, if I
    # run on sun_y, put stderr in /usr/me/foo
    #$ -e dec_x:/tmp/foo,sun_y:/usr/me/foo

    # Send mail to these users
    #$ -M santa@nothpole,claus@northpole

    # Mail at beginning/end/on suspension
    #$ -m bes

    # Export these environmental variables
    #$ -v PVM_ROOT,FOOBAR=BAR

    # The job is located in the current 
    # working directory.
    #$ -cwd

    a.out

    ==========================================================

## INTERACTIVE JOBS OVER SSH

Interactive jobs use the xxQS_NAMExx built-in interactive job support by default, which carries the session over 
the commlib and needs no configuration. The six parameters below replace it with `ssh` and `sshd`. They are set 
in the global configuration, or in an execution host local configuration to change the transport for that host 
alone, with `qconf -mconf`. Changes take effect immediately.

    qlogin_daemon                /usr/sbin/sshd -i
    qlogin_command               /usr/local/bin/qlogin_wrapper
    rlogin_daemon                /usr/sbin/sshd -i
    rlogin_command               /usr/bin/ssh
    rsh_daemon                   /usr/sbin/sshd -i
    rsh_command                  /usr/bin/ssh

`sshd` is started with `-i` so that it serves the single connection it is handed on stdin and stdout.

*rlogin_command* and *rsh_command* name `ssh` directly: both are invoked as `command -p port host [command ...]`, 
which is the ssh(1) calling convention. *qlogin_command* is invoked as `command host port` instead, so `ssh` 
cannot be named there directly and a wrapper has to reorder the two arguments:

    =====================================================

    #!/bin/sh
    HOST=$1; PORT=$2
    exec /usr/bin/ssh -p "$PORT" "$HOST"

    =====================================================

One point to watch on the server side: `sshd` does not pass its own environment on to the remote login shell, and 
the shepherd puts variables such as *QRSH_PORT* into the daemon's environment before starting it. Where the 
remote shell needs to see them, start `sshd` through a wrapper which names them with the `SetEnv` directive. 
This requires OpenSSH 8.0 or later.

    =====================================================

    #!/bin/sh
    exec /usr/sbin/sshd -i -o "SetEnv QRSH_PORT=$QRSH_PORT"

    =====================================================

See xxqs_name_sxx_conf(5) for the full description of the six parameters.

# FILES

## $REQUEST.oJID[.TASKID]	
STDOUT of job #JID

## $REQUEST.eJID[.TASKID]	
STDERR of job
    
## $REQUEST.poJID[.TASKID]	
STDOUT of par. env. of job

## $REQUEST.peJID[.TASKID]	
STDERR of par. env. of job

## $cwd/.xxqs_name_sxx_request	
cwd default request
    
## $HOME/.xxqs_name_sxx_aliases	
user path aliases

## $HOME/.xxqs_name_sxx_request	
user default request
    
## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/common/xxqs_name_sxx_aliases
cluster path aliases
    
## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/common/xxqs_name_sxx_request
cluster default request
    
## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/common/act_qmaster
xxQS_NAMExx master host file

# SEE ALSO

xxqs_name_sxx_intro(1), qconf(1), qdel(1), qhold(1), qmod(1), qrls(1), qstat(1), xxqs_name_sxx_accounting(5),
xxqs_name_sxx_aliases(5), xxqs_name_sxx_conf(5), xxqs_name_sxx_ijs(5), xxqs_name_sxx_request(5), xxqs_name_sxx_pe(5),
xxqs_name_sxx_complex(5).

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
