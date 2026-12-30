# Major Enhancements

## v9.2.0

### TLS Encryption with OpenSSL 4

TLS encryption of the component communication now also works with OpenSSL 4. The xxQS_NAMExx components load OpenSSL 4 if it is installed on a host, otherwise OpenSSL 3. A cluster can contain both hosts with OpenSSL 3 and hosts with OpenSSL 4. At startup, xxqs_name_sxx_qmaster and xxqs_name_sxx_execd log which OpenSSL library they loaded.

For details see the *Installation Guide*, chapter **"Enabling TLS Encryption"**.

(Available in Open and Gridware Cluster Scheduler.)

### Jobs Rescheduled When the User Lookup Fails

When xxqs_name_sxx_execd starts a job, it looks up the password entry of the job owner. Up to now, every
failed lookup put the job into error state with the message "Either the user does not exist or NIS error!".
xxQS_NAMExx now tells the two cases apart:

* **The user does not exist on the execution host.** The job is put into error state, as before. The
  message says that the user does not exist.
* **The lookup itself failed**, e.g. because the NIS or LDAP server was not reachable. The job is no longer
  put into error state. It is rescheduled and can start again once the name service answers. The message
  and the log of xxqs_name_sxx_execd name the user and the error that the lookup returned.

A lookup that fails because of the name service is retried up to 10 times, one second apart. A lookup of a
user, group, uid or gid that does not exist is no longer retried and returns at once.

(Available in Open and Gridware Cluster Scheduler.)

### Devices of a Job in qstat, qacct and the Accounting Record

The devices a job may access through the `devices` characteristic of its granted resource map instances are now
shown while the job runs and kept after it has finished:

* `qstat -j` shows them in the line `granted_devices`, per host, each device with its access mode:

  ```
  granted_devices           1:   node01=(/dev/nvidia0:rw /dev/nvidiactl:r),node02=(/dev/nvidia1:r)
  ```

* The accounting record in the JSONL format, in the accounting file and in the reporting file, contains them
  in the attribute `granted_devices`: the record of a job or of a task of a parallel job the devices on its
  host, the summary record of a parallel job (*accounting_summary*) the devices on all hosts of the job.
* `qacct -j` shows them in the line `granted_devices`, in the format of `qstat -j`.

(Available in Gridware Cluster Scheduler.)

### Example: Multi-Node MPI Jobs in Apptainer Containers

The new directory `$SGE_ROOT/containerruntimes/apptainer` serves as an example of how to run tightly
integrated MPI jobs on several nodes from an Apptainer image. Open MPI is only needed in the image, not on
the hosts. The example contains a script which sets up a container queue, job scripts, image recipes for
Open MPI 4 and 5, and a README with instructions for administrators and users. It can be used as it is or
adapted to the needs of a site.

With the container queue of the example, a job is submitted like this:

```
qsub -l container -pe openmpi.pe 6 -par 2 -cwd -v OCS_IMAGE=/shared/images/openmpi5.sif \
     -b y mpirun my_program
```

The example works with MUNGE authentication and TLS encryption.

It also supports jobs with GPUs. The user adds the GPU request, e.g. `-l NVIDIA_GPUS=1`, and on every node the
job uses the GPUs which were granted there. `NVIDIA_GPUS` and `AMD_GPUS` are supported by default, other names
of resource maps can be configured. A job script shows how to run PyTorch on several nodes.

The directory `$SGE_ROOT/containerruntimes`, which also contains an example for enroot, was missing in the
packages up to now.

(Available in Open and Gridware Cluster Scheduler.)

### Sharing a Resource Map Identifier with shared=N

An identifier of a resource map can be shared by several jobs or tasks. Up to now this was
configured by repeating the identifier, and with characteristics every occurrence had to repeat the
whole list of characteristics. The new keyword `shared=N` in the brackets after an identifier says
that N jobs or tasks can share it:

```
$ qconf -mattr exechost complex_values 'gpu=8(0[shared=4] 1[shared=4])' node01
$ qconf -mattr exechost complex_values 'gpu=32(0-7[shared=4])' node01
$ qconf -mattr exechost complex_values \
     'gpu=8(0[devices=/dev/nvidia0:rw,shared=4] 1[devices=/dev/nvidia1:rw,shared=4])' node01
```

The amount counts the shared instances, so 8 identifiers with `shared=4` give an amount of 32.
Unlike a characteristic, `shared=` may be given on a range.

qconf now displays an identifier held more than once in this compact form, e.g.
`gpu=8(0 0 0 0 1 1 1 1)` is displayed as `gpu=8(0-1[shared=4])`. Both forms are accepted as input.
Scripts which parse the output of `qconf -se` have to expect the compact form. Classic spooling
keeps writing the repeated identifiers, so that the spool files stay readable for earlier
versions.

`shared` is a keyword inside the brackets of a resource map: it cannot be used as the name of a
characteristic, and it is refused in a resource map request.

(Available in Gridware Cluster Scheduler only.)

### RSMAP Characteristics and Device Isolation

A resource map (RSMAP) names the individual instances of a host resource — the GPUs in a node, its network interfaces, a pool of license seats — so that the scheduler can both count them and record which one each job received. Until now an instance was nothing more than a name. Anything an administrator knew about the hardware behind that name had to be encoded into the name itself and decoded again by a prolog script.

Instances can now carry **characteristics**: typed metadata attached to one specific instance. A characteristic describes what sets that instance apart from its siblings — the device file of a GPU, the memory on the card, its affinity to a CPU socket, the bandwidth of an interface. Characteristics are written in square brackets after the instance name and separated by commas:

```
gpu=2(gpu0[device=/dev/nvidia0,gpu_memory=80G] \
gpu1[device=/dev/nvidia1,gpu_memory=40G])
```

Every characteristic name must be defined as a complex before it can be used, and the type of that complex determines how the value is parsed: `gpu_memory=80G` is read as a *MEMORY* value, a bandwidth as *INT*, a device path as *RESTRING*. The characteristics of an instance follow that instance through the scheduler, so a job is told which GPU it was granted along with everything the administrator recorded about it.

The first consumer of this mechanism is **device isolation**. A characteristic named `devices` lists the device files a job may use, together with the access mode for each. When the job starts, `sge_execd` passes that list to `sge_shepherd`, which hands it to systemd as the `DeviceAllow` property of the job's scope and sets `DevicePolicy` to `closed`. The job then sees only the devices belonging to the GPU it was actually granted; the remaining GPUs on the host are invisible to it.

Configuring a two-GPU node:

```bash
$ qconf -mattr exechost complex_values \
  'gpu=2(gpu0[devices=/dev/nvidia0:rw;/dev/nvidiactl:r] \
         gpu1[devices=/dev/nvidia1:rw;/dev/nvidiactl:r])' \
  node01
```

Within the `devices` value, a semicolon separates one device from the next and a colon separates a device from its access mode (`r`, `w` or `rw`). A device given without a mode defaults to read-only.

Two jobs each requesting `-l gpu=1` are then granted different instances, and each is confined to the devices of the GPU it received:

```bash
$ qsub -l gpu=1 $SGE_ROOT/examples/jobs/sleeper.sh
Your job 21 ("Sleeper") has been submitted

$ systemctl show ocs8012.21.scope | grep ^Device
DevicePolicy=closed
DeviceAllow=/dev/nvidia0 rw
DeviceAllow=/dev/nvidiactl r
```

Long definitions may be split across lines with a trailing backslash; whitespace inside a characteristics block is ignored.

For the complete grammar, including how an instance may be listed more than once to model a shared device, see the **xxqs_name_sxx_complex(5)** and **xxqs_name_sxx_host_conf(5)** man pages. Device isolation is described in the *Administration Guide* chapter **"Systemd Integration"**.

(Available in Gridware Cluster Scheduler only.)

### Postgres Spooling Backend

Gridware Cluster Scheduler 9.1.3 introduces **PostgreSQL** as a third xxqs_name_sxx_qmaster spooling backend, joining the existing *classic* (filesystem) and *berkeleydb* options. The new backend stores the cluster's spool state in a remote PostgreSQL database, removing the BerkeleyDB environment lock and the NFS quirks that surround it.

Key characteristics:

- **ACID-compliant shared store.** All spool writes go through a PostgreSQL transaction. Two tables — `config` and `jobs` — hold the byte-identical CULL pack format used by the BerkeleyDB backend.
- **High availability.** Multiple shadow masters share the same PostgreSQL instance. The qmaster spool directory still lives on a shared filesystem because sge_shadowd polls a heartbeat file there, but the bulk of the state (configuration, jobs, queues, sharetree, …) is reached over TCP — no BerkeleyDB environment directory on NFS.
- **Single-role provisioning.** A PostgreSQL superuser creates one role and one database owned by that role; `spoolinit init` (run automatically by `inst_sge -m`) creates the schema. No cross-role GRANT setup is required.
- **Credential handling via libpq `.pgpass`.** The `bootstrap` file is world-readable, so embedding `password=` in `spooling_params` is rejected. Operators point `passfile=` at a 0600 `.pgpass` owned by the qmaster user; the installer can write this file as part of `inst_sge -m`.
- **Backup and restore.** `inst_sge -bup` and `-rst` add postgres arms that drive `pg_dump`/`psql` (with `--single-transaction` so restores are all-or-nothing) and copy the `.pgpass` alongside the dump for a complete round-trip.
- **Upgrade.** `inst_sge -upd` carries an existing postgres spool forward by truncating the spool tables (preserving the `__schema_version` row) so the upgraded qmaster starts from a clean slate against the same database. The same upgrade procedure also lets operators **switch to postgres from any other spooling method** (classic or berkeleydb) without a separate migration step — choose `postgres` at the spooling-method prompt and supply the connection parameters; the upgrade discards the old on-disk spool and populates a fresh PostgreSQL schema.
- **Configurable via libpq conninfo.** Standard libpq keywords (host, port, dbname, user, sslmode, sslcert/sslkey/sslrootcert, keepalives_*, connect_timeout) plus the xxQS_NAMExx extension `retry_max_seconds=` are accepted in `spooling_params`. See `sge_bootstrap(5)` for the keyword reference.

For provisioning steps, conninfo syntax, troubleshooting, and the HA story, see the *Installation Guide* chapter **"PostgreSQL Spooling"** and the *Administration Guide* chapter **"High Availability and Reliability"**.

(Available in Gridware Cluster Scheduler only.)


### Stored Procedures for Status Query Commands

Version 9.2 introduces stored procedures for status query commands. Instead of having command line clients issue
multiple individual GDI requests to collect and assemble data, a stored procedure encapsulates the entire data
collection, filtering, and output rendering on the server side. The client sends a single `GET_PROCEDURE` request;
the qmaster executes the procedure and returns the fully formatted result.

**Benefits**

- **Reduced network overhead**: A single round-trip replaces the multiple GDI requests previously required per
  command invocation. For example, `qstat -f` previously triggered up to 15 individual object fetches; it now
  issues a single request.
- **Server-side rendering**: Output formatting (plain text, XML, JSON) is performed inside the qmaster, eliminating
  the need for clients to fetch raw object data and format it locally.
- **Consistent output**: Because formatting is centralized, all clients — command line, DRMAA, REST API — receive
  identical, well-defined output for the same query.
- **Better scalability**: Fewer GDI requests per command invocation reduces contention on the qmaster under high
  query load.

**Architecture**

Stored procedures follow a model-view-controller pattern:

- *Parameter*: The client serializes its command-line arguments and options into a parameter bundle and transmits
  them as part of the `GET_PROCEDURE` GDI request.
- *Model*: The server-side model runs inside the qmaster process and reads data directly from the in-memory master
  object lists, without additional GDI round-trips.
- *View*: A format-specific view (plain text, XML, or JSON) renders the collected data into the final output.
- *Controller*: Orchestrates model and view, applies filtering, and returns the rendered response to the client.

**Access Control**

Stored procedures respect the same role-based access control as regular GDI GET requests. The qmaster verifies
the authenticated identity of the requesting user and host before executing a procedure.

**Available Procedures**

The following status query commands have been converted to use stored procedures:

- *qstat* — job and queue status (variants: default format, cluster queue format, job format, qselect)
- *qhost* — host and resource information
- *qrstat* — advance reservation status
- *qquota* — resource quota information

(Available in Open and Gridware Cluster Scheduler.)

### Faster Host Group Resolution in Resource Quota Matching

Resource quota rules whose scope is a host group used to be expensive to evaluate. Answering *"is host H a
member of @group"* meant walking the group's members, including any nested groups, and the scheduler asks that
question once per host, per rule, per pending job category, on every scheduling run. The cost therefore grew
with the size of the host group rather than with the number of rules.

Version 9.2 keeps the resolved host set with the host group object itself and refreshes it when the group or
any group it references changes, so a membership test is a lookup instead of a walk. Admin and submit hosts
also became host groups in this release (see the *Compatibility Notes*), which means they resolve through the
same cached path.

**Measured effect.** The numbers below are the *additional* scheduler run time attributable to three resource
quota rules — each scenario measured against a "no resource quotas" baseline on the same cluster, because the
absolute run time depends on the cluster. 1000 hosts, 4 host groups, 50 pending job categories, 3 rules, three
samples per scenario:

| Host scope of the three rules | 9.1 | 9.2 |
|---|---|---|
| a small group of real hosts | +0.39 s | +0.16 s |
| a nested group resolving to 1000 hosts | +5.96 s | +0.45 s |
| two overlapping groups of 500 hosts | +9.53 s | +0.28 s |
| a host group pattern (`@flat_*`) | +5.79 s | +0.62 s |

The gain grows with the size of the host group, which is where the old behaviour hurt most: rules over a small
group were already cheap, while rules over a large or nested group dominated the scheduling run. Clusters that
express resource quotas over large host groups benefit most; clusters without resource quotas are unaffected,
since the baseline itself is unchanged.

Individual samples varied by at most 0.09 s within a scenario, so the differences above are well outside the
measurement noise. As always with scheduler timings, treat them as the shape of the improvement on a
comparable configuration rather than as a figure your cluster will reproduce exactly. The two releases were
measured on the same six hosts with the same cluster configuration.

(Available in Open and Gridware Cluster Scheduler.)

### The Host List of a Cluster Queue Is a Host Group

The hosts of a cluster queue used to be a list on the queue itself -- a second way of writing down a set of
hosts, next to host groups, with its own commands and its own rules. Version 9.2 makes it a host group like
any other: every cluster queue owns one, named after the queue with a doubled `@` as prefix, and the
*hostlist* line of the queue configuration is that group's member list.

Nothing has to be learned for it. `qconf -sq` and `qconf -mq` show and write the *hostlist* exactly as before.
What is new is that the same list can be reached with the host group commands -- `qconf -mhgrp @@all.q` edits
the hosts of *all.q* -- and that it accepts everything a host group member list accepts. The group is created
and removed with its queue, and belongs to it: it cannot be added, deleted or referenced on its own.

The one visible consequence is that `qconf -shgrpl` now lists one entry per cluster queue in addition to the
host groups you defined; see the *Compatibility Notes*.

(Available in Open and Gridware Cluster Scheduler.)

### The Default Queue Follows the Execution Host List

A new cluster no longer needs the host group `@allhosts` to keep its default queue complete. The default queue
*all.q* references `@exec_hosts`, which the qmaster maintains from the execution host list, so every execution
host gets an *all.q* queue instance as soon as it is added. The installation of an execution host no longer
asks about a queue; it only sets the slots of the new queue instance to the number of processors of the host.

Whoever relies on `@allhosts` answers the new question of the qmaster installation with *yes*, or sets
`CREATE_ALLHOSTS_HOSTGROUP="true"` for the automatic installation, and gets the previous setup. Upgraded clusters
keep their configuration; see the *Upgrade Notes* and the *Compatibility Notes*.

(Available in Open and Gridware Cluster Scheduler.)

### X11 Forwarding for Interactive Jobs

The builtin Interactive Job Support (IJS) mode now supports X11 forwarding for qrsh(1) and qlogin(1).
When a user adds the `-X` flag, graphical applications launched inside the interactive session display on
the user's local X server, regardless of which execution host the job runs on.

**How it works**

1. The qrsh(1) or qlogin(1) client reads the MIT-MAGIC-COOKIE-1 for the local display from the user's
   Xauthority database and transmits it to the shepherd as part of the session setup.
2. The shepherd creates a Unix-domain proxy display at `/tmp/.X11-unix/XN` on the execution host
   (N >= 10, first available), writes a matching Xauthority entry for the proxy display into the job
   owner's `~/.Xauthority`, and injects `DISPLAY=:N.0` into the job environment before the job starts.
3. When an X client inside the job opens a connection to the proxy display, the shepherd relays the X11
   protocol stream back through the commlib connection to the qrsh(1) or qlogin(1) client, which forwards
   it to the real X server.

The proxy display socket and the Xauthority entry are cleaned up automatically when the job ends.

**Usage**

    qrsh -X -b y xterm
    qlogin -X

If `DISPLAY` is not set in the submitting environment, qrsh(1) and qlogin(1) skip X11 setup and proceed
normally without forwarding, so `-X` is safe to use even on headless submit hosts.

X11 forwarding requires builtin IJS mode (`rsh_command builtin` / `qlogin_command builtin` in the global
configuration). It is not available with the legacy ssh/rsh transport.

(Available in Open and Gridware Cluster Scheduler.)

### Port Range for qrsh and qlogin

When a user submits an interactive job via qrsh(1) or qlogin(1), the client binds a TCP listen socket and
passes the port number to the shepherd, which connects back to it once the job starts. By default the operating
system selects any free ephemeral port for this purpose. In environments with strict firewall rules between the
submit host and the execution hosts — where only a specific port range is permitted through the firewall — this
uncontrolled port selection prevents interactive jobs from working at all.

A new global configuration parameter `port_range` addresses this by restricting the TCP ports that the qrsh(1)
and qlogin(1) client may bind to. Administrators configure the same port range in both the scheduler and the
firewall, ensuring that the connect-back port is always within the allowed range.

The parameter accepts a comma-separated list of range expressions of the form `n-m` or `n-m:s`, where `s` is an
optional step. For example:

    port_range  50100-50200
    port_range  50100-50200:2,51000-51100

The client tries each port in the configured ranges sequentially and binds to the first available one. If no
port is free the client exits with an error. When the parameter is `NONE` or not configured, the operating
system assigns a free ephemeral port automatically, preserving the previous behaviour.

`port_range` applies to both the builtin IJS mode and the legacy ssh/rsh mode and can be set or changed with
`qconf -mconf` without restarting any daemon.

(Available in Open and Gridware Cluster Scheduler.)

### Reconnect to Running Interactive Sessions (qrsh -reconnect)

Interactive jobs (`qrsh`, `qlogin`) historically died the moment the client connection dropped — a laptop
suspend, VPN hiccup, or accidental terminal close meant the whole session was gone, including any
long-running work inside it. The new reconnect feature lets the user pick the session back up from any submit
host as long as the job is still alive.

Two pieces work together:

* **Grace period at the shepherd.** A new global configuration parameter `ijs_reconnect_timeout` in
  `qmaster_params` declares how long (in seconds) the shepherd holds an interactive job alive after an
  unexpected client disconnect. During this window the shepherd `SIGSTOP`s the job and polls for a reconnect.
  When the timeout expires without a reconnect, the job is killed as before. The default is `0` (disabled —
  pre-9.2.0 behaviour preserved).

* **`-reconnect <job_id>` client mode** (qrsh and qlogin). A new client mode that asks qmaster to broker a
  reconnect to a running job that the caller owns. qmaster validates ownership, generates a single-use token,
  relays the new client's listen address and the token to the execd that runs the job, and returns the token
  to the client. The waiting shepherd reads the relayed info, opens a fresh commlib connection back to the
  new client, presents the token, and on a match `SIGCONT`s the job and resumes the PTY bridge. The original
  client is fully replaced by the new one — keystrokes and output now flow to the new terminal.

Example:

    # Administrator: allow 5 minutes for users to recover from disconnects
    qconf -mconf global   # qmaster_params: ijs_reconnect_timeout=300

    # User on laptop:
    $ qrsh                # job 1234 starts, user is working in shell ...
    # ... VPN drops, terminal disappears ...

    # User reconnects to office network and runs from any submit host:
    $ qrsh -reconnect 1234
    # ... same shell, same working directory, same processes still running ...

The handshake uses a one-time token brokered by qmaster, so the reconnect request must come from the job
owner; another user with the job id cannot hijack the session. commlib TLS (already used for IJS in 9.1.0)
protects the wire. The original client's listen port and the reconnect client's listen port both use the
configured `port_range`, so firewall rules established for the initial session continue to apply.

The grace period uses systemd cgroup freeze when the systemd integration is active — the job is paused
without losing any in-memory state, and resumes seamlessly on reconnect.

When the IJS keepalive (`ijs_keepalive_interval`, `ijs_keepalive_count`) declares the connection dead, qrsh(1)
and qlogin(1) restore the terminal and exit with status 255, as ssh(1) does on a lost connection; a manual `~.`
disconnect exits with status 0.

(Available in Open and Gridware Cluster Scheduler.)

### -suspend_remote Is a Job Attribute

The `qrsh`/`qlogin` option `-suspend_remote yes|no` decides whether Ctrl+Z in an interactive session also stops
the whole remote job with `SIGSTOP`. Up to 9.1 only the interactive client knew the value. It is now stored with
the job:

* Client and server JSVs see it as parameter *suspend_remote* (`y` or `n`, only when it was specified) and can
  set or delete it, e.g. to forbid remote suspension for some projects.
* `qstat -j` shows it in the `effective_submit_cmd_line`.
* The shepherd delivers the explicit `SIGSTOP` only when the job's value is *yes*, so a value changed by a JSV
  is enforced, whatever the client asks for. Tasks of `qrsh -inherit` in a job without the option still follow
  the option of `qrsh -inherit`.
* `qrsh -reconnect` and `qlogin -reconnect` continue with the job's value. A `-suspend_remote` on the reconnect
  command line that differs from it is rejected.

(Available in Open and Gridware Cluster Scheduler.)

### File-Based Bulk Configuration and Export with qconf

`qconf` gains a complete file- and directory-based interface for the cluster's configuration objects.
Operations that previously worked on a single object through an interactive editor can now be driven from
files and whole directories in a single command, making cluster configuration scriptable, idempotent, and
well suited to backup, migration, and external configuration management.

**Bulk add, modify and delete**

The file-based add (`-A<obj>`), modify (`-M<obj>`) and delete (`-D<obj>`) operations now accept either a single
file or a directory of files. A directory is processed as one batch — every object in it is applied in a single
request, and a one-line summary reports how many objects were processed and how many failed. The name-list
delete (`-d<obj> a,b,c`) removes several objects in one call. These operations are available for all
configuration object types: calendars, complex entries, checkpointing environments, host and global
configurations, execution hosts, host groups, parallel environments, projects, cluster queues, resource quota
sets, usersets and users, plus the share tree and scheduler configuration.

**Substantially faster for large configurations**

Because a directory becomes one request instead of one per object, the difference grows with the number of
objects. Creating 250 execution hosts on a 9.2 test cluster took about **3.0 s as 250 individual calls and
0.06 s as a single directory request** — roughly a factor of 50. The saving is in the round trips, so it
applies to every object type and scales with the batch: building a simulated cluster of 1000 execution hosts
dropped from several minutes to about 8 seconds.

This matters for cluster installation and migration, for restoring a saved configuration, and for
configuration-management tools that re-apply a whole directory on every run.

**Add and modify are interchangeable (upsert)**

`-a`/`-A` and `-m`/`-M` no longer fail depending on whether an object already exists. Applying a file creates the
object if it is missing and modifies it if it is present, so re-applying the same file is idempotent and safe to
repeat — the behaviour external configuration-management tools rely on. Likewise, deleting an object that no
longer exists is reported and skipped rather than treated as an error.

**Configuration export (`-S<obj>`)**

A new save operation, `-S<obj>`, is the inverse of the file-based add: it writes objects to re-importable files.
`qconf -Sq queues/` exports every cluster queue to its own file, named after the queue, and `qconf -Aq queues/`
reads them all back. Exported files use exactly the format the importer reads, so a complete cluster
configuration can be exported, edited or placed under version control, and re-applied unchanged. A single object
can be exported by name (for example `qconf -Sprj myproject`).

**Safety for batch operations**

- `-dry` previews exactly what a directory-based add or delete would do, including the reference checks below,
  without changing anything.
- `-strict` validates a whole directory first and applies nothing if any file is malformed, names an object that
  neither exists nor is part of the same request (a host group, user set, project, parent role, complex attribute,
  subordinate queue, ...), or would create a cycle of host groups or roles. Without `-strict`, only the objects
  failing these checks are refused and the rest is applied.
- `-y` is required to overwrite an existing export file and to skip the confirmation prompt of a directory-wide
  delete. Without it `qconf` exits non-zero when a file is not overwritten or the delete is not confirmed.
- Object names that are not valid file names, or that would collide on a case-insensitive file system, are
  rejected during export rather than silently altered.

**Structured JSON format (`-fmt json`)**

The show (`-s<obj>`), file-based add/modify (`-A`/`-M`) and export (`-S`) operations accept `-fmt json`, which
emits and reads a structured JSON representation with natively typed values (numbers, booleans, nested arrays)
validated against published JSON schemas. This makes qconf output and input directly consumable by external
tooling such as `jq`, scripts and configuration-management frameworks, instead of the traditional flat-file
format. The default remains the classic ASCII format.

**Usage**

    # Back up every queue, edit, and re-apply
    qconf -Sq queues/
    qconf -Aq queues/

    # Apply a whole directory of host configurations in one batch
    qconf -Mconf hosts/

    # Preview a bulk delete without performing it
    qconf -dry -Dq queues/

    # Export and re-import in structured JSON
    qconf -fmt json -Sp pes/
    qconf -fmt json -Ap pes/

Together these changes let administrators treat cluster configuration as files that can be exported, diffed,
stored in version control, and re-applied — the foundation for managing a cluster's configuration with standard
configuration-management workflows.

(Available in Open and Gridware Cluster Scheduler.)

### Retained Finished Jobs

Version 9.2 removes the pre-existing *zombie jobs* mechanism (CS-1905) and replaces it with a stronger
finished-job history that keeps finished jobs / array tasks in the job list for a configurable window. Operators
and `qstat`-consuming integrations regain visibility into recently completed work with the full job / PE-task
aggregate detail, `deleted_by` attribution, `qresub` reachability, and JSON/XML support — capabilities the older
zombie shape did not carry.

**How it works**

Two global configuration attributes control retention:

- `finished_jobs_keep_time` (*time*, default `0` = disabled) — how long a finished job / array task is kept
  before it is pruned, measured from its `end_time`.
- `finished_jobs_max` (*int*, default `0` = disabled) — an upper bound on the total number of retained finished
  jobs / array tasks; the oldest are pruned first when the count exceeds this value.

When either is non-zero, retention is on and pruning follows the "whichever bites first" rule. When both are `0`
the feature is off and finished jobs / array tasks are removed from the job list immediately, preserving the
pre-9.2 behaviour.

Two further `qmaster_params` sub-keys control sweep cadence and per-tick prune cap:

- `FINISHED_JOBS_SWEEP_INTERVAL` (*time*, default `00:00:10`) — how often the sweep fires.
- `FINISHED_JOBS_SWEEP_BATCH` (*int*, default `100`) — how many entries the sweep may prune per tick; the sweep
  releases and re-acquires the qmaster global lock between batches so a large drain does not hold the lock for
  an unbounded time.

All four parameters change effect immediately via `qconf -mconf` without restarting any daemon. See
`sge_conf(5)` for the full reference including sizing notes for memory, spool I/O, and startup impact.

**qstat surface**

- `qstat -s f` renders one summary row per job whose tasks include a retained finished one; retained finished
  jobs / array tasks show the new state character `f`.
- `qstat -s f -g d` drills to per-task rows for retained arrays; `qstat -j <jid>` shows the retained detail
  including an `end_time` row.
- `qstat -s a` (the "all" shortcut) now includes retained finished jobs in addition to pending/running/suspended/held.
- `qstat` without the `-s` option is unchanged: `p|r|s` only — retained finished jobs must be requested
  explicitly with `-s f` or `-s a`.
- `-fmt json` and `-fmt xml` emit the retention block under the key/tag `jobs_finished_retained` /
  `<finished_retained>`.

**qresub, qalter, qhold, qrls, qmod, qdel**

- `qresub <jid>` on a retained finished job / array task resubmits it as a new job — the retained history is
  preserved.
- `qalter`, `qhold`, `qrls`, and `qmod` return an informational answer against a retained finished job / array
  task (*"job N is already finished; modification requests are not applied"*) and leave the retained entry
  unchanged.
- `qdel` on a retained finished job / array task is a no-op; the retained entry is pruned by the sweep, not by
  `qdel`.

**Removal of `qstat -s z`**

The zombie-jobs list is gone, and with it the `qstat -s z` option. Callers that relied on `-s z` should switch
to `-s f` (retained finished jobs) or, for accounting history beyond the retention window, `qacct(1)`.

(Available in Open and Gridware Cluster Scheduler.)

### Hardened Job Submission Verifier (JSV) Protocol

The JSV protocol and the JSV libraries were hardened against values that could change the meaning of a protocol
line, and environment values are now escaped in both directions; see
[Upgrade Notes](06_upgrade_notes.md) for what this means for JSVs that implement the protocol themselves.

### Hostname Patterns in Host Groups

A host group member has always named a host, or referenced another group. It can now also
**describe** a set of hosts: an entry written with the reserved prefix `host:` is a *matcher*, and
every host whose name fits the pattern is a member — whether or not the cluster has ever heard of
that host.

```bash
$ qconf -aattr hostgroup hostlist 'host:gpu*' @gpu_nodes

$ qconf -shgrp @gpu_nodes
group_name @gpu_nodes
hostlist host-0002.lab.hpc-gridware.com host:gpu*
```

*host-0002* is a member because it is named; every host called *gpu...* is a member because it is
described.

The case this exists for is the node that enrols itself. A freshly started instance cannot be
admitted, because it is not an execution host; and it cannot become an execution host, because the
command that would make it one has to come from an admitted host. A matcher in the group closes
that circle in the configuration: the node is a member on its first request, and nothing has to be
entered for it.

Two views, where there used to be one. `qconf -shgrp` shows the definition, `-shgrp_resolved`
shows which of the *configured* hosts are members — and names the matchers beside them, because a
list of configured hosts cannot answer who would be admitted:

```bash
$ qconf -shgrp_resolved @gpu_nodes
host-0002.lab.hpc-gridware.com
matchers: host:gpu*
```

A new switch answers the question the definition stops answering by inspection once a group
carries several matchers — by what is this host a member:

```bash
$ qconf -shgrp_why @gpu_nodes gpu007
gpu007 is a member through the matcher "host:gpu*"
```

Its exit value distinguishes member from non-member, so it can be used in a control flow without
parsing the output.

A matcher is allowed in `@admin_hosts` and `@submit_hosts`, and there it is a standing grant that
no longer comes with an administrative act per host. The qmaster warns when the first one enters
such a group, and a pattern that admits *every* host is warned about wherever it stands. A
catch-all that arises only because the domain handling truncated the pattern is refused — nobody
decided that one. See the security chapter of the administration guide before putting a matcher
into `@admin_hosts`.

The notation is accepted in resource quota host filters too, where `host:gpu*` means the same as
`gpu*`; the spelling without the prefix stays valid and nothing is deprecated. The prefixes `ip:`
and `ip6:` are reserved system-wide and rejected in this version, so that address ranges can be
added later without a second notation.

Cost, for a cluster that configures no matcher: nothing. Every mechanism is conditional on one
being present. And for a cluster that does configure one, measured rather than estimated:

| | |
|:---|:---|
| a request from a host admitted through a matcher | **0.4 µs** from the cache, against 17 µs for the full walk — a factor of 40 |
| a request from a host no matcher fits | **15 µs**, about 66 000 per second; such a host is not cached, by design |
| a resource quota filter naming a matcher-carrying group | **unchanged** — it reads the resolved membership and never runs the walk |
| an execution host arriving or departing | about **1 ms per matcher-carrying group**, at a few hundred groups in total |

The last row is the only ongoing cost the feature adds, and it is the one to keep an eye on,
because it is paid on every arrival and every departure. In practice it disappears into the
round trip for a long while: on a test cluster, adding and removing an execution host took
about 70 ms whether 0, 4 or 16 matcher-carrying groups were configured. It becomes the larger
half of that round trip somewhere around 64 of them — which is the number to stay well below in
a fleet that starts and stops instances all day. 

See `sge_hostgroup(5)`, `sge_types(1)`, `qconf(1)` and `sge_conf(5)` — the last for
`matcher_cache_time`, which governs how long an admitted host is remembered.

(Available in Gridware Cluster Scheduler.)

### qmaster Reports Its Startup and Writes Only When It May Start

A large cluster can take xxqs_name_sxx_qmaster minutes to read its spooled data. Up to now, the qmaster did not
listen on its port during that time, so clients, xxqs_name_sxx_execd and xxqs_name_sxx_shadowd could not tell a
qmaster that was loading from one that was gone.

* **The qmaster listens at once and reports the status STARTING.** While it reads its spooled data, it refuses
  clients with a "service not ready" that says so, and the clients send their request again until their timeout is
  used up. `qping -info` shows the status *4* and the startup progress, for example
  `STARTING: phase 8/17 (jobs: debit in queues and parallel environments) takeable 123456`: the current phase,
  the number of phases, the name of the phase, whether the phase may be taken over, and a counter of the units of
  work done so far, which grows as long as the qmaster makes progress. At the end of the startup the qmaster logs
  how long each phase took.
* **The startup is staged.** While the qmaster loads, it does not write to its spool; objects it repairs on the
  way are changed in memory only. Right before it starts its threads, it reads the `act_qmaster` file again. If
  another host took over in the meantime, the qmaster exits without having written anything. Otherwise it writes
  the repaired objects, each once, and logs how many there were.
* **xxqs_name_sxx_shadowd follows the startup progress.** A shadow daemon asks the qmaster for its status
  before it takes over. A qmaster that reports STARTING is not taken over as long as its counter grows, however
  long its startup takes. Only when the counter has stood still for xxQS_NAME_Sxx_STARTUP_STALL_TIME seconds
  (new, default 300, at least 60) does the shadow daemon take over, and only in a phase in which the qmaster writes
  nothing outside its process; with Berkeley DB spooling it does not take over a starting qmaster at all. The
  qmaster it starts goes on only if the counter still stands at the same value; when in doubt, it exits and leaves
  the takeover to a later attempt. Keep the time generous: with the spool on NFS, a pause of the file server must
  not lead to a takeover. The shadow daemon now also reaches the qmaster in a cluster with TLS encryption; up to now
  its status request failed there, and it started a second qmaster for every qmaster whose heartbeat stood still.

See `qping(1)` and `sge_shadowd(8)`.

(Available in Open and Gridware Cluster Scheduler.)

[//]: # (Each file has to end with two empty lines)

