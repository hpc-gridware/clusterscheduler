---
title: sge_rsmap
section: 5
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

xxqs_name_sxx_rsmap - xxQS_NAMExx resource maps

# DESCRIPTION

A resource map is a complex of type *RSMAP* (see xxqs_name_sxx_complex(5)). It manages a fixed pool
of individually named instances of a resource on one host: GPUs, network interfaces, licence seats,
scratch areas, or anything else the scheduler has to both count and place.

An ordinary consumable answers the question "how much is left". A resource map also answers "which
ones". A job that is granted a resource map is told the identifiers of the instances it may use, and
those identifiers reach the job in its environment, so it can address the devices it was given.

A resource map is always consumable and can be attached only to a host, not to a queue. It appears
in the *complex_values* of a host or of the global host (see xxqs_name_sxx_host_conf(5)).

# DEFINING THE COMPLEX

A resource map is defined like any other complex, with `qconf -mc` or `qconf -ace`:

    name    shortcut  type    relop  requestable  consumable  default  urgency
    gpu     gpu       RSMAP   <=     YES          HOST        0        0

Three of those columns are constrained:

*type*
: *RSMAP*.

*relop*
: `<=`. A resource map is consumable, and a consumable must be `<=` or `EXCL`; `EXCL` is reserved
  for booleans.

*consumable*
: *YES*, *JOB* or *HOST*, never *NO*. Which of the three to choose is described under "How often the
  amount is taken".

Defining the complex only creates the attribute. The instances are configured per host.

# CONFIGURING A RESOURCE MAP ON A HOST

The value in a host's *complex_values* (see xxqs_name_sxx_host_conf(5)) has the form

    <name>=<amount>(<id-spec> <id-spec> ...)

where each *id-spec* is a bare identifier (`gpu0`), an integer range (`1-3`, expanded to individual
ids when it is read), or an identifier followed by a characteristics block. An identifier or a range
may be followed by the keyword *shared*, see Sharing an identifier below. The *amount* must equal
the number of instances the list contains. A list holds at most 1048576 instances, the upper bound of
*MAX_RSMAP_IDS* (see xxqs_name_sxx_conf(5)); a larger *amount* is rejected.

    qconf -mattr exechost complex_values "gpu=2(gpu0 gpu1)" node01

An identifier may contain any character except whitespace, `,`, `=`, `(`, `)`, `[` and `]`. There is
no quoting mechanism.

## The short form

The id list may be left out:

    gpu=4

The instances are then named `0` to *amount*-1, so this is equivalent to `gpu=4(0-3)`, and it is
stored and displayed in that longer form. Instances created this way carry no characteristics. An
amount of `0` means the host provides no instance at all.

How many ids may be created this way is limited by *MAX_RSMAP_IDS* in *qmaster_params* (default 512,
see xxqs_name_sxx_conf(5)). A larger amount is rejected and has to be written as an explicit id
list. Setting *MAX_RSMAP_IDS* to `0` rejects the short form altogether.

## Repeated identifiers

An identifier may appear more than once, to model N-way sharing of one physical resource:

    gpu=8(0 0 0 0 1 1 1 1)

This host has two physical GPUs, each usable by four jobs at once. The scheduler sees eight
instances, so eight single-instance jobs can run, but only two identifiers are ever handed out.

If any occurrence of a repeated identifier carries characteristics, every occurrence must carry the
same set; the comparison ignores their order. A bare occurrence and an annotated occurrence of the
same identifier are rejected. Repeating an identical annotation is accepted and deduplicated.

## Sharing an identifier

The keyword *shared*=*N* in the brackets after an identifier says that *N* jobs or tasks can share
it. It is the short form of repeating the identifier *N* times:

    gpu=8(0[shared=4] 1[shared=4])
    gpu=8(0-1[shared=4])
    gpu=8(0[devices=/dev/nvidia0:rw,shared=4] 1[devices=/dev/nvidia1:rw,shared=4])

The first two define the same instances as `gpu=8(0 0 0 0 1 1 1 1)`, the third adds the
characteristics. The *amount* counts the shared instances: 8 identifiers with *shared*=4 need an
amount of 32. *N* is a number greater than 0, *shared*=1 is the default.

*shared* is not a characteristic. Unlike a characteristic it may be given on a range, and every
identifier of the range can then be shared *N* times. A range carrying characteristics besides
*shared* is still rejected. An identifier given with *shared* must appear only once in the list;
repeating it, with or without *shared*, is rejected.

Both forms are accepted when a value is read. qconf(1) displays an identifier held more than once
in the short form, with *shared* after the characteristics, and joins consecutive numbers with the
same count into a range: `gpu=8(0 0 0 0 1 1 1 1)` is displayed as `gpu=8(0-1[shared=4])`. Classic
spooling keeps writing the repeated identifiers.

*shared* is available in Gridware Cluster Scheduler only. Open Cluster Scheduler keeps the repeated
identifiers.

# CHARACTERISTICS

A characteristic attaches typed metadata to one instance: the device files of a GPU, its on-board
memory, its affinity to a set of cores, the bandwidth of an interface. It is written in a bracketed
list after the identifier:

    <id>[<char-name>=<char-value>,<char-name>=<char-value>,...]

    gpu=2(gpu0[devices=/dev/nvidia0:rw,memory=80G] gpu1[devices=/dev/nvidia1:rw,memory=40G])

Each *char-name* must itself be a complex, defined before it is used. The referenced complex
supplies the type, so `memory=80G` is read as *MEMORY* and `bandwidth=100000` as *INT*. A complex of
type *RSMAP* cannot be used as a characteristic, and a definition naming one is rejected. The
parameter names of a resource map request, `id`, `same`, `scope`, `distinct` and `bind`, cannot be
used as a *char-name* either, see REQUESTING A RESOURCE MAP below, nor can the keyword `shared`. A
*char-value* may contain any byte except `,`, `]`, whitespace, `=`, `(` and `)`; there is no quoting
or escape mechanism.

A characteristic describes an instance and is never booked, even where its complex is a
consumable: `memory=80G` on an instance does not make 80G of *memory* available on the host, and a
job granted the instance does not consume it.

Characteristics cannot be attached to a range which covers more than one identifier, because the
block would have to belong to every instance the range expands to; those identifiers have to be
listed one by one. A single identifier may be a name or a number, so `0[devices=/dev/nvidia0]` is
as good as `gpu0[devices=/dev/nvidia0]` - which matters because the short form `gpu=4` creates the
identifiers `0` to `3`.

Whitespace inside the brackets is ignored, so a long definition can be continued with `\`:

    complex_values gpu=2(gpu0[devices=/dev/nvidia0:rw,memory=80G,\
                              affinity_mask=SCCCCCCCCScccccccc] \
                         gpu1[devices=/dev/nvidia1:rw,memory=40G,\
                              affinity_mask=SccccccccSCCCCCCCC])

Most characteristics are metadata that only a prolog or the job itself interprets. One is read by
xxQS_NAMExx: *devices*, described under DEVICE ISOLATION. A request can be matched against any of
them, as described under REQUESTING A RESOURCE MAP.

Characteristics are available in Gridware Cluster Scheduler only.

# REQUESTING A RESOURCE MAP

A request names the resource map and an amount:

    qsub -l gpu=2 ...

The job is granted two instances and the scheduler chooses which.

## How often the amount is taken

The *consumable* setting of the complex decides how often the requested amount is granted:

*consumable YES*
: Per slot. A parallel job with eight slots requesting `-l gpu=1` is granted eight instances.

*consumable JOB*
: Once for the whole job, on the master host.

*consumable HOST*
: Once per host the job runs on.

A shared-GPU host of the shape shown above is normally *HOST* or *JOB*, so that a multithreaded job
can ask for the instances of one card in a single request.

## Inside an advance reservation

An advance reservation holds particular instances, not only a count, and xxqs_name_sxx_qrstat(1)
reports which. A job running inside a reservation is granted from that set, and a job running
outside one is not granted an instance a reservation holds for the time it runs. A job whose
request cannot be met from the reserved instances is refused when it is submitted.

## Parameters in a request

A request may carry a list of parameters in brackets after the amount:

    qsub -l 'gpu=4[same=id]' ...

Quote the request. A shell would otherwise read the brackets as a file name pattern.

The parameters are separated by commas and combine: an instance has to satisfy all of them. The
names `id`, `same`, `scope`, `distinct` and `bind` are keywords. `shared` is a keyword as well; it
belongs to the configuration of a resource map on a host and is refused in a request. Any other name
is read as a complex and matched against the characteristic of that name, as described further
below. A complex
may carry one of the keywords as its name, but it is then an ordinary resource which cannot be used
as a characteristic.

A request carrying a parameter list is available in Gridware Cluster Scheduler only. An Open
Cluster Scheduler refuses such a request when the job is submitted, rather than accepting it and
granting whichever instances happen to be free.

## Choosing the instances by identifier

*id=* takes an expression over the identifiers of the map, and the job is granted only instances
whose identifier satisfies it. The expression is the one described under *expression* in
xxqs_name_sxx_types(1): shell wildcards, combined with `!` for not, `&` for and and `|` for or,
and grouped with brackets.

    qsub -l 'gpu=1[id=gpu0]' ...

Exactly that instance.

    qsub -l 'gpu=1[id=gpu1*]' ...

Any instance whose identifier begins with `gpu1`. Where the identifiers say which card a share
belongs to, this is how a job asks for a share of a particular card.

    qsub -l 'gpu=1[id=!gpu0]' ...
    qsub -l 'gpu=2[id=(gpu1*|gpu2*)&!*b]' ...

Anything but `gpu0`, and then the `a` shares of two cards.

More instances may match than the job asked for, and the scheduler chooses among those that do.
Where none match on a host the job cannot run there, and where none match anywhere it waits.

An expression which does not parse is refused when the job is submitted.

## Requiring that the granted instances agree

*same=* names what the instances granted for this request must have in common. It takes either
`id`, meaning the identifier itself, or the name of a characteristic.

    qsub -l 'gpu=4[same=id]' ...

Four shares of one identifier. On a shared-GPU host of the shape shown above this is how a job
asks for a whole card rather than shares of two.

    qsub -l 'gpu=2[same=numa_node]' ...

Two instances whose `numa_node` characteristic has the same value. Several identifiers may carry
the same value, so the instances granted here can come from different identifiers as long as they
agree - which is the difference from *same=id*, where every instance is a share of one identifier.

An instance which does not carry the named characteristic cannot take part; there is nothing for
it to agree with. If no instance of a map carries it, the request cannot be met on that host.

The name after *same=* must be `id` or a configured complex, and anything else is refused when the
job is submitted. Whether any instance carries it is not decided then: which instances a job will
be offered is not known until it is scheduled, so a name which is configured but carried by
nothing leaves the job waiting rather than being refused.

The *consumable* setting decides what the constraint costs. For *consumable YES* the amount is
taken per slot, so the constraint limits how many slots a host can offer - a group of four
instances serves four slots of `-l 'gpu=1[same=id]'`, whatever the queue would otherwise allow.
For *consumable JOB* and *consumable HOST* the amount is taken once, so a group either serves the
request or the host cannot run the job.

A request carrying *same=* takes part in resource reservation like any other. A job submitted with
`-R y` is given a reserved start time at which one group is actually free, not merely one at which
the amount is free across several groups, so a job waiting for a whole card is not passed over
indefinitely by jobs asking for single shares.

## How far the agreement reaches

*scope=* says over which instances a *same=* constraint holds. It takes `host` or `job`, and
`host` is what a request that leaves it out gets.

    qsub -pe mpi 2 -l 'gpu=1[same=id,scope=host]' ...

Each host the job runs on grants instances which agree among themselves, and two hosts need not
grant the same. This is what *same=* has always meant: an identifier belongs to the host it is
configured on, and instances on different hosts have nothing to agree about.

    qsub -pe mpi 2 -l 'gpu=1[same=id,scope=job]' ...

Every instance the job is granted, on every host it runs on, belongs to one group. Because the
identifiers are per host, this is only useful where they are named consistently across the
cluster - the job asks for the group of that name everywhere, and a host which does not have it
cannot run the job. Where no group is available on enough hosts the job waits.

The group is chosen once for the whole job, over the hosts it could run on, and every host is then
held to it. A host which would have chosen a different group on its own is offered only what the
chosen one can serve there.

A job which is not parallel runs on one host, so *scope=job* on it says what *scope=host* already
says and is read the same way.

*scope=* only widens a *same=* constraint, so a request which carries no *same=* is refused. A job
which names one map in the master scope and in the slave scope has to give the same *scope=* in
both - the two scopes take their instances from the same maps, and one group for the whole job is
either asked for or it is not.

## Matching against the characteristics of an instance

A parameter whose name is not one of the reserved words names a complex, and the request is
matched against the characteristic of that name on the instance.

    qsub -l 'gpu=1[memory=40G]' ...

The comparison uses the relation operator of that complex, in the same direction as an ordinary
resource request: the requested value on the left of the operator, the configured one on the
right. No operator is written in the request.

A *memory* complex defined `<=` therefore makes the request above mean at least 40G, and a
*sharing* complex defined `>=`, holding the number of jobs a card is shared by, makes
`[sharing=2]` mean a card shared by no more than two jobs. How the complex is defined is what
decides how a request for it reads.

Whether a value may be a pattern follows from the type of the complex: *RESTRING* is matched as
an expression, *CSTRING* without regard to case, *STRING* exactly, *HOST* by the host name rules,
and the numeric types by value. This differs from an ordinary resource request, where a *STRING*
value which contains wildcards is matched as a pattern.

An instance which does not carry the characteristic never matches, there being nothing to
compare it against.

The complex must be defined, must be requestable, and must be neither a consumable nor a
resource map; a request naming one which is not is refused when the job is submitted. Matching a
characteristic this way does not satisfy a *FORCED* complex: a forced request is checked against
the complex_values of the host and the queue and against the requests of the job, and a bracket
parameter is neither of those.

# WHAT A JOB SEES

The identifiers granted on a host are exported to the job as

    SGE_HGR_<name>

with *name* the name of the resource map. The identifiers are separated by a single space, and an
identifier appears once for every instance granted of it. A job granted two different instances of
`gpu` sees

    SGE_HGR_gpu="gpu0 gpu1"

while a job granted four shares of one card on the host shown above sees

    SGE_HGR_gpu="0 0 0 0"

A prolog or a wrapper script normally turns this into whatever the application expects, for example
the device list of a GPU runtime, and has to allow for the repetition.

A parallel job running on several hosts sees on each host the identifiers granted on that host,
together with those of resource maps configured on the global host, which belong to the job as a
whole. The variables are set by the execution daemon alone: an `SGE_HGR_` variable the job brings
along, from `qsub -v` or passed on from another host, is removed before the job starts.

# DEVICE ISOLATION

Where an instance carries a *devices* characteristic and the execution host runs jobs under systemd,
a job is given access to the device files of the instances it was granted on that host, and denied
the rest.

The value is a list of device paths separated by `;`, each with an optional access mode:

    <path>[:<mode>];<path>[:<mode>];...

*mode* is `r`, `w` or `rw`. A path written without a mode is granted read access.

Each path has to be one systemd accepts: a device node or a pattern below `/dev`, such as
`/dev/nvidia0` or `/dev/nvidia*`, or a device class specifier beginning with `char-` or `block-`,
such as `char-pts`. A value of any other shape is refused when the host is configured. Whether the
node exists is not checked and does not matter to systemd: a path which is not there simply allows
nothing, so a job which needs that device fails when it reaches it.

    qconf -mattr exechost complex_values \
      'gpu=2(gpu0[devices=/dev/nvidia0:rw;/dev/nvidiactl:r] \
             gpu1[devices=/dev/nvidia1:rw;/dev/nvidiactl:r])' node01

A job granted `gpu0` may read and write `/dev/nvidia0` and read `/dev/nvidiactl`, and cannot reach
`/dev/nvidia1` at all. Where one path appears on more than one granted instance, the widest of the
modes applies.

As soon as any device is allowed for a job, the device policy is closed: the job reaches the devices
listed for the instances it was granted, and in addition `/dev/null`, `/dev/zero`, `/dev/full`,
`/dev/random` and `/dev/urandom`. A job that does not request the resource map is not restricted by
it.

`xxqs_name_sxx_qstat -j` shows the devices of a running job in the line *granted_devices*, one line
per array task. For each host of the task it lists the devices of the instances granted there,
sorted by path and each with its access mode, the mode a path written without one included:

    granted_devices           1:   node01=(/dev/nvidia0:rw /dev/nvidiactl:r),node02=(/dev/nvidia1:r)

A host whose granted instances name no devices is left out, and a task without devices has no such
line. The line shows the devices the configuration grants, whether or not the host runs jobs under
systemd.

When the job has finished, its accounting record keeps these devices in the attribute
*granted_devices*, see xxqs_name_sxx_accounting(5); `xxqs_name_sxx_qacct -j` shows them in the
same format as `xxqs_name_sxx_qstat -j`.

# LIMITATIONS

A resource map cannot be attached to a queue.

An identifier is meaningful only on the host it is configured on. Two hosts using the same
identifier are related only by convention.

*scope=job* is meaningful only where the identifiers of a map are named consistently across the
hosts of the cluster. Nothing enforces that, and on hosts which name them differently such a
request simply cannot be met.

The parameter name `distinct` is reserved for a constraint which is not implemented, and a request
using it is refused.

# SEE ALSO

xxqs_name_sxx_intro(1), xxqs_name_sxx_qsub(1), xxqs_name_sxx_qconf(1), xxqs_name_sxx_qrstat(1),
xxqs_name_sxx_complex(5), xxqs_name_sxx_host_conf(5), xxqs_name_sxx_conf(5)

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
