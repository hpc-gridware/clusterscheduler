# Upgrade Notes

## Mail Recipients: Mail Addresses Are Validated

The mail recipients of a job (`qsub -M`, `qalter -M`), of an advance reservation (`qrsub -M`), and
the *administrator_mail* of the global configuration are validated now
([CS-3731](https://hpc-gridware.atlassian.net/browse/CS-3731)). A mail address consists of a user
part and an optional host part (`user[@host]`). Both parts may contain only letters, digits and the
characters `.`, `-`, `_`, `+`, `%` and `@`, and must not begin with a `-`.

A job or advance reservation whose `-M` list contains an address with any other character is
rejected when it is submitted and when it is altered. A global configuration whose
*administrator_mail* contains such an address is rejected when the configuration is changed. Mail
addresses of the usual form, e.g. `jane.doe@example.com`, are unaffected; an address that was
accepted before but does not satisfy these rules has to be changed.

This closes a path by which a crafted mail address could be interpreted by the mail delivery agent
(the *mailer*, see xxqs_name_sxx_conf(5)) as a command line option, a pipe to a command, or a file
name, and thereby run a command on the host that sends the mail.

## Mail Program: Optional User

The *mailer* of the global and the host-local configuration accepts an optional prefix which names
the user the mail program is started as, e.g. `mailuser@/bin/mail`
([CS-3734](https://hpc-gridware.atlassian.net/browse/CS-3734)). Without the prefix nothing changes:
the mail program is started with the real user ID root if the daemons were started by root. Naming
an unprivileged user takes this privilege away from the mail program.

The user must exist on the master host and on all execution hosts which use the setting. If it does
not exist, no mail is sent and an error is written to the messages file of the daemon. A
xxqs_name_sxx_execd(8) of an older version takes the whole value as a path and cannot start the mail
program. Set the prefix after all hosts are updated, or only in the host-local configuration of
updated hosts.

## Limits of Parallel Jobs

The resource limits of a queue, e.g. *h_cpu*, *h_vmem* or *h_rss*, are limits per slot. For a
parallel job, xxqs_name_sxx_execd(8) and xxqs_name_sxx_shepherd(8) computed the limit of a task in
different ways ([CS-3017](https://hpc-gridware.atlassian.net/browse/CS-3017)):

- The shepherd multiplied *s_cpu*, *h_cpu*, *s_vmem*, *h_vmem*, *s_data*, *h_data*, *s_stack* and
  *h_stack* by the number of slots of the job on the host, for every task. With
  *master_forks_slaves* or *daemon_forks_slaves* the execution daemon had already multiplied them,
  so these tasks got the limit multiplied twice. *s_rss* and *h_rss* were not multiplied, so on a
  host with systemd *MemoryMax* and *MemoryHigh* came from a different value than the
  setrlimit(2) limits.
- The execution daemon compared the usage of all tasks of the job on a host together against the
  limit multiplied by the number of slots.

Now the execution daemon computes the limit of each task once, and the shepherd applies it as it is,
see xxqs_name_sxx_queue_conf(5). The master task of a loosely integrated parallel job, the master
task with *master_forks_slaves* and every slave task with *daemon_forks_slaves* get the limit
multiplied by the number of slots of the job on the host. Every other task gets the limit of a
single slot. A limit the job requests as a consumable of type JOB is not multiplied.

After the upgrade, these tasks get a lower limit than before:

- a task of a tightly integrated parallel job without *master_forks_slaves* or
  *daemon_forks_slaves*, for the limits the shepherd used to multiply;
- the master task with *master_forks_slaves* and every slave task with *daemon_forks_slaves*,
  which no longer get these limits multiplied twice;
- the master task with *daemon_forks_slaves* but without *master_forks_slaves*, which got the
  limit of all slots on the master host before, also *s_rss* and *h_rss*.

A job whose tasks used more than their new limit is killed.

## Jobs Reaching their Memory Limit under systemd

On a host which runs its jobs under systemd control, the lower of *h_rss* and *h_vmem* is the
*MemoryMax* of the job's scope. When a job reaches it, the memory cgroup OOM killer kills a process
of the job. Job scopes are delegated units, and for those systemd defaults *OOMPolicy* to
*continue*: the job kept running and ended with its own exit status, a *DefaultOOMPolicy* set in
the systemd configuration does not apply.

On hosts with cgroup v2 and systemd 252 or newer, xxqs_name_sxx_shepherd(8) now sets
*OOMPolicy=kill* on the job's scope ([CS-3020](https://hpc-gridware.atlassian.net/browse/CS-3020)).
The OOM killer kills all processes of the job at once, the job ends with exit status 137 and
failed 100, and the abort mail is sent if the job requested it. Jobs which used to survive the
OOM kill of one of their processes now end as failed. Older systems are not affected.

The accounting record of such a job shows *deleted_by* `oom-killer@<host>`
([CS-3022](https://hpc-gridware.atlassian.net/browse/CS-3022)), so that a workflow manager can
tell an OOM kill from other failures. When the qmaster deletes a parallel job because one of its
tasks failed, the records of the other tasks now show who ended that task, e.g. `oom-killer@<host>`
or `execd@<host>`. A task of a parallel job which the execution daemon or the OOM killer ended
itself shows that cause in its record, also when the job was deleted for another reason.

systemd keeps the scope of a job which the OOM killer ended in the failed state. Such scopes used
to stay loaded until an administrator ran `systemctl reset-failed`, and a later job with the same
job id failed to start. xxqs_name_sxx_execd(8) now resets the scope of a job after its epilog has
run ([CS-3021](https://hpc-gridware.atlassian.net/browse/CS-3021)), and xxqs_name_sxx_shepherd(8)
resets a failed scope left over from an earlier job with the same id before it starts the job.

## TLS: Private Keys Move Below the Cell

The private keys of the daemons used to be stored in `/var/lib/ocs/<qmaster_port>/private`. The path now also
contains the cell: `/var/lib/ocs/<qmaster_port>/<cell>/private`. The port alone did not identify an
installation, so two clusters using the same port - a side-by-side upgrade after the switch over, or a
reinstallation into another cell - shared the directory, and the one that did not write the key failed to start
with *key values mismatch*
([CS-2487](https://hpc-gridware.atlassian.net/browse/CS-2487)).

Nothing has to be done for the upgrade: the daemons notice that the key of their certificate is not in the new
place, and create certificate and key anew on the first start. The old files stay behind and are no longer read.
They can be removed once every daemon on the host has been started with the new version:

    rm -f /var/lib/ocs/<qmaster_port>/*.pem /var/lib/ocs/<qmaster_port>/private/*.pem

Removing them is not done automatically - xxQS_NAMExx does not delete key material it may not have created
itself.

## GDI Request Limits

If your cluster uses `gdi_request_limits` with rules targeting *qstat*, *qhost*, *qrstat*, or *qquota* by specific
object type, those rules must be updated after upgrading to version 9.2. See the
[Compatibility Notes](07_compatibility_notes.md#gdi-request-limits-for-status-query-commands) for details and
replacement examples.

The object types *MANAGER* and *OPERATOR* have also been removed from `gdi_request_limits`. The upgrade
procedure removes any rule that uses them automatically (managers and operators are access lists now; limit
them via the *USER_SET* object instead). See the
[Compatibility Notes](07_compatibility_notes.md#object-types-manager-and-operator-removed).

The same applies to the object types *AHOST* and *SHOST*, removed in 9.2 because admin and submit hosts are
host groups now. Any rule using them is removed by the upgrade procedure as well; limit these operations via
the *HGROUP* object instead. See the
[Compatibility Notes](07_compatibility_notes.md#object-types-ahost-and-shost-removed).

## Zombie Jobs Removed, Replaced by Finished-Job Retention

Version 9.2 removes the pre-existing *zombie jobs* mechanism. The `qstat -s z` option is gone. The retention
feature that replaces it (see the *Retained Finished Jobs* section in
[Major Enhancements](03_major_enhancements.md#retained-finished-jobs)) is **off by default** — both
`finished_jobs_keep_time` and `finished_jobs_max` default to `0`.

To restore visibility of recently completed jobs after the upgrade, set either or both tunables via
`qconf -mconf`, for example:

    finished_jobs_keep_time  01:00:00
    finished_jobs_max        1000

and query with `qstat -s f`. See sge_conf(5) for the two additional `qmaster_params` sub-keys
(`FINISHED_JOBS_SWEEP_INTERVAL`, `FINISHED_JOBS_SWEEP_BATCH`) that control sweep cadence and per-tick prune cap,
plus sizing notes for memory, spool I/O, and startup impact.

Callers that previously scraped `qstat -s z` output should switch to `qstat -s f` (retained finished jobs) or
`qacct(1)` for history beyond the retention window.

## Classic Spooling: Configuration Moved into the Spool Directory

For clusters using *classic* spooling, the global and per-host configurations are now spooled in a `configs`
directory under the qmaster spool directory (and the scheduler configuration as a file there) together with
all other objects, instead of in `$SGE_ROOT/$SGE_CELL/common`. Consequently the `spooling_params` entry in
the `bootstrap` file is now a single qmaster spool directory path; the obsolete two-argument form
`<common_dir>;<spool_dir>` is rejected and qmaster will not start with it.

The upgrade procedure handles this automatically: it rewrites `spooling_params` to the single spool directory
and the configuration is re-spooled there. No manual action is required. If you maintain the `bootstrap` file
by other means, update `spooling_params` to the qmaster spool directory path before starting the upgraded
qmaster.

## Managers and Operators Are Stored as Access Lists

Managers and operators are no longer stored in the `managers` and `operators` files of the qmaster spool
directory. They are now the members of two reserved access lists (usersets) named `manager` and `operator`,
spooled with all other access lists. See the
[Compatibility Notes](07_compatibility_notes.md#managers-and-operators-are-reserved-access-lists) for what
this changes at the user interface.

The regular upgrade procedure (`inst_sge -upd`) handles the migration automatically: the existing managers
and operators are dumped from the old cluster and re-added to the upgraded one, where they are stored in the
reserved access lists. No manual action is required, and the old `managers`/`operators` files are simply no
longer used. As always, the upgrade procedure has to be run — replacing only the binaries is not a supported
way to install a new version.

**If your cluster uses an access list named `manager` or `operator`**, it must be renamed before the
upgrade, because those two names are now reserved. The upgrade detects this and aborts with an explanatory
message while the old cluster is still untouched, so that no half-migrated cluster can result.

Such an access list cannot be carried over automatically: everything that references it — the
`user_lists`/`xuser_lists` of queues, hosts, parallel environments and the cluster configuration, the
`acl`/`xacl` of projects, and resource quota sets — would silently resolve to the reserved manager or
operator list after the upgrade, and with that to different access rights. Rename the access list in the old
cluster, adapt the objects that reference it, and start the upgrade again.

## Admin and Submit Hosts Are Stored as Host Groups

Administrative hosts and submit hosts are no longer stored in the `admin_hosts` and `submit_hosts` entries of
the qmaster spool directory. They are now the members of two reserved host groups named `@admin_hosts` and
`@submit_hosts`, spooled with all other host groups. A third reserved group, `@exec_hosts`, mirrors the
execution host list and is maintained by the system. See the
[Compatibility Notes](07_compatibility_notes.md#admin-and-submit-hosts-are-reserved-host-groups) for what this
changes at the user interface — in short, very little: the command line interface and its messages are
unchanged.

The regular upgrade procedure (`inst_sge -upd`) handles the migration automatically: the existing admin and
submit hosts are dumped from the old cluster and re-added to the upgraded one with `qconf -ah`/`-as`, where
they are stored in the reserved host groups. No manual action is required, and the old `admin_hosts` and
`submit_hosts` spool entries are simply no longer read. As always, the upgrade procedure has to be run —
replacing only the binaries is not a supported way to install a new version.

**If your cluster uses a host group named `@admin_hosts`, `@submit_hosts` or `@exec_hosts`**, it must be
renamed before the upgrade, because those three names are now reserved. Host groups existed long before these
names were reserved, so nothing prevented such a name previously. The upgrade detects this and aborts with an
explanatory message while the old cluster is still untouched, so that no half-migrated cluster can result.

Such a host group cannot be carried over automatically: everything that references it — the *hostlist* of
cluster queues and of other host groups, and the scopes of resource quota sets — would silently resolve to the
reserved group after the upgrade, and with that to a different set of hosts and different access rights.
Rename the host group in the old cluster, adapt the objects that reference it, and start the upgrade again.

Compare `qconf -shgrp_resolved` before and after the rename to confirm the intended host set.

## The Host List of a Cluster Queue Is Stored as a Host Group

A cluster queue no longer stores a host list of its own. Every queue owns a host group named after it with a
doubled `@` as prefix -- `@@all.q` for *all.q* -- and that group's member list is the queue's host list. See the
[Compatibility Notes](07_compatibility_notes.md#the-host-list-of-a-cluster-queue-is-a-host-group) for what this
changes at the user interface; in short, only the output of `qconf -shgrpl`.

The regular upgrade procedure (`inst_sge -upd`) handles the migration automatically. The host lists are dumped
with the cluster queues of the old cluster and re-added to the upgraded one with `qconf -Aq`, which creates
each queue together with its host group and writes the host list into it. No manual action is required. As
always, the upgrade procedure has to be run -- replacing only the binaries is not a supported way to install a
new minor or major version. A queue that reaches the new qmaster without its host group, from a spool directory written before this change, is given an empty one at startup, which is the same thing the missing host list said.

**Saved configurations do not contain queue host groups.** When a configuration is saved from a cluster
running this version, the queue host groups are left out of the dump: they are restored before the cluster
queues exist, and each one is recreated from its queue's *hostlist* a few steps later anyway. A configuration
saved by an earlier version restores unchanged, and every queue reaches the same hosts as before.

**If your cluster has a cluster queue whose name is longer than 252 characters**, rename it before the
upgrade. Queue names are now limited so that the name of the host group derived from them still fits the spool
file name limit (see *Cluster Queue Names Are Limited to 252 Characters* in the Compatibility Notes). There is no
advance check for this in the upgrade procedure: such a queue is refused while the saved configuration is being
loaded, with a message naming the cluster queue. Names of that length are unusual, so this affects practically
no cluster.

## The Default Queue Can Follow the Execution Host List

A new installation lets the default queue *all.q* reference the host group `@exec_hosts`, which the qmaster
maintains from the execution host list, and no longer creates the host group `@allhosts` unless asked to. See
the [Compatibility Notes](07_compatibility_notes.md#the-host-group-allhosts-is-optional) for the details.

**The upgrade procedure does not change this in an existing cluster.** `@allhosts` and the host list of *all.q*
are carried over as they are, and the installation of an additional execution host keeps asking whether to add
the host to `@allhosts`, as long as that group exists.

To switch an upgraded cluster over, let *all.q* reference `@exec_hosts`:

```
qconf -mattr queue hostlist @exec_hosts all.q
```

From then on every execution host has an *all.q* queue instance, including hosts that were deliberately left
out of `@allhosts`. `@exec_hosts` is maintained by the qmaster and contains every execution host; a single
host cannot be removed from it. If such hosts exist, keep the previous host list of *all.q*. Once no queue,
resource quota set or other host group references `@allhosts` any more, it can be deleted with
`qconf -dhgrp @allhosts`. Without `@allhosts` the installation of an execution host no longer asks about a
queue; it only sets the slots of the host's *all.q* queue instance.

## Wildcard Characters in Object Names

Beginning with version 9.2 the name of a configuration object may no longer contain any of the characters
`*`, `?`, `[`, `]`, `&`, `|`, `!`, `(` and `)`. See the
[Compatibility Notes](07_compatibility_notes.md#wildcard-characters-are-no-longer-allowed-in-object-names)
for the reason and for what changes in the way such configurations resolve.

Most clusters are not affected — these characters were unusual in object names, and five of the nine were
rejected in earlier versions already. Nothing has to be done in that case.

**If your cluster does have such an object**, it must be renamed before the upgrade. The upgrade procedure
checks the saved configuration and, if it finds one, lists every offending object with its type and name and
aborts before loading anything, so that no half-migrated cluster can result:

    [CRITICAL] The saved configuration contains object names with wildcard
    expression characters (saved from version: GCS 9.1.0):

       host group "@gpustar*"
       parallel environment "mpi&openmpi"

Rename the objects in the old cluster and adapt everything that references them — the host lists of other host
groups, resource quota scopes, and the queue or parallel environment requests in job scripts and default
request files. Then save the configuration again and repeat the upgrade.

Note that renaming changes which hosts a reference resolves to, if the old name was being matched as a pattern
anywhere. Compare `qconf -shgrp_resolved` before and after to confirm the intended host set.

## Systemd Unit Files: File Descriptor Limit

A systemd service does not inherit the settings of `/etc/security/limits.conf`. A unit file without a
`LimitNOFILE=` setting therefore runs with systemd's default soft limit of 1024 file descriptors.

That limit matters for `sge_qmaster`: it derives the maximum number of dynamic event clients - used by
`qsub -sync y` and by DRMAA sessions - from its soft file descriptor limit, and with 1024 descriptors the
maximum is silently capped at 979, below the default of 1000. See `MAX_DYN_EC` in xxqs_name_sxx_conf(5).

The unit file template of the qmaster service now sets:

```text
LimitNOFILE=65536
```

The template of the execd service carries the same setting commented out. It is not enabled by default
because the limit is inherited by the jobs: `sge_shepherd` sets a job's file descriptor limit only when the
execd parameters `S_DESCRIPTORS` / `H_DESCRIPTORS` are configured, so enabling it would raise the limit for
every job on the host.

*An upgrade does not touch the unit files of an existing installation.* They were generated at installation
time and are left alone, so an upgraded cluster keeps the old limit until the unit files are updated. There
are two ways to do that.

As user `root`, edit the unit file `/etc/systemd/system/ocs<qmaster_port>-qmaster.service`, add the
`LimitNOFILE` setting to the `[Service]` section, and reload and restart the service:

```bash
systemctl daemon-reload
systemctl restart ocs<qmaster_port>-qmaster
```

Alternatively let the installer recreate the unit files from the current templates:

```bash
cd $SGE_ROOT
./inst_sge -upd-rc
```

This removes the existing unit files and installs new ones on the qmaster, all shadow hosts and all
execution hosts. Note that it *stops the daemons* whose unit file it replaces and does not start them again -
the new unit is installed and enabled, but the cluster has to be started afterwards, for example with
`inst_sge -start-all`. Run it during a maintenance window, and note that it needs `root` and reaches the
other hosts over ssh; use `-noremote` to work on the local host only.

## Resource Quota Sets: *-mrqs* Does Not Delete Any More

Nothing has to be done before or during the upgrade — the saved configuration is loaded with
`-Arqs`, which never deleted anything. What changes is the interactive command afterwards:
`qconf -mrqs` applies what the edited text holds and no longer deletes the rule sets left out of
it, so a procedure that removed a rule set by deleting its block has to use `qconf -drqs <name>`.
See the [Compatibility Notes](07_compatibility_notes.md#qconf--mrqs-no-longer-deletes-the-rule-sets-left-out-of-the-text).

## Reader Threads: *auto* for New Installations

The stored procedures of qstat, qhost, qrstat and qquota evaluate requests in the server context inside the reader
threads of `sge_qmaster`, and such requests take most of their CPU time there. With the 4 reader threads earlier
installations configured, a master host with many CPUs answers few of those requests in parallel while its other
CPUs stay idle.

The `reader_threads` entry of the bootstrap file now also accepts *auto*: `sge_qmaster` then starts half the CPUs it
may use as reader threads, at least 4 and at most 32, honouring its CPU affinity and a cgroup v2 CPU quota. A new
installation writes *auto*. See xxqs_name_sxx_bootstrap(5).

*An upgrade does not change the entry.* An upgraded cluster keeps its number. To switch to *auto*, change the line
in `$SGE_ROOT/$SGE_CELL/common/bootstrap` to

```text
reader_threads          auto
```

and restart `sge_qmaster`. With *loglevel* set to *log_info* in the global configuration, the messages file then
shows the number it started; with the default *log_warning* it does not. Each reader thread working on a request
holds its own copy of the data, so plan for a higher peak memory of the qmaster.

## JSV Settings Move into *jsv_params*

The upgrade converts the attributes *jsv_url* and *jsv_allowed_mod* and the *qmaster_params* entries *jsv_timeout*
and *jsv_threshold* into the global attribute *jsv_params*, e.g.

```text
jsv_url          script:sgeadmin@/opt/jsv/check.sh
jsv_allowed_mod  ac,h,N
qmaster_params   jsv_timeout=30,MONITOR_TIME=0:0:10
```

becomes

```text
jsv_params       url=script:sgeadmin@/opt/jsv/check.sh,allowed_mod=ac;h;N,timeout=30,threshold=5000
qmaster_params   MONITOR_TIME=0:0:10
```

*Check the url of the server JSV before upgrading.* A *jsv_url* that contains a blank or a comma cannot become the
url of *jsv_params*, whose entries are separated by them. The upgrade then stops before it changes anything and
names the value. Move the JSV script to a path without blanks and commas, set *jsv_url* to it in the old cluster,
save the configuration again and repeat the upgrade. See [Compatibility Notes](07_compatibility_notes.md) for the
details of the new attribute.

## JSV Protocol: What Changes for Own JSV Implementations

The JSV protocol was hardened. JSVs built on one of the JSV libraries delivered with
xxQS_NAMExx (shell, Perl, Python, Tcl and the Go library) need no change; the libraries handle the new rules. A
site that implemented the protocol itself, or that copied and changed a library, has to check the following
points before the upgrade (see xxqs_name_sxx_jsv(1)):

- **Environment values are escaped in both directions.** In *ENV ADD* lines sent to a JSV, a backslash is now
  sent as `\\`, in addition to the escape sequences for control characters (`\n`, `\r`, `\t`, `\a`, `\b`,
  `\v`) used before. The values of *ENV ADD* and *ENV MOD* lines a JSV sends back are decoded with the same rules.
  A JSV has to decode the values it receives and has to send a backslash as `\\` and a line break as `\n`;
  before, a backslash arrived unchanged, so a literal `\n` could not be told from a line break.
- **The protocol version is 1.1.** The first parameter sent to a JSV is `PARAM VERSION 1.1` now; it was `1.0` before.
  A JSV that has to work with older versions too can use it to decide: 1.1 or higher means that environment values
  are escaped in both directions, 1.0 means the old behaviour. A JSV that accepts only `1.0` has to be adapted.
- **Blanks in values are kept.** The value of a *PARAM* or *ENV* line a JSV sends back is the rest of the line
  after one blank, runs of blanks included; before, they were collapsed into one. A JSV that pads values with
  blanks sends them as part of the value now. An empty value still deletes a parameter (`PARAM ac`).
- **No line breaks inside a line.** Client and qmaster never send a value with a line break to a JSV: a job whose
  arguments contain a line break, whose environment has a variable name with a blank, a `=` or a control character,
  or whose context contains a line break is rejected before the JSV sees it. A JSV must not send a value with a
  line break either; the libraries refuse such a value and report an error.
- **Long and split lines.** Lines of any length are read completely, and an answer line a JSV writes in several
  parts is read as one line. A JSV must end each line with a newline.
- **jsv_allowed_mod.** `qalter -tc` and changes of the job arguments are checked against *allowed_mod* of
  *jsv_params* now, under the names `tc` and `CMDARGS`. Add them to *allowed_mod* if users may still change them
  while a server JSV is configured.
- **Shell JSV library.** The getters return values exactly as they are. Before, depending on the shell, they
  interpreted backslash sequences and expanded wildcards in a value; a JSV that relied on that has to be checked.
- **Python JSV library.** It no longer writes a log file unless `JSV(logging_enabled=True)` is given; the log
  files of all libraries are created for the JSV's user only.

## AFS Attributes Removed from the Cluster Configuration

The AFS support was removed in 9.2. The upgrade removes the attributes *set_token_cmd*, *pag_cmd* and
*token_extend_time* from the global and from every local configuration and names a command that was configured
in a warning. A configuration spooled by an older version that still carries them is read: the qmaster drops
the three attributes and warns about a configured command.

*Check the security mode before upgrading.* A cluster with *security_mode afs* in its bootstrap file cannot be
upgraded: *inst_sge -upd* stops before it changes anything and names the bootstrap file of the backup. Set the
security mode to *none*, *tls* and/or *munge* there and repeat the upgrade.

## *inst_sge -upd*: Settings of the New Cluster Applied to the Configuration

*inst_sge -upd* runs *upgrade_config.sh* on the backup before it loads it. The general part of that step,
which applies the answers given to the installer, never took effect: a version step that reached the target
version returned before it, and it did not find the configuration files
([CS-3551](https://hpc-gridware.atlassian.net/browse/CS-3551)). It works now, and an upgrade behaves as follows:

- **Copy mode** (the configuration is copied into a new cluster): the global configuration gets the
  *execd_spool_dir*, *gid_range* and *administrator_mail* entered during the installation. Each local
  configuration that sets *execd_spool_dir* gets a directory of the new cluster instead, the parent directory
  of the old value followed by the cluster name, e.g. `/var/spool/sge/execd` becomes `/var/spool/sge/p6444` for
  the cluster `p6444`. Create these directories on the execution hosts or change the local configurations.
- **Upgrade mode** (the cluster is upgraded in place): only the choice for the interactive job support is
  applied. If the new default was chosen, the global configuration gets the builtin commands and daemons, and
  the local IJS settings are removed.
- **Both modes:** *max_advance_reservations* is added with the value 0 only to a global configuration that does
  not have it; a configured value is kept.

Values with the characters `&`, `\` or `|` now arrive in the configuration as they were entered
([CS-3558](https://hpc-gridware.atlassian.net/browse/CS-3558)).

[//]: # (Each file has to end with two empty lines)


