# Upgrade Notes

## v9.1.10

### dbwriter: Update of the Database Schema

xxQS_NAMExx 9.1.10 comes with version 13 (`GCS-9.1.10`) of the dbwriter database schema. It
changes the following views:

- **MySQL: times in view_job_times and view_ar_time_usage
  ([CS-3665](https://hpc-gridware.atlassian.net/browse/CS-3665)).** `view_job_times` computed
  `wait_time`, `turnaround_time` and `job_duration` wrong if a minute boundary lay between the two
  times, e.g. a job which ran from 23:04:58 to 23:05:03 had a `job_duration` of 45 instead of 5.
  The columns are seconds now. `view_ar_time_usage` sums up `job_duration`, so its `job_duration`
  was wrong as well; its `ar_duration` was capped at 838:59:59 for advance reservations longer than
  about 35 days.
- **PostgreSQL: column groupname instead of group
  ([CS-3665](https://hpc-gridware.atlassian.net/browse/CS-3665)).** In `view_accounting` and
  `view_job_log`, the column with the UNIX group of the job owner is named `groupname` now, as in
  the other views and in MySQL and Oracle databases. It was named `group` before. Queries and
  reports which use the column `"group"` of these views have to be changed to use `groupname`.
- **All databases: jobs missing in view_accounting and view_job_times
  ([CS-3672](https://hpc-gridware.atlassian.net/browse/CS-3672)).** The views only listed
  accounting records whose start time was not before the submission time of the job. The
  submission time is taken on the master host, the start time on the execution host. A job which
  started right after its submission on a host whose clock was slightly behind the clock of the
  master host was missing in the views. A start time up to one hour before the submission time is
  accepted now; the `wait_time` of such a job in `view_job_times` can be negative. Accounting
  records of jobs which never started are still not listed.
- **MySQL and PostgreSQL: advance reservations not deleted
  ([CS-3667](https://hpc-gridware.atlassian.net/browse/CS-3667)).** Deleting an advance reservation
  deletes its rows in `sge_ar_attribute` again (foreign key `ara_parent` with `ON DELETE CASCADE`).
  Since schema version 10 the foreign key had no `ON DELETE CASCADE`, and the deletion rule of the
  scope `ar_values` failed for advance reservations older than the retention period. Oracle
  databases were not affected.

The dbwriter of 9.1.10 does not start with an older version of the database schema. Update the
schema after the binary update of the dbwriter and before starting it again, as described in the
Installation Guide, chapter *Update DBWriter*:

1. Stop the dbwriter, and back up the `$SGE_ROOT/dbwriter` directory and the database.
2. Do the binary update with the `gcs-9.1.10-arco.tar.gz` package.
3. As user `root`, run `updatedb.sh`. It reads the database connection from `dbwriter.conf` and
   finds version 12 (`GCS-9.1.4`) or older in the database. Answer `n` when it asks whether it
   shall only print the SQL statements, and confirm the upgrade of the database model to version
   13 `GCS-9.1.10`:

    ```bash
    source $SGE_ROOT/$SGE_CELL/common/settings.sh
    cd $SGE_ROOT/dbwriter
    ./updatedb.sh
    ```

4. Start the dbwriter. Its log file shows `Found database model version 13`.

### dbwriter: Deletion Rules and Row Count Statistic

The deletion rule of the scope `job` failed for jobs with custom usage values in
`sge_job_usage_values` ([CS-3667](https://hpc-gridware.atlassian.net/browse/CS-3667)). The dbwriter
of 9.1.10 deletes these rows together with the job. Jobs and advance reservations which could not
be deleted before the update are deleted by the first run of the deletion rules after the update.
With many such rows this run takes longer than usual.

The statistic rule `row_count` in `dbwriter.xml` counts the rows of `sge_job_usage_values` and
`sge_job_online_usage` now. The value `sge_ar_resource_usage` counts the rows of
`sge_ar_resource_usage`; it counted the rows of `sge_ar` before. The binary update replaces the
`dbwriter.xml` files in `$SGE_ROOT/dbwriter/database`. A site which uses its own copy of
`dbwriter.xml` can take over the changed `row_count` rule from there.

### Reporting File: State in job_log Records

In the JSONL reporting file `reporting.jsonl` the field `state` of `job_log` records holds the
state of the job as letters now, as in the colon separated format and in the state column of
xxqs_name_sxx_qstat(1), e.g. `r` for running or `t` for transferring. It held the internal
numeric job state before, e.g. `128`
([CS-3666](https://hpc-gridware.atlassian.net/browse/CS-3666)). Programs which read `job_log`
records from `reporting.jsonl` have to expect a string.

The dbwriter stores the letters in `sge_job_log.jl_state`. Rows imported before the update keep
the numeric state.

### dbwriter: Jobs in Advance Reservations

With the JSONL reporting file the dbwriter did not store the advance reservation a job ran in:
`sge_job_usage.ju_ar_parent` was 0 for all jobs, and the advance reservation columns of
`view_accounting`, `view_job_times`, `view_jobs_completed` and `view_ar_time_usage` were empty
([CS-3666](https://hpc-gridware.atlassian.net/browse/CS-3666)). The dbwriter of 9.1.10 stores
the advance reservation. Rows imported before the update are not changed.

### Munge Authentication: Update the Whole Cluster at Once

In the Munge security modes the credential a component attaches to a message now also identifies
its sender, and the receiver checks it, so that a credential cannot be replayed in the wrong
direction ([CS-3710](https://hpc-gridware.atlassian.net/browse/CS-3710)). The message format of
9.1.10 and the format of earlier versions are not compatible: a component of 9.1.10 and a component
of an older version do not accept each other's messages.

A cluster which uses Munge authentication therefore cannot be updated by replacing one component
after another while it keeps running. Shut the whole cluster down, update xxqs_name_sxx_qmaster(8),
all execution daemons, all shadow hosts and the clients together, and start it again. Rolling
updates are not possible with Munge authentication.

Clusters which use the security mode *none* or TLS are not affected; their message format is
unchanged, and they can be updated as before.

### Mail Recipients: Mail Addresses Are Validated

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

### Mail Program: Optional User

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

### Qontrol: Update to 0.22.1 or Later

qconf of Gridware Cluster Scheduler 9.1.10 displays a resource map identifier that is held more than
once in the compact form `id[shared=N]`, e.g. `gpu=8(0-1[shared=4])` instead of
`gpu=8(0 0 0 0 1 1 1 1)`, also when it was configured by repeating the identifier
([CS-2705](https://hpc-gridware.atlassian.net/browse/CS-2705)). Qontrol reads this form from version
0.22.1 on ([CS-3814](https://hpc-gridware.atlassian.net/browse/CS-3814)).

Sites that use Qontrol update `qontrol` before the cluster is updated to 9.1.10, and with remote
clusters also the `qontrol-agent` of each cluster that is updated. Qontrol 0.22.1 also works with
earlier versions of the cluster scheduler.

With an older Qontrol the configuration of the cluster stays correct, but Qontrol

- reports the assignment of a resource map with shared identifiers as failed although it was carried
  out,
- refuses a value with `shared=N`,
- shows resource maps with shared identifiers as changed when it compares a snapshot taken before the
  update with one taken after it.

(Applies to Gridware Cluster Scheduler only.)

## v9.1.9

### JSV Protocol: What Changes for Own JSV Implementations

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
- **jsv_allowed_mod.** `qalter -tc` and changes of the job arguments are checked against *jsv_allowed_mod* of
  the global configuration now, under the names `tc` and `CMDARGS`. Add them to *jsv_allowed_mod* if users may
  still change them while a server JSV is configured.
- **Shell JSV library.** The getters return values exactly as they are. Before, depending on the shell, they
  interpreted backslash sequences and expanded wildcards in a value; a JSV that relied on that has to be checked.
- **Python JSV library.** It no longer writes a log file unless `JSV(logging_enabled=True)` is given; the log
  files of all libraries are created for the JSV's user only.

## v9.1.8

### Limits of Parallel Jobs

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

### Jobs Reaching their Memory Limit under systemd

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

## v9.1.5

### TLS: Private Keys Move Below the Cell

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

### Systemd Unit Files: File Descriptor Limit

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

## v9.1.3

### Systemd unit file for the ocs-qmaster.service

With the fix for  
*[CS-2357](https://hpc-gridware.atlassian.net/browse/CS-2357) On shadow-only hosts the qmaster systemd service (ocs<port>-qmaster.service) starts sge_shadowd successfully but then immediately stops it again*  
a new setting was added to the ocs-qmaster.service unit file.

To update the unit file for an existing GCS 9.1.x installation,
as user `root` edit the unit file  
`/etc/systemd/system/ocs<qmaster_port>-qmaster.service`  
and add the `GuessMainPID=no` setting, e.g.,

```text
[Unit]
Description=Cluster Scheduler sge_qmaster and optionally sge_shadowd services
Documentation=man:sge_qmaster(8) man:sge_shadowd(8)
After=network-online.target remote-fs.target autofs.service

[Service]
Type=forking
GuessMainPID=no
Slice=ocs8028.slice
...
```

Update systemd with
```bash
systemctl daemon-reload
```


[//]: # (Each file has to end with two empty lines)

