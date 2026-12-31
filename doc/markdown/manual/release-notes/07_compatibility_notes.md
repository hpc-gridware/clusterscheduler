# Compatibility Notes

## GDI Request Limits for Status Query Commands

With the introduction of stored procedures in version 9.2, the GDI request behavior of the status query commands
*qstat*, *qhost*, *qrstat*, and *qquota* has changed fundamentally.

In version 9.1.x and earlier, these commands issued multiple individual GDI GET requests per invocation — for
example, a single `qstat -f` would trigger up to 15 separate GET requests for different object types (jobs, queues,
execution hosts, complexes, etc.).

Starting with version 9.2, each of these commands sends a single GET request targeting the object type `PROC`, which
triggers a stored procedure on the qmaster to collect all required data at once. As a result, each command invocation
corresponds to exactly one GDI request.

**Impact on existing `gdi_request_limits` configurations:**

- Rules that match these commands by specific object type — such as `qstat:get:job:*:*=N` or
  `qstat:get:cqueue:*:*=N` — will no longer fire in version 9.2, because these commands no longer issue
  object-specific GET requests. Such rules should be replaced.
- Generic wildcard rules such as `*:get:*:*:*=N` will now match the new `GET:PROC` request from these commands
  and may apply an unintended limit.

Replace existing rules for these commands with a `PROC`-targeted rule and adjust the limit value accordingly.
Since there is no longer a multiplier (one command = one request), the limit can be set directly to the desired
number of invocations per second:

| Version 9.1.x        | Version 9.2             |
|----------------------|-------------------------|
| `qstat:get:*:*:*=N`  | `qstat:get:proc:*:*=N`  |
| `qhost:get:*:*:*=N`  | `qhost:get:proc:*:*=N`  |
| `qrstat:get:*:*:*=N` | `qrstat:get:proc:*:*=N` |
| `qquota:get:*:*:*=N` | `qquota:get:proc:*:*=N` |

### Object Types *MANAGER* and *OPERATOR* Removed

The `gdi_request_limits` object types *MANAGER* and *OPERATOR* no longer exist in version 9.2. Managers and
operators are now the members of the reserved *manager* and *operator* access lists (see *Managers and
Operators Are Reserved Access Lists* below), and adding or removing them is performed on those access lists.
A rule that limited manager or operator operations should therefore target the *USER_SET* object instead.

A configuration that still contains a rule with object *MANAGER* or *OPERATOR* would be rejected by the
version 9.2 qmaster. The upgrade procedure handles this automatically: any such rule is removed from
`gdi_request_limits` during the upgrade (if no rule remains, the value is set to *NONE*). No manual action
is required; adapt your rules to *USER_SET* afterwards if you want to keep limiting these operations.

### Object Types *AHOST* and *SHOST* Removed

The `gdi_request_limits` object types *AHOST* and *SHOST* no longer exist in version 9.2. Admin and submit
hosts are now the members of the reserved *@admin_hosts* and *@submit_hosts* host groups (see *Admin and
Submit Hosts Are Reserved Host Groups* below), and adding or removing them is performed on those host groups.
A rule that limited admin or submit host operations should therefore target the *HGROUP* object instead.

A configuration that still contains a rule with object *AHOST* or *SHOST* would be rejected by the version 9.2
qmaster. The upgrade procedure handles this automatically: any such rule is removed from `gdi_request_limits`
during the upgrade (if no rule remains, the value is set to *NONE*). No manual action is required; adapt your
rules to *HGROUP* afterwards if you want to keep limiting these operations.

## GDI Request Limits Now Admit the Number of Requests They Name

Two details of the `gdi_request_limits` enforcement have been corrected in version 9.2.

A limit is checked before a request is counted, and the sliding one-second window did not advance when exactly
one second had passed since the last request, which merged two seconds into one interval. Together, a limit of
*n* admitted roughly *(n+1)/2* requests per second instead of the *n* per second it names. In version 9.2 a
limit of *n* admits exactly *n* request steps per second.

A multi request is also accepted or rejected as a whole now. Previously the tasks ahead of the one that hit the
limit had already been counted, so a rejected request still consumed part of the limit, and a client repeating
it kept the rule saturated.

**Impact on existing configurations:** a rule keeps its meaning but becomes effectively about twice as
permissive as it was in 9.1.x, because it now grants what it says. Halve the value of a rule whose 9.1
behavior you want to reproduce exactly. Note that this interacts with the request counts of the individual
commands, which changed in 9.2 as well -- see *GDI Request Limits for Status Query Commands* above and the
multi request note in xxqs_name_sxx_conf(5).

## *qquota* Plain Output: Memory and Time Limits Shown With Units

In the plain (non-XML, non-JSON) output of *qquota*, resource-quota limit and usage values are now displayed in the
human-readable form that matches the resource's complex attribute type, instead of the raw canonical number:

- **MEMORY** attributes are shown with a unit, e.g. `4.000G` instead of `4294967296`.
- **TIME** attributes are shown as `HH:MM:SS` (or `D:HH:MM:SS`), e.g. `01:00:00` instead of `3600`.
- All other types (INT, DOUBLE, BOOL, …) continue to be shown as plain integers.

Previously the plain output printed the raw canonical value (bytes for memory, seconds for time) and additionally
truncated it to the column width, so a 4 GiB limit could appear as the misleading value `42949672`.

**Impact:** scripts that parse the plain *qquota* output and expect the raw numeric value must be adapted. For
machine-readable, unformatted numeric values use `qquota -xml` or `qquota -json` instead — their output is
**unchanged** and continues to report the canonical numeric value.

## *qstat -j* Shows Only the Jobs of the Current User by Default

In version 9.1.x, `qstat -j job_list` shows every job matching the job list, regardless of its
owner. Up to version 9.1.7 the `-u` switch is ignored, version 9.1.8 restricts the output to the
users given with `-u`, but has no default user. Starting with version 9.2, `qstat -j` selects the
jobs like plain `qstat` does: only the jobs of the users given with `-u` are shown, and the default
is `-u $user`. This applies to the plain, the XML and the JSON output.

**Impact on existing scripts:** `qstat -j '*'` lists only the jobs of the calling user, and
`qstat -j job_id` reports a job of another user as not existing. Add `-u '*'` to show the jobs of
all users as in version 9.1.x, e.g. `qstat -u '*' -j job_id`.

## *qstat -j -xml*: One Name for the Entries of a List

In version 9.1.x the entries of a list attribute in the output of `qstat -j -xml` are named after the
internal list they were created in, so the name depends on how the job was submitted or modified. The
entries of *JB_stdout_path_list*, for example, are named *path_list* for a job submitted with `qsub`,
*stdout_path_list* for a job submitted with `qrsh` and *element* after `qalter -o`. Starting with
version 9.2 each list attribute has one entry name, the name the entries of a job submitted with
`qsub` have; the entries of most list attributes are named *element*. The schema
detailed_job_info.xsd names the entries of each list.

**Impact on existing scripts:** for jobs submitted with `qsub` the names stay the same, with one
exception: the entries of *JB_mail_list* of a job submitted without `-M` are named *mail_list*
instead of *element*, like those of a job submitted with `-M`. For jobs submitted with `qrsh`,
`qlogin` or `qsh`, or modified with `qalter` or a JSV, entries can have another name than in 9.1.x,
e.g. *path_list* instead of *stdout_path_list*, or *element* instead of *requested_jid_list*.

## JSV: Environment Values Are Escaped in Both Directions

In the JSV protocol a backslash in an environment value is now sent as `\\`, the values of *ENV ADD* and
*ENV MOD* answers are decoded, and blanks in answer values are kept. JSVs built on the delivered JSV libraries need
no change; JSVs that implement the protocol themselves have to be adapted, see
[Upgrade Notes](06_upgrade_notes.md).

## Spool Files Created With Owner-Only Permissions (0600)

Flatfile spool files written by the qmaster (under `$SGE_ROOT/<cell>/spool/qmaster/...`) are now created with mode
**0600** — read/write for the owning administrative user only. Previously they were created with mode 0666, so the
final on-disk permissions depended entirely on the daemon's umask and could leave the files group- or
world-readable (and, under a permissive umask, even writable).

These files hold the authoritative cluster configuration and job metadata. Restricting them to the owner closes an
information-disclosure and tampering exposure for any local user able to traverse the spool directory.

**Impact:** any external tooling or process that read or modified qmaster spool files *directly* — as a user other
than the qmaster/shadowd administrative account — will no longer be able to access them. Direct access to spool
files has never been a supported interface. To read, back up, version, or modify configuration objects
programmatically, use the file- and directory-based *qconf* interface (`-S<obj>` to export, `-A<obj>`/`-M<obj>` to
apply) described in the *File-Based Bulk Configuration and Export with qconf* section of the **Major Enhancements** —
it operates through the qmaster and removes any need to touch spool files directly.

## Classic Spooling: Configuration Stored in the Spool Directory

With *classic* spooling, the global and per-host configurations are now stored in a `configs` directory under
the qmaster spool directory — `$SGE_ROOT/<cell>/spool/qmaster/configs/global` and `.../configs/<host>` — and
the scheduler configuration as `.../spool/qmaster/sched_configuration`, owner-only, together with all other
spooled objects. Previously they were kept as flat files under `$SGE_ROOT/<cell>/common` (`configuration`,
`local_conf/<host>`, `sched_configuration`). The `common` directory continues to hold the non-spooled files
(`bootstrap`, `act_qmaster`, `settings.sh`, host aliases, etc.).

As a consequence, the classic `spooling_params` entry in the `bootstrap` file is now a single qmaster spool
directory path instead of the two-argument `<common_dir>;<spool_dir>` form, which is no longer accepted
(see [Upgrade Notes](06_upgrade_notes.md)).

**Impact:** any external tooling that read configuration by path from
`$SGE_ROOT/<cell>/common/configuration` or `$SGE_ROOT/<cell>/common/local_conf/<host>` must be adapted.
Reading configuration files directly has never been a supported interface — execution daemons obtain their
configuration from the qmaster over GDI, not from disk. Use *qconf* (`-sconf`/`-Mconf` and the host-specific
configuration commands) to read and modify configuration programmatically.

## Managers and Operators Are Reserved Access Lists

Managers and operators are now stored as the members of two reserved access lists (usersets) named `manager`
and `operator`, instead of in their own `managers` and `operators` files in the qmaster spool directory. The
access list is the single place where they live, which allows RBAC roles to reference managers and operators
by access list name instead of duplicating those lists.

**The manager and operator command line interface behaves as before.** `qconf -am`, `-dm`, `-sm`, `-ao`,
`-do` and `-so` continue to work and are kept for convenience; they now operate on the reserved access lists.
The listing output of `qconf -sm` and `-so` (the plain list of names) is unchanged.

**One visible change — the confirmation messages of `-am`/`-ao`/`-dm`/`-do`.** Because these commands now add
to / remove from an access list, they report the access-list wording instead of the former manager/operator
wording, for example:

| Operation | Before | Since 9.2 |
|-----------|--------|-----------|
| `qconf -am user` | `added "user" to manager list` | `added "user" to access list "manager"` |
| `qconf -am user` (existing) | `manager "user" already exists` | `"user" is already in access list "manager"` |
| `qconf -dm user` | `removed "user" from manager list` | `deleted user "user" from access list "manager"` |

Scripts that parse this confirmation text (rather than relying on the exit code) must be adapted. The
equivalent operations via the access list interface (`qconf -au`/`-du`) always used this wording.

In addition, both access lists are ordinary access lists at the interface: they are listed by `qconf -sul`,
shown by `qconf -su manager`, and can be modified with `-au`, `-du`, `-mu`, `-Mu` and `-Au`. `qconf -au user
manager` and `qconf -am user` are two ways of doing the same thing. Because these two access lists carry the
permissions of the cluster, three restrictions apply to them and to no other access list:

* they cannot be deleted (`qconf -dul`, `-Du`),
* their *type* must contain *ACL* (the default), *DEPT* can be added,
* the user *root* and the admin user cannot be removed from them — the same rule `-dm`/`-do` always enforced,
  now also enforced when going through `-du`/`-mu`.

**Impact:** the `managers` and `operators` files no longer exist, and the qmaster no longer reads them. Any
tooling that read those files directly must use `qconf -sm`/`-so` (unchanged) instead. Reading spool files
directly has never been a supported interface. Clusters that use an access list named `manager` or
`operator` must rename it before upgrading; the upgrade detects the collision and aborts with an
explanatory message — see the [Upgrade Notes](06_upgrade_notes.md#managers-and-operators-are-stored-as-access-lists).

## Only Managers May Change Access Lists

An operator could change every access list except *manager* and *operator*: add and delete members with
`qconf -au`/`-du`, write it from a file with `-Au`/`-Mu`, and delete it with `-dul`/`-Du`. Only `-mu` asked
for a manager, and only in the client. Now every change of an access list requires manager privileges, and
it is sge_qmaster that refuses it:

    $ qconf -au user1 acl1 ; echo "rc=$?"          # as an operator
    error: denied: "operator1" must be manager to initiate operation for target US_LIST
    rc=1

**Why it changed.** Access lists grant rights: the members of *arusers* may create advance reservations,
the members of *deadlineusers* may submit deadline jobs, and the access lists named by a queue, a project,
a parallel environment or a host decide who may use it. An operator who could change them could give
himself or anybody else access he was not meant to have.

**If you relied on it**, run the access list changes as a manager. The operator keeps every other right:
operating queues and jobs with *qmod*, *qdel* and the other job and queue commands.

## Access Lists That Are No Department Cannot Be Added With *fshare* or *oticket*

Only a department, an access list whose *type* contains *DEPT*, can have a functional share or override tickets.
`qconf -Au` accepted other values than 0 for a pure access list as well, and later changes of that list, also with
`qconf -au` and `-du`, were then refused until both values were set to 0 or *DEPT* was added to the *type*. Now adding
such a list is refused with the same message as modifying it:

    $ qconf -Au acl1.txt ; echo "rc=$?"            # type ACL, fshare 5
    error: not allowed to set "fshare" for ACL lists
    rc=1

The values never had an effect on scheduling. The upgrade procedure sets them to 0 for such access lists and reports
each of them. No manual action is required.

**If you relied on it**, set *fshare* and *oticket* to 0 in the files you add access lists from, or add *DEPT* to
the *type* if the list is meant to be a department.

## Admin and Submit Hosts Are Reserved Host Groups

Administrative hosts and submit hosts are now stored as the members of two reserved host groups named
`@admin_hosts` and `@submit_hosts`, instead of in their own `admin_hosts` and `submit_hosts` entries in the
qmaster spool directory. The host group is the single place where they live, which allows RBAC roles to
reference admin and submit hosts by host group name instead of duplicating those lists.

**The admin and submit host command line interface behaves as before, including its messages.** `qconf -ah`,
`-dh`, `-sh`, `-as`, `-ds` and `-ss` continue to work and are kept for convenience; they now operate on the
reserved host groups. The listing output of `-sh` and `-ss` is unchanged for a cluster that does not use
nesting — same names, same sort order — and so is the `-fmt json` document, including its schema. Unlike the
manager and operator commands described above, **the confirmation and error messages of these six commands are
byte-for-byte identical to version 9.1**, including the exit codes: adding a host that is already present
still fails with `adminhost "..." already exists`, and deleting one that is not a member still fails with
`denied: administrative host "..." does not exist`. Scripts parsing this text do not need to be adapted.

Because they are host groups, the permission checks on the GDI request path also resolve through the cached
host group membership introduced in this release — see *Faster Host Group Resolution in Resource Quota
Matching* in the [Major Enhancements](03_major_enhancements.md#faster-host-group-resolution-in-resource-quota-matching).

Both groups are ordinary host groups at the interface: they are listed by `qconf -shgrpl`, shown by
`qconf -shgrp @admin_hosts`, and can be modified with `-mhgrp`, `-Mhgrp` and the `-?attr` options.
`qconf -aattr hostgroup hostlist host @admin_hosts` and `qconf -ah host` are two ways of doing the same
thing.

**What is genuinely new** follows from admin and submit hosts being host groups, which the flat lists could
not express:

* `-ah`/`-as` accept a host group reference, e.g. `qconf -as @lx_cluster`, making every host of that group a
  submit host. Nested references are validated by the qmaster like any other host group reference, cycles
  included.
* `-sh`/`-ss` print such a reference as a `@group` entry. This can only appear if an administrator introduced
  the nesting, so the output of a cluster upgraded from 9.1 is unchanged until they do. Use
  `qconf -shgrp_resolved @admin_hosts` for the resolved host set and `-shgrp_tree` for the structure.
* `-dh`/`-ds` remove a **direct** member only. Deleting a host that is an admin or submit host only because a
  nested group contains it is refused, naming the containing group(s), and exits non-zero:

      denied: host "lx-01" is not a direct member of "@submit_hosts" but is contained in
      @lx_cluster; use "qconf -mhgrp" to change the nesting

  In 9.1 this case could not arise, since the flat lists had no notion of nesting. Silently succeeding would
  leave the host deleted but still a submit host.

Because these two host groups carry the permissions of the cluster, restrictions apply to them and to no other
host group: they cannot be deleted, and the host running the qmaster cannot be removed from `@admin_hosts` —
the same rule `-dh` always enforced, now also enforced when going through `-mhgrp` or the `-?attr` options.

A third reserved host group, **`@exec_hosts`**, is new in 9.2. It contains the configured execution hosts
(excluding the *global* and *template* pseudo-hosts) and is maintained by the system: it is recomputed when an
execution host is added or removed and rebuilt at every qmaster startup. It is therefore **read-only for every
user, including managers** — `-mhgrp`, `-Mhgrp` and the `-?attr` options reject it:

    denied: the host group "@exec_hosts" is maintained by the system from the execution host
    list and cannot be modified

Referencing it from a cluster queue's *hostlist* makes the queue follow the execution host list
automatically. One consequence: an execution host that queues and host groups reach *only* through `@exec_hosts`,
directly or through other host groups, can still be deleted with `qconf -de` — this does not count as a reference,
because otherwise no execution host could ever be deleted once a queue or a host group named the group.

**Impact:** the `admin_hosts` and `submit_hosts` spool entries no longer exist, and the qmaster no longer reads
them. Any tooling that read them directly must use `qconf -sh`/`-ss` (unchanged) instead; reading spool files
directly has never been a supported interface. The dedicated GDI request targets for admin and submit hosts
and their event types (`ADMINHOST`/`SUBMITHOST`) have been removed as well — event clients receive host group
events for these changes now. Clusters that use a host group named `@admin_hosts`, `@submit_hosts` or
`@exec_hosts` must rename it before upgrading; the upgrade detects the collision and aborts with an
explanatory message — see the
[Upgrade Notes](06_upgrade_notes.md#admin-and-submit-hosts-are-stored-as-host-groups).

## The Host List of a Cluster Queue Is a Host Group

Every cluster queue now owns one host group which carries its host list. The group is named after the queue
with a doubled `@` as prefix: the host list of *all.q* is the member list of the host group `@@all.q`. The
cluster queue no longer holds a host list of its own, and the *hostlist* line of a queue configuration is that
group's member list.

**At the user interface this changes almost nothing.** `qconf -sq` prints the *hostlist* line as before,
`qconf -mq` writes it as before, and `-fmt json` emits the same `hostlist` property against the same schema.
The same list can now also be reached through the host group commands -- `qconf -mhgrp @@all.q` and
`qconf -mq all.q` write the same object -- and it may contain everything any other host group member list may
contain, nested groups included.

**One thing does change:** `qconf -shgrpl` lists these groups along with all others, so its output holds one
additional entry per cluster queue. A script that parses the host group listing sees more entries than before
and should skip the names beginning with `@@`. This is the only externally visible change of the feature. The
upgrade procedure does the same when it saves a configuration -- see the
[Upgrade Notes](06_upgrade_notes.md#the-host-list-of-a-cluster-queue-is-stored-as-a-host-group).

Because the group belongs to its queue, four operations are refused that were not refused before:

| Operation | Message |
|---|---|
| `qconf -ahgrp @@all.q`, `-Ahgrp` with such a name | `"@@all.q" is maintained by the qmaster and is created with its cluster queue` |
| `qconf -dhgrp @@all.q`, `-Dhgrp` with such a name | `"@@all.q" is maintained by the qmaster and is removed with its cluster queue` |
| naming `@@all.q` in any member list or *hostlist* | `"@@all.q" belongs to a cluster queue and cannot be referenced` |
| `qconf -aq` with a queue name too long for the derived group name | `the name of a cluster queue may be at most 252 characters long, ...` |

The member list itself is not restricted: it is modified through `-mhgrp`, `-Mhgrp` and the `-?attr` options
like that of any other group, or through the queue. What the qmaster owns here is the lifetime of the group,
not its contents. See xxqs_name_sxx_hostgroup(5) and xxqs_name_sxx_queue_conf(5).

## The Host Group @allhosts Is Optional

The qmaster installation asks whether to create the host group `@allhosts`; the default answer is **no**. In
that case the default queue *all.q* references the host group `@exec_hosts`, which the qmaster maintains from
the execution host list (see xxqs_name_sxx_hostgroup(5)). With the answer **yes** the installation creates
`@allhosts` and lets *all.q* reference it, as in earlier versions.

**What changes on a cluster installed without `@allhosts`:**

- Every execution host has an *all.q* queue instance, without further action. This includes a host added
  with `qconf -ae` on which no execution daemon is installed yet; its queue instance is in state `u`
  (unknown) until the daemon reports. `@exec_hosts` is maintained by the qmaster: a host is a member
  exactly as long as its execution host object exists, and it cannot be removed from the group by any
  other means. As long as *all.q* references `@exec_hosts`, no single execution host can be excluded from
  it. If some execution hosts shall not run jobs from *all.q*, let *all.q* reference a host group of your
  own instead, e.g. `@allhosts`.
- The installation of an execution host no longer asks whether to add a default queue instance. It sets the
  slots of the host's *all.q* queue instance to the number of processors of the host.
- Scripts and configurations that expect `@allhosts` to exist, e.g. by adding hosts to it or by referencing it
  in a queue, a resource quota set or a host specific setting, fail on such a cluster. Either create
  `@allhosts` during the installation or change them to use `@exec_hosts`.

**Automatic installation:** the new entry `CREATE_ALLHOSTS_HOSTGROUP` of the autoinstall configuration file
decides. The shipped template sets it to `false`. A configuration file without this entry, for example one
derived from the template of an earlier version, is treated like `true`, so existing automatic installations
keep creating `@allhosts`. Do not add the entry to a configuration file used with an installer of an earlier
version: it rejects every entry it does not know.

Upgraded clusters are not affected, see the
[Upgrade Notes](06_upgrade_notes.md#the-default-queue-can-follow-the-execution-host-list).

## Unknown Entries in an Autoinstall Configuration File No Longer Abort the Installation

An entry of the autoinstall or autobackup configuration file that the installer does not know no longer aborts
the automatic installation, uninstallation or backup. The installer prints a warning that the entry is unknown and
not used by the installer, writes it to the installation log, and carries on. This lets a configuration file
written for another release, or for another Grid Engine product, be used without removing entries for features
this version does not have, such as `WIN_ADMIN_PASSWORD`, `PG_SPOOLING_ARGS` or `SGE_JMX_PORT`. The entries of the
removed CSP mode (`CSP_*`) and `COPY_COMMAND` are reported as belonging to a removed feature.

The configuration file is read as shell code, so an unknown entry still sets a shell variable of that name in the
installer; the installer just does not use it.

Entries the installer knows are still checked, and an invalid value still aborts the installation. A misspelled
entry name, however, is now only warned about: the entry it was meant to set is then missing, and the installer
either reports it as not set or, for an optional entry, uses its default. Check the warnings of an automatic
installation, or the installation log, for misspelled entries.

## Cluster Queue Names Are Limited to 252 Characters

The name of a cluster queue may now be at most **252** characters long. A longer name is rejected when the
queue is created, with a message naming the cluster queue:

    the name of a cluster queue may be at most 252 characters long, so that the spool
    file of the host group carrying its host list stays within the file name limit

The limit follows from the host group each queue owns (see above). Classic spooling writes every object to a
file named after it, using a temporary file with a leading dot that is renamed once the write succeeded, so the
name plus that dot has to fit into one file name of the spool file system -- 255 characters on most systems.
The group is spooled under a name two characters longer than the queue's own, and that is the name which has to
fit. The limit is applied whichever spooling method is configured, because a queue that cannot be moved to
classic spooling later would be a trap.

Names of that length are unusual, so practically no cluster is affected. Existing queues are not rejected
retroactively; only the creation of new ones is validated. See *queue_name* in xxqs_name_sxx_types(1).

## Wildcard Characters Are No Longer Allowed in Object Names

The name an object is created with may no longer contain any of the characters that make up a wildcard
expression: `*`, `?`, `[`, `]`, `&`, `|`, `!`, `(` and `)`. Five of them — `[`, `]`, `|`, `(` and `)` — were
already rejected in earlier versions; version 9.2 adds `*`, `?`, `&` and `!`, closing a gap in the name
validation. This applies to the primary names of host groups, cluster queues, parallel environments, access
lists, users, projects, calendars, checkpointing interfaces, resource quota sets and roles.

**Wildcards on the referencing side are unaffected.** They keep working exactly as documented in
`sge_types(1)`: resource quota scopes such as `hosts {@gpu*}`, queue patterns such as
`-q '*@@gpuhosts'`, and `qsub -pe 'mpi*' 4` continue to accept patterns. The restriction applies to names
only, never to references.

The reason for the restriction is that names and the references pointing at them share one namespace. A host
group literally named `@gpustar*` cannot be addressed unambiguously — every reference to it is also a pattern
matching `@gpustar1`, `@gpustar2` and so on.

**Impact:** such a configuration also resolved inconsistently, and that is corrected in the same release. Where
a host group was referenced as a *member* of another host group, the member entry was matched as a pattern
against all host groups instead of being looked up by name. The same configuration therefore resolved to
different host sets depending on the code path: `qconf -shgrp_resolved` resolved exactly, while resource quota
matching and `-q` matching resolved by pattern, so resource quota rules could apply to hosts that were not
members of the referenced host group. Both paths now resolve members exactly.

Clusters that have an object whose name contains one of the four newly excluded characters — and that reference
it from a resource quota set, a `-q` request or the host list of another host group — see a reduced, and now
correct, scope after the upgrade. Existing objects are not rejected retroactively; only the creation of new ones
is validated. The upgrade procedure detects such names and aborts with an explanatory message before anything is
loaded — see the [Upgrade Notes](06_upgrade_notes.md#wildcard-characters-in-object-names).

## *qconf -sh* and *-ss* May Return Entries That Are Not Host Names

A host group member can now be a *matcher* — an entry such as `host:gpu*` that describes a set of
hosts instead of naming one (see `sge_hostgroup(5)`). `@admin_hosts` and `@submit_hosts` are host
groups, so `qconf -sh` and `qconf -ss`, which show the **direct** members of those groups, can now
return such an entry:

```
$ qconf -sh
host-0000.example.com
host-0002.example.com
ts.example.com
host:mgmt*
```

The output is therefore no longer necessarily a list of host names. A script that pipes it into
something expecting hosts — a loop over `ssh`, a comparison against `qhost` — has to remove the
matchers first. They are printed **after** the host names and the group references, each block
sorted in itself, so cutting at the end is enough:

```
$ qconf -sh | grep -v '^host:'
```

**This affects only an installation that has configured a matcher.** For every cluster that has
not, the output of both commands is unchanged, character for character, including its sorting and
its exit value — the entries that could trigger it cannot exist before somebody writes one.

The same applies to `qconf -shgrp`, which has always been able to return `@group` entries and now
can return matchers as well.

## *qconf -mrqs* No Longer Deletes the Rule Sets Left Out of the Text

`qconf -mrqs` shows the resource quota sets in an editor and applies what is saved. Until now,
**a rule set removed from that text was deleted** — the whole list was replaced by what came back.
Version 9.2 applies what the text holds and removes nothing; a rule set that was shown and is
missing from the saved text is reported as still being there:

    "limit_gpu" is still there: a modify writes what the text holds and removes
    nothing - delete it with "qconf -drqs"

Deleting a rule set is `qconf -drqs <name>`, as before, and it is now the only way.

**Why it changed.** The deletion was never documented — `qconf -mrqs` is described as editing the
named rule set, or all of them when no name is given, and nothing said that omitting one removes
it. The file-based side of the same object had already been changed for the same reason: `-Mrqs`
and `-Arqs` add or modify what the file holds and leave every other rule set alone, so the two
halves of one object disagreed. An editor round trip is also where a shortened text happens by
accident — a truncated buffer, an aborted paste, a `:wq` in the wrong file — and the whole quota
configuration of a cluster could go with it.

**If you relied on it**, use the file-based bulk operations to change several rule sets at once
(see *File-Based Bulk Configuration and Export with qconf* in the enhancements) and `-drqs` to
remove one. A configuration-management tool that re-applied a shortened file was already using
`-Mrqs`, which never deleted.

**The complex list is not affected.** `qconf -mc` and `-Mc` replace the whole list by design:
that is how a complex entry is removed from a file-managed configuration, both halves agree, and
built-in attributes missing from the text are retained and named rather than deleted.

## *qconf* Exit Status and Error Messages

In this release the exit status and the error output of `qconf` follow one rule each. Before, both depended
on the option: some failures exited **0**, some options went on after a failure, and whether an error message
carried the `error: ` prefix depended on where in the code it was printed. Now:

* a failure sets a non-zero exit status, whichever option fails,
* the first option that fails stops the command line,
* every error message is printed with the prefix `error: `; warnings and informational messages are printed
  as they are.

### The First Option That Fails Stops the Command Line

`qconf` accepts several options on one command line and carries them out in the order given. What
happened after one of them failed depended on the option. `-scal`, `-sp` and `-se` stopped the
command line; `-sprj`, `-suser`, `-sq`, `-shgrp`, `-srqs` and most of the others reported the
failure and went on with the next option:

    $ qconf -sprj nosuchproject -sql ; echo "rc=$?"
    nosuchproject is not known as project
    all.q
    rc=1

Now the first option that fails stops the command line, whichever option it is:

    $ qconf -sprj nosuchproject -sql ; echo "rc=$?"
    error: nosuchproject is not known as project
    rc=1

The options before the failed one stay applied; nothing is rolled back. Inside one option nothing
changes: a list of names or a directory is still worked through to the end, each failure is
reported, and `-strict` still makes it all or nothing. An unknown option behind a failed one is no
longer reported, because the command line stopped before it was reached.

**Why it changed.** After a failure the exit status could not say which option had failed, and the
output was a mix of results and error messages that a script could not take apart. Now the state
afterwards is "everything up to the failed option", and the last message is the one the exit status
stands for.

**If you relied on it**, run the options that must be carried out regardless of each other as
separate `qconf` calls. That applies as well to options whose non-zero exit status is an answer
rather than an error: `-shgrp_why` for a host that is not a member, or `-sds` for a report that is
not empty, stop the command line too.

### Show Options Exit Non-Zero for a Named Object That Does Not Exist

Two of them did not. `qconf -suser <name>` printed that the user is unknown and exited **0**;
it now exits non-zero, which is what the other show options already did:

    $ qconf -suser nosuchuser ; echo "rc=$?"
    error: nosuchuser is not known as user
    rc=1

The comma separated form reports on every name given and fails afterwards, so a list in which
one name is unknown prints the users it did find and still exits non-zero.

`qconf -srqs` had the same defect in a form that was harder to see. A single unknown name was
reported and exited non-zero, but a list in which one name matched succeeded **and** never
mentioned the name it could not find:

    $ qconf -srqs myquota,nosuchquota ; echo "rc=$?"
    {
       name         myquota
       [...]
    }
    rc=0

It now reports the missing name and exits non-zero, like every other type:

    $ qconf -srqs myquota,nosuchquota ; echo "rc=$?"
    [...]
    error: denied: resource quota set "nosuchquota" does not exist
    rc=1

One message changes with it. A single unknown name is answered with `denied: resource quota set
"nosuchquota" does not exist`, the wording every other type uses, instead of `No resource quota
set found` — it names what was asked for rather than only stating that nothing came back. `No
resource quota set found` remains the answer when no name was given and the cluster has no rule
set at all.

**Why it changed.** The exit code was the only way a script could ask whether an object exists
without parsing output, and for these two the answer was always "yes". A line such as

    qconf -suser "$u" >/dev/null 2>&1 || qconf -auser "$u"

never added anything, and it failed silently because the user really was absent.

**If you relied on it**, a script that treats these options as always succeeding has to look at
the exit code now. Asking without caring whether anything exists is the list form, `qconf
-suserl` or `-srqsl`, which does not fail on an individual name.

### Refused Options Exit Non-Zero

These options reported that sge_qmaster had refused them, or that they had failed, and exited **0**:

| Options | Was | Now |
|:---|:---|:---|
| `-astnode`, `-mstnode`, `-dstnode` | a refused change of the share tree exited 0 | exits non-zero |
| `-purge` | an error of the purge exited 0 | exits non-zero |
| `-at`, `-kt`, `-tsm` | a refusal by sge_qmaster, e.g. for a user who is no manager, exited 0 | exits non-zero |

For example:

    $ qconf -tsm ; echo "rc=$?"
    error: denied: "user1" must be manager to initiate TRIGGER operation
    rc=1

### Every Error Message Carries the Prefix "error: "

Which error messages carried the prefix `error: ` depended on where they were printed: the ones `qconf`
reported itself through the logging functions did, while host names that could not be resolved, most
refusals of sge_qmaster and a few others were printed as they are. Now every error message carries the prefix:

    $ qconf -de host1 ; echo "rc=$?"           # as a user who is no manager
    error: denied: "user1" must be manager to initiate operation for target EH_LIST
    rc=1

    $ qconf -sstree ; echo "rc=$?"             # without a share tree
    error: no sharetree element
    rc=1

The text after the prefix is unchanged. Warnings and informational messages, for example
`added "user1" to access list "acl1"`, are printed without a prefix as before.

**If you relied on it**, decide on the exit status rather than on the text of a message; a script that has to
match an error message should not anchor the match at the start of the line.

## *qconf -sstnode* Shows Only the Named Nodes

`qconf -sstnode` is documented to show the named share tree nodes, and `qconf -rsstnode` to show them together
with every node below them. Both printed the whole subtree. `qconf -sstnode` now prints the named nodes only:

    $ qconf -sstnode /
    /=1
    $ qconf -rsstnode /
    /=1
    /default=1

**If you relied on it**, use `qconf -rsstnode` where the nodes below the named one are needed.

## Share Tree Files Are Read by Node Id

A share tree file, as `qconf -Astree` and `qconf -Mstree` read it and `qconf -mstree` opens it in the editor, lists
the nodes with an `id` and their `childnodes` as ids. The reader ignored the ids and attached the nodes by their
order in the file, depth first. A file whose ids did not match that order was accepted with a tree other than the
one it described.

The tree is now built from the ids. The first node is the root, the other nodes may appear in any order, and a file
whose ids contradict each other is rejected with one of these errors:

    share tree: node id 3 is used by more than one node
    share tree: node 1 names child node 7, but no node has this id
    share tree: node 4 is named as child node more than once
    share tree: the root node 0 is named as child node
    share tree: node 5 is not a child node of any node of the tree

Files written by `qconf -sstree` are not affected: their ids always match their order.

**If you relied on it**, check share tree files written by hand or generated by a script before loading them into
9.2: every node except the root has to be named exactly once in the `childnodes` of another node, by its own id.

## *qconf -kec* Reads the Event Client Id as a Decimal Number

`qconf -kec` shuts down the event clients whose ids it is given. The qmaster read each id as a C number literal and
ignored anything that followed it: `010` was the octal number 8, `0x10` the hexadecimal number 16, and `12x` was 12.
A text that did not start with a number, such as `abc`, and the number `4294967296` were read as 0, which stands
for all dynamic event clients, so a manager shut all of them down with it. That included the keyword written in
another case, `qconf -kec ALL`, and `all` within a list of ids, `qconf -kec all,12`.

The id is now a decimal number and nothing else: `qconf -kec 010` shuts down the event client 10, and an id that is
not a decimal number from 0 to 2147483647 is rejected with the error "invalid event client id format". The keyword
`all`, written alone and in lower case, is unchanged.

**If you relied on it**, write the ids in decimal, as `qconf -secl` shows them.

## *qrdel* Reads the Advance Reservation Id as a Decimal Number

`qrdel` deletes the advance reservations whose ids or names it is given. The qmaster read an id as a C number
literal: `010` was the octal number 8, `0x10` the hexadecimal number 16, `08` was rejected as an invalid name, and a
number beyond the range of an id was cut to another id, so `qrdel 4294967298` deleted the advance reservation 2.

The id is now a decimal number: `qrdel 010` deletes the advance reservation 10, and `qrdel 08` the advance
reservation 8. A number beyond 4294967295 is rejected with the error "is beyond the range of an advance reservation
id", and a text that starts with a digit but is no decimal number, such as `0x10` or `12x`, is rejected as an
invalid name, as `12x` was before. Names and name patterns are unchanged.

**If you relied on it**, write the ids in decimal, as `qrstat` shows them.

## *load_formula* and Dynamic Limits: Numbers Start With a Digit or a Point

The scheduler evaluates the *load_formula* of the scheduler configuration for every host, and the dynamic limits of
resource quota sets, e.g. `slots=$num_proc*2`, the same way. It tried to read every operand as a C floating point
number first, so a complex whose name starts like a number word, e.g. `infiniband` or `nanoseconds`, was read as the
number infinity or not-a-number, and the formula failed on the rest of the name: every host got the error load value
9999 and was sorted to the end, and a dynamic limit was 9999. A weight `nan` or `inf` was accepted by `qconf
-msconf` and made the load of every host not-a-number or infinite. Text after a weight, as in `np_load_avg*2abc`,
was ignored.

An operand is now a number only when it starts with a digit or a point, and the number has to be finite. A complex
named `infiniband` can be used in the formula. `qconf -msconf` and `qconf -mrqs` reject a weight or a term that is
`nan`, `inf` or `infinity`, with the error "uses ... as weighting factor (only numbers are allowed)" or "references
not existing complex attribute", and the scheduler evaluates a formula with such a weight, or with text after a
weight, to the error load value. A scheduler configuration that an earlier version stored with such a weight is
still read at startup.

**If you relied on it**, write the weights as decimal numbers, e.g. `np_load_avg*0.5`.

## Load Values, *auto_user_\** and JSON Numbers That Are No Finite Number

sge_execd derives *np_load_avg*, *np_load_short*, *np_load_medium* and *np_load_long* from the load values
*load_avg*, *load_short*, *load_medium* and *load_long* by dividing them by the number of processors. A load sensor
that reported one of these load values as something that is no number, e.g. `abc`, made the derived value 0; a
value such as `1.5x` gave the value of its number prefix, and `nan` or `inf` were passed on. The derived value is
now left out of the load report when the load value is no finite number, and sge_execd writes a warning once per
load value name to its messages file:

    load value load_avg "abc" is no finite number, np_load_avg is not reported

A queue with a *load_threshold* on the missing value, e.g. the default `np_load_avg=1.75`, now goes into the alarm
state ("no value for attribute") instead of looking unloaded, and a *load_formula* that uses it sorts the host to
the end.

The global configuration refuses a value of *auto_user_oticket* or *auto_user_fshare* that is no finite number,
with the error "must be a positive number", as it refuses a negative one. Before, `abc` was taken as 0, `5x` as 5
and `nan` was accepted.

With JSON spooling, a floating point attribute given as a string that is no finite number, e.g. `"abc"`, `"12abc"`
or `"nan"`, is reported as an invalid number. Before, it was read as 0, as its number prefix, or as not-a-number.
The JSON spooling writes floating point values as JSON numbers, never as strings, so spooled data is not affected.

**If you relied on it**, make the load sensor report a decimal number for each of the four load values, or no value
at all, and write *auto_user_oticket* and *auto_user_fshare* as numbers that are not negative.

## Range Specifiers Are Checked Strictly

Ranges such as the task ids of `qsub -t`, `qdel -t`, `qmod -t` and `qacct -t`, the slot ranges of parallel
environment requests, *gid_range* and the *processors* of a queue are written as `n`, `n-m`, `n-m:s`, `-n` or `n-`,
and the ids of a resource map as `n` or `n-m`. Their parser read each number as a C number prefix and checked the
separators loosely: `5x6` was the range 5-6, `5x` was 5 up to infinity where an open range is allowed, `1.5` was
1-5, `5:2` was 2-5, `+5` was 5, `0x10` was 0-10 and `1--5` was 1-4294967291. A number beyond 4294967295 was cut to
another number, so `4294967296` was 0, and the step was read as a floating point number, so `1-10:2.0` and
`1-10:0x2` had the step 2.

Every number of a range is now a decimal number from 0 to 4294967295, and the step one from 1 on. Only `-` may
follow the first number and only `:` the second. Any other form is rejected, a number beyond 4294967295 with the
error "contains the number ..., which is larger than 4294967295". Blanks around a range are ignored. A resource
map id such as `1.5` or `0x1` is now an id of its own instead of a range of ids.

**If you relied on it**, write the ranges in the documented form, e.g. `qsub -t 1-10:2`.

## Time and Number Values: Signs in Time Fields, nan, inf and Large Hexadecimal Numbers

Time values `h:m:s` (e.g. `h_rt`, `s_cpu`) and the numbers of memory, integer and double values (e.g. `h_vmem=4G`,
complex values, load thresholds) were read by a parser that took a sign in every field of a time value, `nan`,
`inf` and numbers that overflow, so `-1:0:0` gave a negative time, `0:0:1e999` and `nan` an undefined result. A
hexadecimal or octal number beyond 32 bit was cut, so `0x100000000` was 0.

A field of a time value may no longer carry a sign or be `nan` or `inf`, and the seconds are limited to 2147483647
like the hours and the minutes. An empty field is still 0, as in `:30:0`. A decimal number has to be finite: `nan`,
`inf` and `1e999` are rejected, while negative numbers such as `td=-10` or `np_load_avg=-1` stay valid. A
hexadecimal or octal number has to fit into 32 bit. The keyword `INFINITY` is unchanged.

**If you relied on it**, write `INFINITY` for an unlimited value and positive fields in time values.

## *qacct*: Integer Fields of the Classic Accounting File Are Checked

*qacct* read the integer fields of a record of the classic (colon separated) accounting file, e.g. the job number,
the times, the exit status, the slots and the *ru_\** values, without checking them: a field that was no number was
read as 0 and `5x` as 5. Such a record is now reported with "ignoring invalid entry in line ..." and left out, as a
record with a floating point field that is no number has been since 9.2. Every record that sge_qmaster writes is
read as before, a negative exit status too, and *ru_maxrss* and *ru_inblock*, which are written as
floating point numbers, are read up to the decimal point as before.

A job category that contains colons, e.g. `-l h_rt=1:00:00` in an accounting file written by an earlier version or a
string complex value with a colon, shifted the fields after it: *iow*, *maxvmem* and the advance reservation id were
read from the wrong fields, and some such records were skipped. These fields are now read from the end of the
record, so such records are shown with their values.

`qacct -slots` rejects a slot count that is no decimal number with the error "invalid slot count, must be an
unsigned integer". Before, `qacct -slots abc` showed the records of every slot count.

**If you relied on it**, repair hand-edited accounting records so that every integer field is a decimal number.

## Unsigned Integer Attributes Take Decimal Numbers Only

The unsigned integer attributes of the objects that `qconf -A*`, `-M*`, `-m*`, `-aattr` and `-mattr` read, e.g.
*seq_no*, *slots* or *maxujobs*, and the same attributes in the classic spool files, were read as C floating point
numbers: `1e3` was 1000, `5.0` and `0x10` were accepted and `nan` too, a 64 bit value above 2^53 lost its last
digits and the largest 64 bit value 18446744073709551615 was rejected.

Such an attribute now takes a decimal number only, optionally with blanks around it. `1e3`, `5.0`, `0x10`, `-1` and
a value beyond the range of the attribute are rejected with the error "... is not an uint32_t value", `nan`, `inf`
and other text with "error parsing unsigned long value from string ...". An empty value is still 0. 64 bit values
are read exactly. *qconf* and the spool files of 9.0, 9.1 and 9.2 write these attributes as decimal numbers, so
spooled objects are read unchanged.

**If you relied on it**, write the values of unsigned integer attributes as decimal numbers in the files given to
*qconf*.

## JSV Settings Moved to *jsv_params*

The server JSV was configured with the attributes *jsv_url* and *jsv_allowed_mod* of the global configuration, and
its timeout and threshold with the entries *jsv_timeout* and *jsv_threshold* of *qmaster_params*. All four are now
entries of the global attribute *jsv_params*:

    jsv_params                   url=NONE,allowed_mod=ac;h;i;e;o;j;M;N;p;w,timeout=10,threshold=5000

- *url* has the syntax of *jsv_url* but must not contain a blank or a comma, as these separate the entries of
  *jsv_params*. A path with a blank never worked as a server JSV; a path with a comma did.
- *allowed_mod* separates the switches by semicolons instead of commas.
- *timeout* and *threshold* keep their meaning, units and defaults (10 seconds and 5000 milliseconds). The
  threshold is now an integer number of milliseconds only; notations such as `0:0:5` that the old entry also
  accepted are reported as invalid and replaced by the default.
- *jsv_params* accepts only these four entries and rejects any other.

A configuration that contains *jsv_url* or *jsv_allowed_mod* is rejected, e.g.

    attribute "jsv_url" was removed - set "url" in "jsv_params" instead

*jsv_timeout* and *jsv_threshold* in *qmaster_params* have no effect any more. sge_qmaster writes a warning to
its messages file whenever it reads a configuration that still contains one of them: at startup, after every change
of the global configuration and after every change of the local configuration of the master host, e.g.

    "jsv_timeout=30" in "qmaster_params" has no effect any more - set "timeout" in "jsv_params" instead

A new installation writes the defaults into *jsv_params*. The upgrade procedure takes the values of *jsv_url*,
*jsv_allowed_mod*, *jsv_timeout* and *jsv_threshold* over into *jsv_params*, writes the defaults for the ones that
were not set, and removes the old attributes and entries. A *jsv_threshold* given in another notation is converted
to the number of milliseconds that took effect. Words after a tab in *jsv_url* or *jsv_allowed_mod* had no effect
and are not taken over. A *jsv_url* with a blank or a comma cannot be taken over: the upgrade stops before it
changes anything and says so. Move the JSV script to a path without blanks and commas, set *jsv_url* to it in the
old cluster, save its configuration again and repeat the upgrade.

**If you relied on it**, set the values in *jsv_params*, e.g. `qconf -mconf` and
`jsv_params url=script:/opt/jsv/check.sh,allowed_mod=ac;h;N,timeout=30,threshold=0`, and remove *jsv_url* and
*jsv_allowed_mod* from the configuration and *jsv_timeout* and *jsv_threshold* from *qmaster_params*. Clusters
upgraded with the upgrade procedure need nothing.
Scripts that write *jsv_url* or *jsv_allowed_mod* with `qconf -Mconf` or `-Aconf` have to write *jsv_params*
instead.

*jsv_params* applies to the server JSV only. A client JSV, given with `-jsv` to a submit client, takes its timeout
from the environment variable *SGE_JSV_TIMEOUT* and otherwise always waits 10 seconds. Up to 9.1, *qrsh* and
*qlogin* read the cluster configuration, and without *SGE_JSV_TIMEOUT* their client JSV used the *jsv_timeout* of
*qmaster_params*. **If you relied on it**, set *SGE_JSV_TIMEOUT* in the environment of these clients.

## A Tab in a Configuration Value Separates Like a Blank

In the global and the local configurations, a tab ended the value of the attributes that take the rest of the
line, e.g. *qmaster_params*, *execd_params*, *reporting_params*, *jsv_params*, *prolog* or *rsh_command*. The
entries or arguments after the tab were dropped without an error message:

    execd_params                 PTF_MIN_PRIORITY=20<TAB>KEEP_ACTIVE=true

was stored as `PTF_MIN_PRIORITY=20`. A tab now separates like a blank: the value is stored as
`PTF_MIN_PRIORITY=20 KEEP_ACTIVE=true`, and both entries take effect. `qconf -sconf` shows a blank where the
tab was. A tab before or after the value is dropped as before, and so are now blanks and carriage returns at the
end of the value, which were kept before.

**If you relied on it**, check with `qconf -sconf` and `qconf -sconf <host>` that the configurations contain
only what is meant to take effect. A value that was cut at a tab before 9.2 was stored without the dropped part,
so a running cluster and its backups keep the shorter value; the change matters when a configuration is written
again from a file or with `qconf -mconf` that still has the tab. The upgrade procedure writes a warning to its
log for every attribute of a configuration file that contains a tab between two words.

## Parallel Jobs Without Core Binding Start Beside Bound Jobs

As soon as cores of an execution host were bound, by a job or by an advance reservation, the host offered no slot
for a parallel request without core binding, although slots were free. This happened

* for advance reservations (*qrsub -pe*) in any case, and
* for jobs if the cluster had an advance reservation on the host or if *max_reservation* in
  xxqs_name_sxx_sched_conf(5) was greater than 0.

Such requests are now limited by the free slots only, as sequential requests were before. Requests with core
binding still need free cores. This includes the implicit binding that *binding_params* in
xxqs_name_sxx_conf(5) can switch on.

**Impact:** Parallel jobs that stayed pending before now start on hosts where other jobs or advance reservations
have bound cores. A job without core binding may use every core of the host, also the bound ones. Request core
binding for these jobs, or switch on implicit binding, if they have to stay on cores of their own.

A job or an advance reservation without core binding no longer hides the cores that others have bound at the same
time. Before, a request with core binding could get cores that were already bound to an advance reservation. Such a
request outside of an advance reservation now stays pending, or is refused, until cores are free. Jobs that request
core binding inside an advance reservation that itself has no core binding are not covered by this change.

## Event Clients: Job Urgency and Task Tickets Have Events of Their Own

The scheduler recalculates the urgency and the tickets of the jobs in each scheduling run.
Up to 9.1, the qmaster distributed these values with the modify events of the job and of the array task, so a
scheduling run caused a modify event for nearly every job. The values are now kept in two sub-objects, the
urgency of a job and the tickets of an array task or of the template of a pending job. Two new event types
distribute changes of them:

- `sgeE_JOB_URGENCY_MOD` carries the urgency of one job; its keys are the job number.
- `sgeE_JOB_TICKETS_MOD` carries the tickets of one array task; its keys are the job and the task number. If
  the job holds the task enrolled, the tickets belong to that task, otherwise to the template of the job.

A scheduling run sends the urgency and the tickets of the template at most once per job. The two event types
follow `sgeE_JOB_FINISH` in the list of event types, so the numbers of all event types after `sgeE_JOB_FINISH`
are higher by two than in 9.1.

**Impact on event clients:** `sgeE_JOB_MOD` no longer carries the urgency of the job, and `sgeE_JATASK_MOD` no
longer carries the tickets of the task. The list and add events still carry the complete objects. An event
client that reads the urgency or the tickets of tasks has to subscribe the new event types; the event mirror
subscribes them together with the job events and applies them to the mirrored jobs. `sgeE_JOB_MOD` still
carries the template of the job with its tickets, so a client that subscribes only `sgeE_JOB_MOD` gets the
tickets of the template as well, but only with the next modify event of the job. The number and the state of
the template of a pending job reach a mirror only with the next `sgeE_JOB_MOD`, too.
*qevent -all* prints the new events; its *-testsuite* and *-trigger* modes do not subscribe them.

The tickets of the granted queue instances of a running task (the per-slot tickets that *qstat -ext -g t*
shows for tightly integrated parallel jobs) travel with `sgeE_JOB_TICKETS_MOD` as well. If a granted queue
instance of the task holds tickets, the payload of the event carries them in the list `JTIX_queues`, one entry
per queue instance, named by `JTIX_qname`; the event mirror moves them into the granted queue instances
(`JG_tickets`). The list is the complete state: a payload without `JTIX_queues` means that no granted queue
instance of the task holds tickets, and the receiver clears them; a queue instance without an entry has no
tickets either. `sgeE_JATASK_MOD` no longer carries them, and a change of these tickets no longer sends a
modify event of the task.

## AFS Support Removed

The AFS support of the original code base was incomplete: it needed the commands *get_token_cmd*, *forge* and
*SetToken*, which were never part of the product. It is removed in 9.2:

* The security mode `afs` in the bootstrap file is refused at startup, like the modes `csp`, `dce` and
  `kerberos`, see xxqs_name_sxx_bootstrap(5).
* The configuration attributes *set_token_cmd*, *pag_cmd* and *token_extend_time* are gone. *qconf -mconf* and
  *qconf -Mconf* refuse a configuration that sets one of them, with any value including *NONE*. See
  [Upgrade Notes](06_upgrade_notes.md) for configurations written by an older version.
* *inst_sge -afs* ends with a message instead of installing a cluster, and the binary *sge_coshepherd* is no
  longer part of the distribution.
* The shepherd state 29 (`SSTATE_AFS_PROBLEM`) is no longer reported. Its text is kept, so that older
  accounting records can still be explained.

[//]: # (Each file has to end with two empty lines)

