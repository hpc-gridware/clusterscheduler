---
title: qconf
section: 1
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

`qconf` - xxQS_NAMExx command to customise configuration objects and get or change the state of cluster components.  

# SYNTAX

`qconf` *\<options\>*

# DESCRIPTION

`Qconf` allows the system administrator to add, delete, and modify the current xxQS_NAMExx configuration, including 
queue management, host management, complex management and user management. `Qconf` also allows you to examine the 
current queue configuration for existing queues.

Some *\<options\>* of `qconf` start up an editor indicated by the environment variable *EDITOR*. If such a variable 
is not set then as default the vi(1) editor will be started.

`Qconf` allows the use of the backslash, '\\', character at the end of a line to indicate that the next line is a 
continuation of the current line. When displaying settings, such as the output of one of the `-s...` options, `qconf` 
will break up long lines (lines greater than 80 characters) into smaller lines using backslash line continuation 
where possible. Lines will only be broken up at commas or whitespace. This feature can be disabled by setting the 
*SGE_SINGLE_LINE* environment variable.

Operations of `qconf` (add, modify or delete) will not have an effect on ongoing decisions of the *scheduler* 
component in xxqs_name_sxx_qmaster(8). Changes will be effective with the next scheduling cycle. The same applies
for execution, configuration and queue settings which will be in effect for the next job that is
started on/in the corresponding object. 

Unless denoted otherwise, `qconf` *\<options\>* and the corresponding operations are available to all users
with a valid account but some of them require root/manager privileges. 

# OPTIONS

## -aattr *obj_spec* *attr_name* *val* *obj_instance*,...
Adds entries to the list attribute *attr_name* of each object named in *obj_instance*. An entry the attribute holds
already is left unchanged and reported, the others are added. For an attribute that holds a single value the value
is set. The queue *load_thresholds* is an example of a list attribute: entries are added with `-aattr`, changed with
`-mattr`, removed with `-dattr`, and the whole list is replaced with `-rattr`; see ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -Aattr *obj_spec* *fname* *obj_instance*,...
Adds entries to the attributes given in the file *fname*, as `-aattr` does for one attribute; see ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -a*obj* \[*name*\]
Adds an object interactively: `qconf` opens a template (or, where noted, an existing
configuration) in an editor (the one named by `$EDITOR`) and registers the result on
exit — the interactive counterpart of the file-based `-A<obj>`, and an upsert
(`-a<obj>` and `-m<obj>` are interchangeable: an object whose name already exists is
modified rather than rejected). `-a<obj>` is available for `-acal` (calendar),
`-ackpt` (checkpointing environment), `-ace` (complex entries), `-ae` (execution
host), `-ahgrp` (host group), `-ap` (parallel environment), `-aprj` (project), `-aq`
(cluster queue), `-arole` (role), `-arqs` (resource quota set) and `-auser` (user),
plus `-astree` (share tree) and `-aconf` (cluster/host configuration).

Most variants take an optional object name; if it is omitted a generic template named
`template` is offered for editing, and if it is given it pre-fills the template's name
field. The object's configuration follows the format of its man page:

| Option | Object | Argument | Format |
|--------|--------|----------|--------|
| `-acal`   | calendar | \[*calendar_name*\] | xxqs_name_sxx_calendar_conf(5) |
| `-ackpt`  | checkpointing environment | \[*ckpt_name*\] | xxqs_name_sxx_checkpoint(5) |
| `-ace`    | complex entries | \[*ce_name*\] | xxqs_name_sxx_complex(5) |
| `-ae`     | execution host | \[*host_template*\] | xxqs_name_sxx_host_conf(5) |
| `-ahgrp`  | host group | *group* | xxqs_name_sxx_hostgroup(5) |
| `-ap`     | parallel environment | \[*pe_name*\] | xxqs_name_sxx_pe(5) |
| `-aprj`   | project | \[*name*\] | xxqs_name_sxx_project(5) |
| `-aq`     | cluster queue | \[*queue_name*\] | xxqs_name_sxx_queue_conf(5) |
| `-arole`  | role | \[*role_name*\] | xxqs_name_sxx_role(5) |
| `-arqs`   | resource quota set | \[*rqs_name*\] | xxqs_name_sxx_resource_quota(5) |
| `-auser`  | user | \[*name*\] | xxqs_name_sxx_user(5) |
| `-astree` | share tree | *(none)* | xxqs_name_sxx_share_tree(5) |
| `-aconf`  | cluster/host configuration | *host*,... | xxqs_name_sxx_conf(5) |

Object-specific notes:

- `-ae` is the one variant that does not offer a generic template: it opens an
  existing execution host's configuration, the entry named `template` when
  *host_template* is omitted. A name that is no execution host is reported as such
  and nothing is opened — a new host is created by editing the `template` entry and
  giving it a name, which is also what `-ae` without an argument is for.
- `-aconf` invokes an editor for each host in the comma-separated list and adds (or
  modifies) that host's local configuration.
- `-astree` is a singleton and takes no name argument; it creates the share tree, or
  modifies it if one already exists (`-astree` and `-mstree` are interchangeable).
- Usersets (ACLs) have no template-editor add: create one from a file with `-Au`, or
  add a user to an ACL with `-au` (which creates the ACL if it does not yet exist;
  see below). The scheduler configuration always exists and has no add form.
- `-ahgrp` refuses a name beginning with "@@". Such a name belongs to the host group
  carrying the host list of a cluster queue, which is created with its queue and by
  nothing else (see xxqs_name_sxx_hostgroup(5)). The upsert is unaffected: applied to
  a queue host group that exists, `-ahgrp` modifies its member list like `-mhgrp`.
- `-aq` refuses a queue name longer than the limit given for *queue_name* in
  xxqs_name_sxx_types(1), so that the name of the host group derived from it still
  fits the spool file name limit.

Requires root/manager privileges.

## -A*obj* *fname*|*dir*
Adds objects from a file or a directory of files. `-A<obj>` is an upsert and is
interchangeable with `-M<obj>`: if the argument is a file, the single object it
contains is added, or modified if an object of that name already exists; if it is a
directory, every (non-hidden) regular file in it is added or modified and a one-line
summary is printed. See `-M<obj>` above for the full description, the per-object
file-format table and the object-specific notes (`-Aconf` basename keying, `-Ae` host
resolution, `-Arqs` rule-set semantics, the `-Astree` singleton). `-A<obj>` is
available for the same objects as `-M<obj>`: `-Acal`, `-Ackpt`, `-Ace`, `-Ae`,
`-Ahgrp`, `-Ap`, `-Aprj`, `-Aq`, `-Arole`, `-Arqs`, `-Au` (userset/ACL), `-Auser`,
`-Astree` (share tree) and `-Aconf` (cluster/host configuration).

`-Astree` takes a single *fname* (the share tree is a singleton); the scheduler
configuration always exists and has no add form. The restrictions noted at `-a<obj>`
apply here as well: `-Ahgrp` refuses to create a host group whose name begins with
"@@", and `-Aq` refuses a queue name too long for the host group derived from it.
See also `-dry`, `-strict` and the EXIT STATUS section. Requires root/manager
privileges.

## -ah *hostname*,...
Adds hosts *hostname* to the xxQS_NAMExx trusted host list. A host must be in this list to execute administrative
xxQS_NAMExx commands, the sole exception to this being the execution of `qconf` on the xxqs_name_sxx_qmaster(8)
node. The default xxQS_NAMExx installation procedures add all designated execution hosts (see the `-ae`
option above) to the xxQS_NAMExx trusted host list automatically. Requires root/manager privileges.

The trusted host list is the *@admin_hosts* host group (see xxqs_name_sxx_hostgroup(5)). *hostname* may
therefore also be the name of a host group (*@group*), which adds a reference to that group rather than a
single host; every host the group resolves to is then an administrative host. Adding a host that is already
a member is refused. Several names are one request: if any of them is refused, none of them is added.

*hostname* may also be a **matcher** -- see xxqs_name_sxx_hostgroup(5) -- which admits every host
whose name fits the pattern, without any further administrative act per host. Because that is a
standing grant, it is reported when one is introduced:

    $ qconf -ah 'host:mgmt*'
    WARNING: @admin_hosts now contains a matcher. Every host whose name matches "mgmt*" is thereby
    admitted as an administrative host without any further administrative act: host:mgmt*

    host:mgmt* added to administrative host list

Note the quotes. See *MESSAGES AND QUOTING* below.

## -am *user*,...
Adds the indicated users to the xxQS_NAMExx manager list. Requires root/manager privileges.

The manager list is the *manager* access list (see xxqs_name_sxx_access_list(5)). This switch is a
convenience equivalent of `-au` *user* *manager*.

## -ao *user*,...
Adds the indicated users to the xxQS_NAMExx operator list. Requires root/manager privileges.

The operator list is the *operator* access list (see xxqs_name_sxx_access_list(5)). This switch is a
convenience equivalent of `-au` *user* *operator*.

## -as *hostname*, ...
Add hosts *hostname* to the list of hosts allowed to submit xxQS_NAMExx jobs and control their behavior only.
Requires root/manager privileges.

The submit host list is the *@submit_hosts* host group (see xxqs_name_sxx_hostgroup(5)). *hostname* may
therefore also be the name of a host group (*@group*), which adds a reference to that group rather than a
single host; every host the group resolves to is then a submit host. Adding a host that is already a member
is refused. Several names are one request: if any of them is refused, none of them is added.

*hostname* may also be a **matcher**, with the same effect and the same warning as for `-ah`; see
xxqs_name_sxx_hostgroup(5) and *MESSAGES AND QUOTING* below.

## -astnode *node_path*=*shares*, ...
Adds the specified share tree node(s) to the share tree (see xxqs_name_sxx_share_tree(5)). The *node_path* is a
hierarchical path (*\[/\]node_name\[\[/.\]node_name...\]*) specifying the location of the new node in the share
tree. A *node_name* after `/` names a direct child of the node before it, a *node_name* after `.` a node at any
depth below it, and `*` matches any node name; see *NODE PATHS* in xxqs_name_sxx_share_tree(5). The base name of
the node_path is the name of the new node; it is added below the node the node_path without its base name names.
The node is initialized to the number of specified shares. Requires root/manager privileges.

## -at *thread_name*
Activates an additional thread in the xxqs_name_sxx_qmaster(8) process. *thread_name* might be only *'scheduler'*.
The corresponding thread is only started when it is not already running. There might be only one scheduler in the
master process at the same time.

## -au *user*,... *acl_name*,...
Adds users to xxQS_NAMExx access control lists (ACL). Those lists are used for object usage authentication.
Requires root/manager privileges.

## -cb
This parameter can be used since xxQS_NAMExx version 6.2u5 in combination with the command line switch `-sep`.
In that case the output of the corresponding command will contain information about the added job to core binding
functionality. If *-cb* switch is not used then *-sep* will behave as in xxQS_NAMExx version 6.2u4 and below.

Please note that this command-line switch will be removed from xxQS_NAMExx with the next major release.

## -dry
Modifier for the file and directory based add and modify operations (`-A`*obj* and `-M`*obj*, including `-Arqs`,
`-Mrqs`, `-Mc`, `-Aconf` and `-Mconf`) and for every delete operation (`-d`*obj* and `-D`*obj*, including `-de`,
`-dconf`, `-Dconf`, `-Drqs` and `-dstree`), and for `-clearusage`. The requested actions are validated and reported (for
example `[dry-run] would add "name"`) but nothing is changed. Useful for checking a directory of definitions before
applying it: a file that cannot be parsed or refers to an object that does not exist is reported, with the checks
described under `-strict`. A delete under `-dry` reports each object it would delete and refuses a name that does not exist; whether
xxqs_name_sxx_qmaster(8) would refuse a delete for another reason, for example because the object is still referenced,
is only found out by deleting. `-clearusage` under `-dry` reports each user and project whose usage it would clear and
how many of them there are, and clears nothing.

Every other option that changes something has no dry mode, including the export options (`-S`*obj*), which write
files. A command line that combines `-dry` with such an option is refused as a whole before any of it is carried out,
with a message naming each of these options and a non-zero exit status. Options that only show or list objects may
be given together with `-dry`.

## -strict
Modifier for the file/directory based add and modify operations (`-Acal`/`-Mcal` and the equivalents for other
objects). When a directory is given, all files are read and validated first and the batch is applied only if every
file is valid; if any file fails, nothing is applied. A file fails when it cannot be parsed, or when it refers to an
object that exists neither in xxqs_name_sxx_qmaster(8) nor among the other files of the batch: for example a cluster
queue naming an unknown host group, calendar, parallel environment, access list or complex attribute, a parallel
environment, execution host, project, role or configuration naming an unknown access list or project, a user whose
default project does not exist, a resource quota set or scheduler configuration naming an unknown complex attribute,
or a share tree naming an unknown user or project. A host group or role that would be part of a cycle of member groups
or parent roles, once the batch is applied, fails as well, and so does an access list with a combination of values
that is never allowed (see xxqs_name_sxx_access_list(5)), for example a functional share for a list that is no
department. An object may refer to another object of the same batch,
whatever the order of the files.

This is a pre-apply check, not a multi-object transaction: once validation passes, a failure only the apply can
detect can still leave earlier objects applied. Such failures depend on the running cluster rather than on the files,
for example an advance reservation that holds slots of a parallel environment the change lowers, or a host name that
no longer resolves. A directory that is sent in several requests (see `-M<obj>`) is checked as a whole: every request
is first sent as a dry run, and the requests are applied only when no file of any of them failed.

Without `-strict` the same checks run, but a file that fails is skipped and the other files are applied. An object
that refers to a skipped one is then refused while applying, because the object it refers to does not exist. A
resource quota set file and the complex list (`-Mc`) hold a list of objects; a directory of resource quota set files
and a complex list are always handled as with `-strict`. A complex list that removes an attribute still used by a
queue, a host, a resource quota set or the scheduler configuration is refused as a whole.

## -S*obj* *name*|*dir*
Exports (saves) objects to re-importable files, the inverse of the `-A`/`-M` bulk add/modify operations.
`-S<obj>` is available for the importable configuration objects: `-Scal` (calendar), `-Sckpt` (checkpointing
environment), `-Sce` (complex entries), `-Se` (exec host), `-Shgrp` (host group), `-Sp` (parallel environment),
`-Sprj` (project), `-Sq` (cluster queue), `-Srole` (role), `-Srqs` (resource quota set), `-Su` (userset) and
`-Suser` (user), plus the two singletons `-Sstree` (share tree) and `-Ssconf` (scheduler configuration), and the
bespoke `-Sconf` (cluster/host configuration).

If the argument is an existing directory or ends with a `/`, `-S<obj>` runs in **directory mode**: every object of
that type is written to its own file inside the directory, each file named after the object; the directory is
created if it does not exist. Otherwise the argument is treated as a single object name and that one object is
written to a file of that name in the current directory. Each exported file uses the same format the matching
`-A<obj>`/`-M<obj>` reads, so it re-imports unchanged; for example `qconf -Sq queues/` followed by `qconf -Aq
queues/` round-trips every queue.

In directory mode only objects a re-import can create are written, so three kinds of entry are left out: the
execution host list's `template` and `global`, which carry defaults rather than a host; the host group
`@exec_hosts`, which xxqs_name_sxx_qmaster(8) derives from the execution host list and which no write may change;
and the host groups named `@@`*queue*, which carry the host list of their cluster queue and are created and
removed with it - that host list is exported with the queue, in the queue's own file. Naming one of them
explicitly still exports it, for example `qconf -Shgrp @exec_hosts`: a name is a request for that one object and
not a sweep.

By default an existing destination file is left untouched and skipped with a warning, the other objects are still
exported, and `qconf` exits non-zero; use `-y` to overwrite. Under
`-fmt json` each file is written as JSON with a `.json` suffix. An object whose name is not a valid file name (for
example, one containing `/` or beginning with `-`), or two objects in a directory export whose names differ only in
case, are reported as an error and not written. The singletons `-Sstree` and `-Ssconf` take a file name only — a
directory argument is rejected. `-Sconf` takes a single host name (or `global`) or a directory; in directory mode
it writes the global configuration (file `global`) and every host's local configuration (one file per host). Unlike
`-sconf`, `-Sconf` does not accept a comma-separated host list. Export is read-only and does not require
root/manager privileges.

## -clearusage
Clears all user and project usage from the share tree. All usage will be initialized back to zero.

The usage is cleared at once in xxqs_name_sxx_qmaster(8). Event clients such as the scheduler see the change
with the next share tree tick (`STREE_TICK_INTERVAL` in xxqs_name_sxx_conf(5)). The changed users and projects are
written to the spooling database afterwards, together with the booked usage, at the interval set by `STREE_SPOOL_INTERVAL` in
xxqs_name_sxx_conf(5). If xxqs_name_sxx_qmaster(8) terminates abnormally before that, the usage of the objects
not yet written is restored when it starts again. A regular shutdown writes all of them.

With `-dry` nothing is cleared: each user and project that has usage is reported (for example
`[dry-run] would clear the usage of user "name"`), followed by the number of users and projects. Requires
root/manager privileges, with and without `-dry`.

## -cq *wc_queue_list*
Cleans queue from jobs which haven't been reaped. Primarily a development tool. Requires root/manager/operator
privileges. Find a description of *wc_queue_list* in xxqs_name_sxx_types(1).

## -dattr *obj_spec* *attr_name* *val* *obj_instance*,...
Removes entries from the list attribute *attr_name* of each object named in *obj_instance*. An entry is named by its
name: in an attribute holding *name=value* pairs a name alone is enough (e.g., `mem_used,mem_free` for
*load_thresholds*), and a value given with it is not compared. An entry the attribute does not hold is reported, the
others are removed. For an attribute that holds a single value (e.g., *slots* or *tmpdir* of a queue, *enabled* of a
resource quota set) `-dattr` is refused and the object is left unchanged; the *when* of a checkpointing environment
is the exception, the flag letters given are removed. See ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -Dattr *obj_spec* *fname* *obj_instance*,...
Removes entries from the attributes given in the file *fname*, as `-dattr` does for one attribute. The file is refused
as a whole if it names an attribute holding a single value; see ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -d*obj* *name*,...
Deletes objects by a comma-separated list of names — the name-list counterpart of the
file/directory `-D<obj>` deletes. `-d<obj>` is available for: `-dcal` (calendar),
`-dckpt` (checkpointing environment), `-dce` (complex entries), `-de` (execution
host), `-dhgrp` (host group), `-dp` (parallel environment), `-dprj` (project), `-dq`
(cluster queue), `-drole` (role), `-drqs` (resource quota set), `-dul` (userset/ACL),
`-duser` (user) and `-dconf` (cluster/host configuration). The share tree and
scheduler configuration are singletons with no name-list delete (use `-dstree`).

More than one object may be deleted at once by giving a comma-separated list of names:

| Option | Object | Argument |
|--------|--------|----------|
| `-dcal`   | calendar | *calendar_name*,... |
| `-dckpt`  | checkpointing environment | *ckpt_name*,... |
| `-dce`    | complex entries | *ce_name*,... |
| `-de`     | execution host | *host_name*,... |
| `-dhgrp`  | host group | *group*,... |
| `-dp`     | parallel environment | *pe_name*,... |
| `-dprj`   | project | *project*,... |
| `-dq`     | cluster queue | *queue_name*,... |
| `-drole`  | role | *role_name*,... |
| `-drqs`   | resource quota set | *rqs_name_list* |
| `-dul`    | userset (ACL) | *acl_name*,... |
| `-duser`  | user | *user_list* |
| `-dconf`  | cluster/host configuration | *host*,... |

Object-specific notes:

- `-dconf` deletes the local configuration entries of the named host(s).
- `-dq` removes the cluster queue(s) but lets active jobs run to completion.
- `-drole` deletion is refused if a role is still referenced as a parent by another
  role.
- `-dul` deletes whole usersets (ACLs); to remove individual users *from* an ACL use
  `-du` (see below) instead.
- `-dul` deletion is refused for the reserved *manager* and *operator* usersets, which
  hold the cluster's manager and operator lists (see xxqs_name_sxx_access_list(5)).
  Remove their members instead.
- `-dul` deletion is refused while a cluster queue, parallel environment, project, host,
  role, the global configuration or an advance reservation uses the userset. The message
  names every advance reservation in question; the userset can be deleted once these
  reservations have ended or have been deleted with qrdel(1).
- `-dce` deletion is refused while the scheduler configuration, a cluster queue, host,
  resource quota set or an advance reservation refers to the complex. An advance
  reservation refers to it when it requests the complex or holds an amount of a consumable
  because of its *default*. A characteristic of a resource map counts as well, in the
  values of a host or queue and in the request of an advance reservation. The message
  names every advance reservation in question; the complex can be deleted once these
  reservations have ended or have been deleted with qrdel(1). The same applies to a
  complex that is missing in the file of `-Mc` or removed in the editor of `-mc`.
- `-dhgrp` deletion is refused for the three reserved host groups and for the host
  group of a cluster queue, whose name begins with "@@": that group is removed with
  its queue, so use `-dq` (see xxqs_name_sxx_hostgroup(5)).
- Host groups, roles and cluster queues of one name list are deleted in the order
  their references need, not in the order given; see `-D<obj>`. Host group names are
  compared regardless of case there.

Requires root/manager privileges.

## -D*obj* *fname*|*dir*
Deletes objects named in a file or a directory of files — the file/directory
counterpart of the comma-separated `-d<obj>` name-list deletes, and a companion to
`-A<obj>`/`-M<obj>`/`-S<obj>`. Each file is read, the object named in it is deleted,
and the rest of the file content is ignored, so a file produced by `-S<obj>` (or any
`-A<obj>`/`-M<obj>` input file) can be passed directly. `-D<obj>` is available for:
`-Dcal` (calendar), `-Dckpt` (checkpointing environment), `-Dce` (complex entries),
`-De` (execution host), `-Dhgrp` (host group), `-Dp` (parallel environment), `-Dprj`
(project), `-Dq` (cluster queue), `-Drole` (role), `-Drqs` (resource quota set),
`-Du` (userset/ACL), `-Duser` (user) and `-Dconf` (cluster/host configuration). The
share tree and scheduler configuration are singletons with no `-D` form (use
`-dstree`).

If the argument is a directory, every (non-hidden) regular file in it is processed as
one bulk delete, in the byte order of the file names: it is confirmed interactively unless `-y` is given, and `-dry`
previews it without deleting anything. Deletion is idempotent — an object named in a
file that no longer exists is reported and skipped rather than treated as an error.
Like a bulk add or modify (see `-M<obj>`), a delete of more than 1000 objects - from a
directory or from a `-d<obj>` name list - is sent in several requests of at most 1000
names each, in the order given; a request whose deletes fail does not stop the
following ones, and *gdi_timeout* applies to each request. Host groups, cluster
queues and roles are the exception: they are always deleted in one request, see
`-M<obj>`. Such a delete, from a directory or from a `-d<obj>` name list, is carried
out in the order their references need rather than in the order given: a host group
before the groups of the same delete it names as members, a role before its parent
roles of the same delete, a cluster queue before the queues of the same delete it
subordinates; host group names are compared regardless of case. An object referred
to by one that is not deleted is refused as before.
Two cluster queues subordinating each other cannot be deleted in one request: each
is still referred to by the other when its turn comes; remove the subordination with
`-mq` first. Objects without such a reference keep the order given, and the messages
follow the order of deleting.
Each object is identified by the name field of its file:

| Option | Object | Name taken from |
|--------|--------|-----------------|
| `-Dcal`   | calendar | `calendar_name` field |
| `-Dckpt`  | checkpointing environment | `ckpt_name` field |
| `-Dce`    | complex entries | `name` field |
| `-De`     | execution host | `hostname` field (resolved) |
| `-Dhgrp`  | host group | `group_name` field |
| `-Dp`     | parallel environment | `pe_name` field |
| `-Dprj`   | project | object name |
| `-Dq`     | cluster queue | `qname` field |
| `-Drole`  | role | `name` field |
| `-Drqs`   | resource quota set | rule-set name(s) |
| `-Du`     | userset (ACL) | object name |
| `-Duser`  | user | object name |
| `-Dconf`  | cluster/host configuration | file *basename* (host) |

Object-specific notes:

- `-Dconf` keys on the host name taken from the file *basename* (not a field in the
  file), matching `-Aconf`/`-Mconf`.
- `-De` resolves each host name before deleting it.
- `-Drole` deletion is refused if a role is still referenced as a parent by another
  role.
- `-Dq` lets active jobs run to completion.
- `-Dhgrp` deletion is refused for the three reserved host groups and for the host
  group of a cluster queue, whose name begins with "@@" (see
  xxqs_name_sxx_hostgroup(5)).

Requires root/manager privileges.

## -dh *host_name*,...
Deletes hosts from the xxQS_NAMExx trusted host list. The host on which xxqs_name_sxx_qmaster(8) is currently
running cannot be removed from the list of administrative hosts. Requires root/manager privileges.

The trusted host list is the *@admin_hosts* host group (see xxqs_name_sxx_hostgroup(5)), so only a **direct**
member is removed: *host_name* may be a host or a host group reference (*@group*). Deleting a host that is an
administrative host only because some nested group contains it is refused, naming the containing group(s) --
change the nesting with `-mhgrp` instead. Deleting a host that is not a member at all is refused as well.

A **matcher** is removed the same way, and the argument passes through the same normalisation as
on entry -- so whoever wrote `'host:gpu*.example.com'` and finds `host:gpu*` in the display can
remove it with either spelling. A removal is normalised but not judged: it produces no warning
about what the entry would have admitted, because the grant is being taken away.
Both refusals exit non-zero. Several names are one request: if any of them is refused, none of them is
removed.

## -dm *user*\[,*user*,...\]
Deletes managers from the manager list. It is not possible to delete the admin user or the user root
from the manager list. Requires root/manager privileges.

## -do *user*\[,*user*,...\]
Deletes operators from the operator list. It is not possible to delete the admin user or the user root
from the operator list. Requires root or manager privileges.

## -ds host_name,... \<delete submit host>
Deletes hosts from the xxQS_NAMExx submit host list. Requires root or
manager privileges.

The submit host list is the *@submit_hosts* host group (see xxqs_name_sxx_hostgroup(5)), so only a **direct**
member is removed: *host_name* may be a host or a host group reference (*@group*). Deleting a host that is a
submit host only because some nested group contains it is refused, naming the containing group(s) -- change
the nesting with `-mhgrp` instead. Deleting a host that is not a member at all is refused as well. Both
refusals exit non-zero. Several names are one request: if any of them is refused, none of them is removed.

## -dstnode *node_path*,...
Deletes the specified share tree node(s). The *node_path* is a hierarchical path
(\[/\]node_name\[\[/.\]node_name...\]) specifying the location of the node to be deleted in the share tree. A
*node_name* after `/` names a direct child of the node before it, a *node_name* after `.` a node at any depth below
it, and `*` matches any node name; see *NODE PATHS* in xxqs_name_sxx_share_tree(5). Requires root/manager
privileges.

## -dstree
Deletes the current share tree. Requires root/manager privileges.

## -du *user*,... *acl_name*,...
Deletes one or more users from one or more xxQS_NAMExx access control lists (ACLs). Requires
root/manager privileges.

The user *root* and the admin user cannot be removed from the reserved *manager* and *operator* access
lists (see xxqs_name_sxx_access_list(5)), the same restriction that applies to `-dm` and `-do`.

## -fmt *plain*|*json*
Selects the serialization format for the show (`-s*`) and file based add/modify (`-A*`/`-M*`) operations.
`plain` (the default) is the traditional flatfile ASCII format. `json` emits/reads a structured JSON
representation driven by the same object field definitions, with values typed natively (numbers, booleans,
nested arrays). How memory and time valued attributes are rendered is controlled by `-fmtval` (see below).
The interactive editor based operations (`-m*`) always use the plain format. This modifier may appear
anywhere on the command line.

## -fmtval *compact*|*numeric*
Controls how memory and time valued attributes are rendered in `-fmt json` output (it has no effect on the
plain format). `compact` (the default) keeps the human readable unit and colon notation also used by the plain
format, for example `1.5G` for a memory value and `0:5:0` for a time value. `numeric` renders the same values
as plain numbers in their base unit, that is bytes for memory and seconds for time. An unlimited value is
always emitted as the string `INFINITY`. On input, both forms (as well as a native number) are accepted
regardless of this setting. This modifier may appear anywhere on the command line.

## -help
Prints a listing of all options.

## -km
Forces the master component/process xxqs_name_sxx_qmaster(8) to terminate in a controlled fashion.

## -ke[j] *host*,...|**all**
`-ke` and `-kej` terminate the execution component/daemon xxqs_name_sxx_execd(8) on the specified execution *hosts*.
In difference to `-ke`, the `-kej` variant aborts all jobs running on the specified machines, prior to the
termination of the corresponding xxqs_name_sxx_execd(8). Instead of a *host* or *host* list it is possible to
specify the keyword **all** which will shut down all registered xxqs_name_sxx_execd(8) components/daemons at
xxqs_name_sxx_qmaster(8). Job abort via triggered by `-kej` will result in **dr** state of running jobs until the
xxqs_name_sxx_execd(8) process ist running again. Requires root/manager privileges.

## -kec *id*,... | **all**
Used to shut down event clients registered at xxqs_name_sxx_qmaster(8). The comma separated event client list
specifies the event clients to be addressed by the `-kec`; an id is a decimal number as shown by `-secl`. If the
keyword **all** is specified instead of an event client list, all running event clients except special clients like
the *scheduler* thread are terminated.
Requires root/manager privilege.

## -ks | -kt *name*
Terminates a thread in the xxqs_name_sxx_qmaster(8) component/process. Currently, it is only
supported to shut down the **scheduler** thread. The command will only be successful if the corresponding thread
is running.`-ks` is an equivalent for `-kt scheduler`.
Requires root/manager privileges.

## -mattr *obj_spec* *attr_name* *val* *obj_instance*,...
Changes the value of entries of the list attribute *attr_name* of each object named in *obj_instance*. An entry the
attribute does not hold is added and reported. `NONE` is refused for a list attribute, `-rattr NONE` empties it. For
an attribute that holds a single value the value is set; see ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -Mattr *obj_spec* *fname* *obj_instance*,...
Changes the attributes given in the file *fname*, as `-mattr` does for one attribute; see ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -mc
The complex configuration (see xxqs_name_sxx_complex(5)) is retrieved, an editor is executed and on exit the
changed complex configuration is registered with xxqs_name_sxx_qmaster(8) upon exit of the editor. Requires
root/manager privilege.

## -Mc *fname*
Overwrites the complex configuration by the contents of *fname*. The argument file must comply to the format
specified in xxqs_name_sxx_complex(5). Requires root or manager privilege.

## -m*obj* \[*name*\]
Retrieves the current configuration of an object, opens it in an editor (the one
named by the `$EDITOR` environment variable), and on exit registers the changed
configuration with xxqs_name_sxx_qmaster(8) — the interactive counterpart of the
file-based `-M<obj>`. `-m<obj>` is available for the same configuration objects as
`-S<obj>`/`-M<obj>`: `-mcal` (calendar), `-mckpt` (checkpointing environment),
`-mce` (complex entries), `-me` (execution host), `-mhgrp` (host group), `-mp`
(parallel environment), `-mprj` (project), `-mq` (cluster queue), `-mrole` (role),
`-mrqs` (resource quota set), `-mu` (userset/ACL) and `-muser` (user), plus the
singletons `-mstree` (share tree) and `-msconf` (scheduler configuration), and
`-mconf` (cluster/host configuration).

Most variants take the name of the object to edit. If no object of that name exists
yet, a generic template (pre-filled with the given name) is offered for editing and
the object is added on exit — `-m<obj>` and `-a<obj>` are interchangeable. The
object's configuration follows the format of its man page:

| Option | Object | Argument | Format |
|--------|--------|----------|--------|
| `-mcal`   | calendar | *calendar_name* | xxqs_name_sxx_calendar_conf(5) |
| `-mckpt`  | checkpointing environment | *ckpt_name* | xxqs_name_sxx_checkpoint(5) |
| `-mce`    | complex entries | *ce_name* | xxqs_name_sxx_complex(5) |
| `-me`     | execution host | *hostname* | xxqs_name_sxx_host_conf(5) |
| `-mhgrp`  | host group | *group* | xxqs_name_sxx_hostgroup(5) |
| `-mp`     | parallel environment | *pe_name* | xxqs_name_sxx_pe(5) |
| `-mprj`   | project | *project* | xxqs_name_sxx_project(5) |
| `-mq`     | cluster queue | *queuename* | xxqs_name_sxx_queue_conf(5) |
| `-mrole`  | role | *role_name* | xxqs_name_sxx_role(5) |
| `-mrqs`   | resource quota set | \[*rqs_name*\] | xxqs_name_sxx_resource_quota(5) |
| `-mu`     | userset (ACL) | *acl_name* | xxqs_name_sxx_access_list(5) |
| `-muser`  | user | *user* | xxqs_name_sxx_user(5) |
| `-mstree` | share tree | *(none)* | xxqs_name_sxx_share_tree(5) |
| `-msconf` | scheduler configuration | *(none)* | xxqs_name_sxx_sched_conf(5) |
| `-mconf`  | cluster/host configuration | \[*host*,... \| **global**\] | xxqs_name_sxx_conf(5) |

Object-specific notes:

- `-me` is the exception to the implicit add: an execution host is not created from
  a name. A name that is no execution host is reported as such, and a new host is
  added by editing the `template` entry with `-ae` and giving it a name.
- `-mconf` edits the configuration of the given host(s); if the argument is omitted
  or **global**, the global configuration is edited. A configuration that does not
  yet exist is created.
- `-mrqs` edits the named resource quota set, or all rule sets if *rqs_name* is
  omitted. What is saved is added or modified; a rule set that was shown and is
  **missing** from the saved text is left untouched and reported as still being
  there -- delete one with `-drqs`. Up to version 9.1 such a rule set was
  deleted, see the compatibility notes of 9.2.
- `-mstree` and `-msconf` are singletons and take no name argument; `-mstree`
  creates the share tree if none exists (`-mstree` and `-astree` are
  interchangeable).
- `-mhgrp` edits the host group of a cluster queue (a name beginning with "@@") like
  any other group -- its member list is the host list of that queue, and `-mq` writes
  the same list. What is refused is naming such a group in the member list of another
  host group, and likewise in the *hostlist* of another cluster queue under `-mq`: a
  queue host group belongs to its queue and cannot be referenced (see
  xxqs_name_sxx_hostgroup(5)).
- `-mu` refuses to remove *ACL* from the *type* of a userset while an advance reservation
  uses the userset. The message names every advance reservation in question. The same
  applies to `-Mu` and `-Au` (see xxqs_name_sxx_access_list(5)).

Requires root/manager privilege.

## -M*obj* *fname*|*dir*
Adds or modifies objects from a file or a directory of files — the file-based
counterpart of the interactive `-m<obj>` editors and the exact inverse of the
`-S<obj>` exporters. `-M<obj>` is available for the same configuration objects as
`-S<obj>`: `-Mcal` (calendar), `-Mckpt` (checkpointing environment), `-Mce` (complex
entries), `-Me` (execution host), `-Mhgrp` (host group), `-Mp` (parallel
environment), `-Mprj` (project), `-Mq` (cluster queue), `-Mrole` (role), `-Mrqs`
(resource quota set), `-Mu` (userset/ACL) and `-Muser` (user), plus the singletons
`-Mstree` (share tree) and `-Msconf` (scheduler configuration), and `-Mconf`
(cluster/host configuration).

If the argument is a file, the single object it contains is modified, or added if no
object of that name exists yet — `-M<obj>` and `-A<obj>` are interchangeable
upserts. If the argument is a directory, every (non-hidden) regular file in it is
applied the same way, in the byte order of the file names, and a one-line summary of the number of objects modified/added
and failed is printed. See also `-dry`, `-strict` and the EXIT STATUS section. Files
written by `-S<obj>` re-import unchanged through `-M<obj>`. Requires root/manager
privileges.

A directory of more than 1000 objects is sent to xxqs_name_sxx_qmaster(8) in several
requests of at most 1000 objects each, one after another. xxqs_name_sxx_qmaster(8)
processes each request as one unit under its global lock and serves other requests,
for example job submissions, scheduler orders and execution host reports, between
them. The objects are applied in the byte order of their file names, as they would be
in one request, so the split does not change which objects an object may refer to: an
object finds every object applied before it, in its own request or in an earlier one.
A request whose objects fail does not stop the following requests; every failure is
reported and counted in the summary line and the exit status. `-strict` checks the
files of all requests before any of them is applied, and `-dry` reports the whole
directory. A resource quota set file (`-Arqs`, `-Mrqs`) and the complex list (`-Mc`)
hold a list of objects each and are always sent in one request. Host groups
(`-Ahgrp`, `-Mhgrp`), cluster queues (`-Aq`, `-Mq`) and roles (`-Arole`, `-Mrole`) are
always sent in one request as well, whatever their number: they refer to objects of
their own type - member host groups, subordinate queues, parent roles - and reach
xxqs_name_sxx_qmaster(8) as one set, with no other request between their objects.
A write of them is applied in the order their references need rather than in the
order of the file names: a host group after the host groups of the same write it
names, a role after its parent roles of the same write, a cluster queue after the
new queues it subordinates. Host group names are compared regardless of case, as
everywhere else. A change that is valid as a whole therefore goes in whatever the
names of its files, with one exception: objects referring to each other in a cycle.
They are applied one after the other in the order of their file names, before the
objects depending on them. A host group or role that would close the cycle is
refused, and a new object of the cycle, of any type, is refused when the one it
refers to does not exist yet; new objects referring to each other cannot be added
in one write, not even cluster queues, whose subordinates may form a cycle.
An object referring to one that exists neither in xxqs_name_sxx_qmaster(8) nor in
the write is refused as before. When the refused object is a new one, every object
of the write referring to it is refused as well.
Objects without such a reference keep the order of their file names, and the
messages follow the order in which the objects were applied.

Each request has to be answered within the *gdi_timeout* of xxqs_name_sxx_conf(5),
60 seconds by default. Where spooling is slow, for example classic spooling on a busy
NFS server, a request of 1000 objects can take longer than that, and the client
reports a receive failure although xxqs_name_sxx_qmaster(8) goes on applying the
request. For host groups, cluster queues and roles the one request holds the whole
directory, however many objects it has. Raise *gdi_timeout*, or set *gdi_retries*, in the *qmaster_params* of the
global configuration in that case; *cl_ping* shows what the client is waiting for.

Each object's file must comply to the format of its configuration man page:

| Option | Object | File format |
|--------|--------|-------------|
| `-Mcal`   | calendar | xxqs_name_sxx_calendar_conf(5) |
| `-Mckpt`  | checkpointing environment | xxqs_name_sxx_checkpoint(5) |
| `-Mce`    | complex entries | xxqs_name_sxx_complex(5) |
| `-Me`     | execution host | xxqs_name_sxx_host_conf(5) |
| `-Mhgrp`  | host group | xxqs_name_sxx_hostgroup(5) |
| `-Mp`     | parallel environment | xxqs_name_sxx_pe(5) |
| `-Mprj`   | project | xxqs_name_sxx_project(5) |
| `-Mq`     | cluster queue | xxqs_name_sxx_queue_conf(5) |
| `-Mrole`  | role | xxqs_name_sxx_role(5) |
| `-Mrqs`   | resource quota set | xxqs_name_sxx_resource_quota(5) |
| `-Mu`     | userset (ACL) | xxqs_name_sxx_access_list(5) |
| `-Muser`  | user | xxqs_name_sxx_user(5) |
| `-Mstree` | share tree | xxqs_name_sxx_share_tree(5) |
| `-Msconf` | scheduler configuration | xxqs_name_sxx_sched_conf(5) |
| `-Mconf`  | cluster/host configuration | xxqs_name_sxx_conf(5) |

Object-specific notes:

- `-Me` resolves each host name before the host is applied.
- `-Mconf` keys each configuration on the host name taken from the file *basename*
  (not a field in the file); `-Mconf global` modifies the global configuration. It
  also accepts a comma-separated *fname_list*.
- `-Mrqs` modifies each rule set in the file, adding it if absent, and leaves every
  other rule set unchanged. Its optional trailing *rqs_list* argument is
  **deprecated** and may be removed in a future release: place only the rule sets to
  apply in the file instead. The argument does not apply when the argument is a
  directory.
- `-Mstree` and `-Msconf` are singletons — they take a single *fname*, not a
  directory; `-Mstree` creates the share tree if none exists.
- `-Mhgrp` and `-Mq` accept and refuse the same things as `-mhgrp` and `-mq`: the
  member list of a queue host group is written through either of them, and no member
  list and no *hostlist* may reference a queue host group.

## -mstnode *node_path*=*shares*,...
Modifies the specified share tree node(s) in the share tree (see xxqs_name_sxx_share_tree(5)). The *node_path* is a
hierarchical path (*\[/\]node_name\[\[/.\]node_name...\])* specifying the location of an existing node in the share
tree. A *node_name* after `/` names a direct child of the node before it, a *node_name* after `.` a node at any
depth below it, and `*` matches any node name; see *NODE PATHS* in xxqs_name_sxx_share_tree(5). The node is set to
the number of specified *shares*. Requires root/manager privileges.

## -purge *queue* *attr_nm*,... *obj_spec*  

Delete the values of the attributes defined in *attr_nm* from the object defined in *obj_spec*. *Obj_spec* can 
be a **queue_instance** or **queue_domain**. The names of the attributes are described in xxqs_name_sxx_queue_conf(1).  
This operation only works on a single queue instance or domain. It cannot be used on a cluster queue. 

In the case where the *obj_spec* is **queue@@hostgroup**, the attribute values defined in *attr_nm* which are set 
for the indicated host group are deleted, but not those which are set for the hosts contained by that host group. 

If the *attr_nm* is *'\*'*, all attribute values set for the given queue instance or domain are deleted.  

The main difference between `-dattr` and `-purge` is that `-dattr` removes a value from a single list attribute, 
whereas `-purge` removes one or more overriding attribute settings from a cluster queue configuration. With
`-purge`, the entire attribute is deleted for the given queue instance or queue domain.

## -rattr *obj_spec* *attr_name* *val* *obj_instance*,...
Replaces the value of the attribute *attr_name* of each object named in *obj_instance* by *val* as a whole; `NONE`
empties a list attribute. See ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -Rattr *obj_spec* *fname* *obj_instance*,...
Replaces the attributes given in the file *fname*, as `-rattr` does for one attribute; see ATTRIBUTE SWITCHES below for the objects, the value format and the exceptions. Requires root/manager privileges.

## -rsstnode *node_path*,...  
Recursively shows the name and shares of the specified share tree node(s) and the names and shares of its child
nodes (see xxqs_name_sxx_share_tree(5)). The *node_path* is a hierarchical path
(\[/\]node_name\[\[/.\]node_name...\]) specifying the location of a node in the share tree. A *node_name* after `/`
names a direct child of the node before it, a *node_name* after `.` a node at any depth below it, and `*` matches
any node name; see *NODE PATHS* in xxqs_name_sxx_share_tree(5).

## -sc
Display the complex configuration.

## -sce *ce_name*
Show the definition of the complex entry specified by *ce_name*.

## -scel
Show a list of all currently defined complex entry names. To get the full complex configuration use `-sc'`

## -scal *calendar_name*
Display the configuration of the specified calendar.

## -scall 
Show a list of all calendars currently defined.

## -scat *cat_id*
Display characteristics of the given category ID *cat_id*. IDs of existing categories can be obtained from the output of `-scatl`.

## -scatl
Show a list of all categories currently defined. (see xxqs_name_sxx_category(5))

## -sckpt *ckpt_name*
Display the configuration of the specified checkpointing environment.

## -sckptl
Show a list of names of all checkpointing environments currently configured.

## -sconf \[*host*,...\ | **global**\] 
If the optional comma separated host list argument is omitted or the special string **global** is given, the global 
configuration is displayed. The configuration in effect on a certain host is the merger of the global
configuration and the host specific local configuration. The format of the configuration is described in 
xxqs_name_sxx_conf(5).

## -sconfl
Display a list of hosts for which configurations are available. The special host name **global** refers to the 
global configuration.

## -sds 
Displays detached settings in the cluster configuration: settings the xxQS_NAMExx qmaster accepts but that can never
take effect. Currently these are cluster queue attributes overridden for a host that is not in the queue's host list,
and attributes overridden for a host group of which not every host is in the queue's host list. If any such
setting exists, `qconf` exits non-zero, in both output formats.

With `-fmt json` the report is a JSON document with the array `detached_settings`, one object per finding, described
by the schema `ocs-qconf-detached_settings-list.schema.json` in
`$xxQS_NAME_Sxx_ROOT/util/resources/json-schemas/v9.2`. Every finding has the members `object_type` (e.g. `cqueue`),
`object`, `attribute` and `finding`; the value of `finding` decides which further members it has:
`host_not_in_hostlist` names the `host`, `hostgroup_not_covered` names the `hostgroup` and lists the hosts of the
group missing from the queue's host list as `uncovered_hosts`. Later versions may add finding types; a consumer
skips findings whose `finding` value it does not know. An empty report has an empty `detached_settings` array.

## -se *hostname*
Displays the definition of the specified execution host.

## -secl
Displays the xxQS_NAMExx event client list.

## -sel  
Displays the xxQS_NAMExx execution host list.

## -sep
**Note:** Deprecated, may be removed in future release.

Displays a list of virtual processors. This value is taken from the underlying OS and it depends on underlying 
hardware and operating system whether this value represents sockets, cores or supported threads.

If this option is used in combination with `-cb` parameter then two additional columns will be shown in the output 
for the number of sockets and number of cores. Currently, xxQS_NAMExx will enlist these values only if the
corresponding operating system of execution host is Linux under kernel >= 2.6.16, or Solaris 10. Other operating 
systems or versions might be supported with the future update releases. In case these values won't be retrieved, 
'-' will be displayed.

Host names longer than 24 characters are cut, see *SGE_LONG_HOSTNAMES* in ENVIRONMENTAL VARIABLES.

With `-fmt json` the list is written as a JSON document described by `ocs-qconf-processors-list.schema.json`: an
array `processors` with one object per execution host, holding `hostname`, `processors`, `arch`, `sockets` and
`cores`. The document has no SUM row, and its shape does not depend on `-cb`: `sockets` and `cores` are always
present and are `null` where the plain table shows '-', as is `arch` for a host that has not reported it. Host
names are never cut. A cluster without execution hosts yields an empty array, and `qconf` exits non-zero as it does
in the plain form.

## -sh
Displays the xxQS_NAMExx administrative host list, i.e. the **direct** members of the *@admin_hosts* host
group (see xxqs_name_sxx_hostgroup(5)), sorted by name. If the group contains references to other host
groups, those appear as *@group* entries; use `-shgrp_resolved` *@admin_hosts* for the resolved host set,
or `-shgrp_tree` *@admin_hosts* for the nesting structure. An empty list is reported on stderr and exits
non-zero.

If the group contains matchers, those are printed **after** the host names and group references,
each block sorted in itself:

    $ qconf -sh
    host-0000.lab.hpc-gridware.com
    host-0002.lab.hpc-gridware.com
    ts.lab.hpc-gridware.com
    host:mgmt*

**The output is therefore no longer necessarily a list of host names.** A script that passes it to
something expecting hosts has to remove the matchers -- and because they come last, cutting at the
end is enough:

    $ qconf -sh | grep -v '^host:'

This affects only an installation that has configured a matcher; for every other cluster the
output is unchanged, character for character.

## -shgrp *group*
Displays the host group entries for the group specified in *group*.

## -shgrpl 
Displays a name list of all currently defined host groups which have a valid host group configuration.

## -shgrp_tree *group*
Shows a tree like structure of a host group. A matcher appears as a leaf, marked as such: it
references nothing that could be expanded.

    $ qconf -shgrp_tree @gpu_nodes
    @gpu_nodes
       host-0002.lab.hpc-gridware.com
       host:gpu* (matcher)

## -shgrp_resolved *group* 
Shows a list of all hosts which are part of the definition of host group. If the host group definition contains 
sub host groups than also these groups are resolved and the hostnames are printed.

If the group carries matchers -- directly or through a group it references -- an additional line
identifies them:

    $ qconf -shgrp_resolved @gpu_nodes
    host-0002.lab.hpc-gridware.com
    matchers: host:gpu*

The resolved list says which of the hosts xxQS_NAMExx *knows about* are members. It cannot say
which hosts would be admitted, because no operation returns the names matching a pattern, so the
matchers are shown beside it and the list is never left standing on its own as "the membership".
For a group whose hosts are not configured anywhere the resolved list is legitimately empty while
the matcher line is not. Without matchers the output is unchanged.

## -shgrp_why *group* *host*
Shows by which route *host* is a member of *group*: as an entry of the group itself, through a
host group it references, or through a matcher (see xxqs_name_sxx_hostgroup(5)). If the host is
not a member, that is reported. The exit value is zero for a member and non-zero otherwise, so
the command can be used in a control flow without parsing its output.

The **definition** is examined, never the resolved host list. A host admitted through a matcher
does not appear in the resolved list at all, and one that does appear gives no hint of what put
it there. Where more than one route applies, the first is reported, in the order entry --
referenced group -- matcher: a host somebody entered by name is reported as entered.

## -srqs \[*rqs_name_list*\]  
Show the definition of the resource quota sets (RQS) specified by the argument list.

## -srqsl
Show a list of all currently defined resource quota (RQS) sets.

## -sm 
Displays the managers list.

## -so
Displays the operator list.

## -sobjl *obj_spec* *attr_name* *val*  
Shows a list of all configuration objects for which *val* matches at least one configuration value of the attributes 
whose name matches with *attr_name*.

*obj_spec* can be **queue** or **queue_domain** or **queue_instance** or **exechost**. **Note** When **queue_domain** 
or **queue_instance** is specified as *obj_spec* matching is only done with the attribute overriding concerning 
the host group or the execution host. In this case queue domain names resp. queue instances are returned.

*attr_name* can be any of the configuration file keywords enlisted in xxqs_name_sxx_queue_conf(5) or 
xxqs_name_sxx_host_conf(5). Also wildcards can be used to match multiple attributes.

*val* can be an arbitrary string or a wildcard expression.

## -sp *pe_name*
Show the definition of the parallel environment (PE) specified by *pe_name*.

## -spl 
Show a list of all currently defined parallel environment (PE) objects.

## -sprj *project*
Shows the definition of the specified project (see xxqs_name_sxx_project(5)).

## -sprjl
Shows the list of all currently defined projects.

## -srole *role_name*
Show the definition of the role specified by *role_name*. Refer to xxqs_name_sxx_role(5) for details
on the role configuration format.

## -srolel
Show a list of all currently defined roles.

## -sq *wc_queue_list*
Displays one or multiple cluster queues or queue instances. A description of *wc_queue_list* can be found in
xxqs_name_sxx_types(1).

## -sql
Shows a list of all currently defined cluster queues.

## -ss
Displays the xxQS_NAMExx submit host list, i.e. the **direct** members of the *@submit_hosts* host group
(see xxqs_name_sxx_hostgroup(5)), sorted by name. If the group contains references to other host groups,
those appear as *@group* entries; use `-shgrp_resolved` *@submit_hosts* for the resolved host set, or
`-shgrp_tree` *@submit_hosts* for the nesting structure. An empty list is reported on stderr and exits
non-zero.

As for `-sh`, matchers are printed after the host names, and the output is then not a plain list
of host names.

## -ssconf  
Displays the current scheduler configuration in the format explained in xxqs_name_sxx_sched_conf(5).

## -sstnode *node_path*,...
Shows the name and shares of the specified share tree node(s) (see xxqs_name_sxx_share_tree(5)). The *node_path* is
a hierarchical path (**\[/\]node_name\[\[/.\]node_name...\])** specifying the location of a node in the share tree.
A *node_name* after `/` names a direct child of the node before it, a *node_name* after `.` a node at any depth
below it, and `*` matches any node name; see *NODE PATHS* in xxqs_name_sxx_share_tree(5).

## -sstree
Shows the definition of the share tree (see xxqs_name_sxx_share_tree(5)).

## -sst
Shows the definition of the share tree in a tree view (see xxqs_name_sxx_share_tree(5)).

## -sss
Currently displays the host on which the xxQS_NAMExx scheduler is active or an error message if no scheduler 
is running.

## -su *acl_name*
Displays a xxQS_NAMExx access control list (ACL).

## -sul  
Displays a list of names of all currently defined xxQS_NAMExx access control lists (ACL).

## -suser user,...
Shows the definition of the specified user(s) (see xxqs_name_sxx_user(5)).

## -suserl 
Shows the list of all currently defined users.

## -tsm  
The xxQS_NAMExx scheduler is forced by this option to print trace messages of its next scheduling run to the file
*\<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/common/schedd_runlog*. The messages indicate the reasons for jobs and queues not 
being selected in that run. Requires root/manager privileges.

**Note** The reasons for job requirements being invalid with respect to resource availability of queues are 
displayed using the format as described for the `qstat` *-F* option (see description of
**Full Format** in section **OUTPUT FORMATS** of the qstat(1) manual page.

## -y
Modifier for the bulk operations; answers their questions with yes. It suppresses the interactive confirmation
prompt that a directory based delete (`-Dcal *dir*` and the equivalents for other objects) otherwise shows before
removing multiple objects, and it lets an export (`-S<obj>`) overwrite existing files. Without `-y` a directory
based delete that is not confirmed or gets no answer, for example in a script without input, deletes nothing and
`qconf` exits non-zero. This modifier may appear anywhere on the command line.

# ATTRIBUTE SWITCHES

The switches `-aattr`, `-mattr`, `-dattr` and `-rattr` change one attribute of one or more objects without
opening an editor; `-Aattr`, `-Mattr`, `-Dattr` and `-Rattr` do the same for the attributes given in a file. All
of them require root/manager privileges.

```
qconf -aattr|-mattr|-dattr|-rattr obj_spec attr_name val obj_instance,...
qconf -Aattr|-Mattr|-Dattr|-Rattr obj_spec fname obj_instance,...
```

## Objects

*obj_spec* names the object type, *obj_instance* the objects to change; several objects are given as a comma
separated list.

| *obj_spec* | Object | *obj_instance* | Attributes, see |
|:--|:--|:--|:--|
| `queue` | cluster queue | cluster queue, queue domain or queue instance | xxqs_name_sxx_queue_conf(5) |
| `exechost` | execution host | host name, or `global` | xxqs_name_sxx_host_conf(5) |
| `hostgroup` | host group | host group name | xxqs_name_sxx_hostgroup(5) |
| `pe` | parallel environment | parallel environment name | xxqs_name_sxx_pe(5) |
| `ckpt` | checkpointing environment | checkpointing environment name | xxqs_name_sxx_checkpoint(5) |
| `resource_quota` | rule of a resource quota set | *set*/*rule* | xxqs_name_sxx_resource_quota(5) |

Other objects, for example the cluster configuration, cannot be changed this way. The name of an object cannot
be changed. The *load_values* of an execution host and the host groups the system maintains cannot be modified.

## Value

*val* is written as the attribute's value in the object's configuration file, quoted as one argument where it
holds blanks. A list holds *name=value* pairs (e.g., *complex_values*, *load_thresholds*) or names (e.g.,
*user_lists*, *hostlist*); write several entries separated by commas, except for the *hostlist* of a host group,
whose entries are separated by blanks only (see xxqs_name_sxx_hostgroup(5)). `NONE` stands for the empty list.

For a list each switch works entry by entry:

| Switch | Entry the attribute holds | Entry the attribute does not hold |
|:--|:--|:--|
| `-aattr` | left unchanged, reported | added |
| `-mattr` | value replaced | added, reported |
| `-dattr` | removed | reported |
| `-rattr` | the attribute is replaced by *val* as a whole | |

A reported entry does not stop the others; `qconf` prints the report and exits with 0. `-dattr` finds an entry by
its name: a value given with it is not compared, and a name alone is enough (e.g., `mem_used,mem_free`).
`-mattr` refuses `NONE` for a list, use `-rattr NONE` to empty it.

For an attribute that holds a single value (e.g., *slots* or *tmpdir* of a queue, *slots* of a parallel
environment, *enabled* of a resource quota set) `-aattr`, `-mattr` and `-rattr` set the value, and `-dattr` is
refused.

## Queue domains and queue instances

For a cluster queue the change applies to the queue's value, which holds for every host without one of its own.
For a queue domain (*queue*@@*hostgroup*) or a queue instance (*queue*@*host*) it applies to the value for that
host group or host. A queue that has no such value yet gets one with `-aattr`, `-mattr` or `-rattr`, made from
*val* alone, not from the cluster queue's value; `-dattr` changes nothing then. `-purge` removes the value of a
host group or host again.

## Exceptions

- The *when* of a checkpointing environment is a string of flag letters: `-aattr` and `-mattr` add the letters of
  *val*, `-dattr` removes them, `-rattr` replaces the string.
- For `resource_quota`, *obj_instance* names the resource quota set and one of its rules, by number or by name,
  separated by a / (e.g., `max_slots/1`). The attributes are the rule's *limit*, written without the filters and
  the `to` (e.g., `slots=4,h_vmem=1G`), and the set's *description* and *enabled*. The filters of a rule cannot be
  changed this way.
- For a queue, an entry without a value is accepted by `-dattr` only; for an execution host's *complex_values* it
  is refused by every switch except `-dattr`.

## Files

`-Aattr`, `-Mattr`, `-Dattr` and `-Rattr` read the attributes from the file *fname*, one per line, in the file
format of the object, e.g. xxqs_name_sxx_queue_conf(5) for a queue. Each attribute is changed as with the
switch in lower case; a file that names an attribute `-dattr` would refuse is refused as a whole.

# MESSAGES AND QUOTING

## Quoting a matcher

A matcher (see xxqs_name_sxx_hostgroup(5)) contains a '\*'. Written without quotes, the shell
replaces it with file names from the working directory before `qconf` is started, and what
xxQS_NAMExx receives is whatever happened to be in that directory:

    $ qconf -ah  host:mgmt*      <- wrong: the shell expands this
    $ qconf -ah 'host:mgmt*'     <- right

Every example in this manual and in xxqs_name_sxx_hostgroup(5) quotes them, for that reason.

## The three levels of message

Writing a matcher can produce three kinds of message, and they differ in what they do to the
exit value:

| Level | Occasion | Exit value |
|:---|:---|:---|
| NOTE | the stored form differs from what was written, or a duplicate was collapsed | unchanged |
| WARNING | a catch-all, or a matcher entering *@admin_hosts* or *@submit_hosts* | unchanged |
| (error) | the entry is refused and nothing is stored | non-zero |

A note or a warning does **not** make the command fail. The change was carried out; the message
says what was carried out, or what it means. A script that treats any output as failure would
otherwise report an error for a change that succeeded.

All three go to the standard error stream, as every other message of `qconf` does.

# EXIT STATUS
`qconf` exits with status 0 on success and a non-zero status on error. For the file/directory based add, modify and
delete operations the exit status reflects the number of failed objects: when a directory contains files that fail
to be applied (or, with `-strict`, when any file in the batch is invalid), `qconf` reports the failures and exits
non-zero while still having applied the objects that succeeded (unless `-strict` prevented the whole batch).
A directory based delete that is not confirmed and an export that skips an existing file exit non-zero as well, see
`-y`.

Several options on one command line are carried out in the order given, and the first one that fails stops the
command line: `qconf` exits non-zero, and the options after it are not carried out. The options before it stay
applied - nothing is rolled back - so the state afterwards is "everything up to the failed option", and the last
message is the one that explains the exit status. Inside one option the rule above holds: a list of names or a
directory is worked through to the end and each failure is reported, unless `-strict` is given. An option whose
non-zero exit status is an answer rather than an error stops the command line as well, for example `-shgrp_why` for
a host that is not a member or `-sds` for a report that is not empty.

For the show options two cases are errors, so that a script can ask whether something exists instead of parsing the
output. Naming an object that does not exist exits non-zero, and does so for every name given: `-suser`*a*`,`*b*
prints what it finds and still exits non-zero when one of the two is unknown. Listing a type of which nothing is
configured exits non-zero as well, and prints `no `*type*` defined`. Neither depends on `-fmt`: the format decides
what is written to the standard output stream, not whether the read succeeded, so `-s`*obj*`l -fmt json` writes its
envelope with an empty array and still exits non-zero.

# ENVIRONMENTAL VARIABLES

For a complete list of common environment variables used by all xxQS_NAMExx commands, see xxqs_name_sxx_intro(1).

## xxQS_NAME_Sxx_SINGLE_LINE  
If set, indicates that long lines should not be broken up using backslashes. This setting is useful for scripts 
which expect one entry per line.

## SGE_LONG_HOSTNAMES
`qconf -sep` shows host names up to 24 characters and cuts longer ones. A positive number sets the width of the host
name column, the minimum is 10 characters. If set to -1, `qconf -sep` makes the column as wide as the longest host
name. Any other value is ignored.

# FILES

For a complete list of files used by all xxQS_NAMExx commands, see xxqs_name_sxx_intro(1).

# SEE ALSO

xxqs_name_sxx_intro(1), qstat(1), qsub(1), xxqs_name_sxx_checkpoint(5), xxqs_name_sxx_complex(5),
xxqs_name_sxx_conf(5), xxqs_name_sxx_host_conf(5), xxqs_name_sxx_pe(5), xxqs_name_sxx_queue_conf(5), 
xxqs_name_sxx_execd(8), xxqs_name_sxx_qmaster(8), xxqs_name_sxx_resource_quota(5),
xxqs_name_sxx_hostgroup(5), xxqs_name_sxx_types(1)

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
