---
title: sge_accounting
section: 5
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

xxqs_name_sxx_accounting - xxQS_NAMExx accounting file format

# DESCRIPTION

An accounting record is written to the xxQS_NAMExx accounting file for each job having finished. The accounting 
file is processed by qacct(1) to derive accounting statistics.

Two different file formats are supported: One-line JSON format (JSONL) and colon-separated format (deprecated).
The default format is JSONL.
See [FORMAT](#FORMAT) below for details.

Accounting records can contain the following items of information:

## *account*

An account string as specified by the `qsub` or `qalter` `-A` option.

## *arid*

Advance reservation identifier. If the job used resources of an advance reservation, then this field contains a
positive integer identifier; otherwise the value is 0.

## *ar_submission_time*
The time when the advance reservation was submitted (GMT unix time stamp, JSONL: in microseconds,
0 if the job was not running in an advance reservation).

## *category*

A string specifying the job category.

## *cpu*

The cpu time usage in seconds.

## *department*

The department which was assigned to the job.

## *deleted_by*

Information about who deleted (or terminated) the current run of the job, in the form
`<user>@<host>`.

When the job was deleted with the `qdel` command it contains the user and the host of the
`qdel` request. When the job was killed because it exceeded a resource limit (e.g. `h_rt`) it
contains `execd@<host>` if the limit was enforced by the execution daemon, or `qmaster@<host>`
if it was enforced by the qmaster. The execution daemon records it for every task of a parallel
job it kills on its host. When the memory cgroup OOM killer ended the job on a host
which runs its jobs under systemd control, it contains `oom-killer@<host>`, also if the execution
daemon killed the job for exceeding a limit as well. This needs cgroup v2 and systemd 252 or
newer, see *h_rss* in xxqs_name_sxx_queue_conf(5). When the qmaster deletes a parallel job because
one of its tasks was ended this way, the records of the other tasks of the job contain the same
value. Whoever deleted the job is recorded in every task of a parallel job, except for a task
that the execution daemon or the OOM killer ended itself: its record shows that cause instead.
When the run was terminated because qmaster rescheduled
the job (for example after a `reschedule_unknown` timeout fired on the execution host) it
contains `qmaster@<master-host>`. When a run was rescheduled via `qmod -rj`/`qmod -rq` it
contains the user and host that issued the `qmod` request.

The attribute is absent if the job was not deleted or rescheduled.

(JSONL only)

## *end_time*

End time (GMT unix time stamp, JSONL: in microseconds).

## *exit_status*

Exit status of the job script (or xxQS_NAMExx specific status in case of certain error conditions). The exit status
is determined by following the normal shell conventions. If the command terminates normally, the value of the command
is its exit status. However, in the case that the command exits abnormally, a value of 0200 (octal), 128 (decimal) is
added to the value of the command to make up the exit status.

For example, if a job dies through signal 9 (SIGKILL) then the exit status becomes 128 + 9 = 137.

## *failed*

The error code of the job, or of the task of a parallel job, which the record describes. It is `0` if the job ran
and ended by itself. The list of codes and their meaning is in xxqs_name_sxx_diagnostics(1). qacct(1) shows the code
followed by a short description.

Most codes indicate the problem which occurred in case a job could not be started on the execution host (e.g.,
because the owner of the job did not have a valid account on that machine). If xxQS_NAMExx tries to start a job
multiple times, this may lead to multiple entries in the accounting file corresponding to the same job ID.

Code `100` means that the job was started, but was ended by a signal, e.g. because it was deleted with `qdel` or
because it exceeded a resource limit like `h_rt`. *deleted_by* shows who ended it.

A parallel job whose job script ends by itself after one of its tasks was killed, e.g. because the task exceeded
`h_rt` on its host, has `0` in the record of the job and the exit status of the job script in *exit_status*. Its
*deleted_by* names who killed the task.

## *granted_devices*

The devices of the RSMAP ids granted to the job, the devices the execution daemon allowed the job
to access (see *devices* in xxqs_name_sxx_rsmap(5)). For each host the
devices of the ids granted there, each device with the widest access mode it was granted with
(`r`, `w` or `rw`, `r` for a device configured without a mode), sorted by path.

The record of a job or of a task of a parallel job contains the devices on its host. The record
of a parallel job whose parallel environment has *accounting_summary* set to `TRUE` contains the
devices on every host of the job.

Only in the JSONL format; it is left out when the job had no devices on the hosts of the record:

```
"granted_devices":[{"hostname":"node01","devices":[{"path":"/dev/nvidia0","access":"rw"},
                                                   {"path":"/dev/nvidiactl","access":"r"}]}]
```

## *granted_pe*

The parallel environment which was selected for that job.

## *group*

The effective group id of the job owner when executing the job.

## *hostname*

Name of the execution host.

## *io*

The amount of data transferred in input/output operations.

## *ioops*

The number of input/output operations.

## *iow*

The io wait time in seconds.

## *job_name*

Job name.

## *job_number*

Job identifier - job number.

## maxpss

The maximum pss (proportional set size) in bytes.
Available only on Linux when `execd_params ENABLE_MEM_DETAILS=TRUE`.

## *maxrss*

The maximum rss (resident set size) in bytes.

(JSONL only)

## *maxvmem*

The maximum vmem size in bytes.

## *mem*

The integral memory usage in Gbytes cpu seconds.

## *owner*

Owner of the xxQS_NAMExx job.

## *pe_taskid*

If this identifier is set the task was part of a tightly integrated parallel job and was passed to xxQS_NAMExx via the
`qrsh -inherit` interface.

## *priority*

Priority value assigned to the job corresponding to the *priority* parameter in the queue configuration
(see xxqs_name_sxx_queue_conf(5)).

## *project*

The project which was assigned to the job.

## *qname*

Name of the cluster queue in which the job has run.

## *ru_wallclock*

Difference between *end_time* and *start_time* (see above).

The remainder of the accounting entries follow the contents of the standard UNIX rusage structure as described in
getrusage(2). Depending on the operating system where the job was executed, some fields may be 0. The following
entries are provided:

    ru_utime
    ru_stime
    ru_maxrss
    ru_ixrss
    ru_ismrss
    ru_idrss
    ru_isrss
    ru_minflt
    ru_majflt
    ru_nswap
    ru_inblock
    ru_oublock
    ru_msgsnd
    ru_msgrcv
    ru_nsignals
    ru_nvcsw
    ru_nivcsw

## *slots*

The number of slots which were dispatched to the job by the scheduler.

## *start_time*

Start time (GMT unix time stamp, JSONL: in microseconds).

## *submission_time*

Submission time (GMT unix time stamp, JSONL: in microseconds).

## *task_number*

Array job task index number.

## *wallclock*

The wallclock time usage in seconds.

(JSONL only)


# FORMAT

Two possible formats are supported:
* A new one-line JSON format (JSONL) which allows for easy extensibility and more flexible processing of the accounting data.
* The old colon separated format known from SGE (deprecated).

## One Line JSON Format (JSONL)

Beginning with xxQS_NAMExx 9.0.0 the accounting file by default is written in a one-line
JSON format (JSONL).

The file path is `$SGE_ROOT/$SGE_CELL/common/accounting.jsonl`.

Values are contained in the following structure and order:

* job_number
* task_number
* start_time
* end_time
* owner
* group
* account
* qname
* hostname
* department
* slots
* arid (optional, when the job was running in an advance reservation)
* job_name
* priority
* submission_time
* submit_cmd_line
* ar_submission_time (optional, when the job was running in an advance reservation)
* pe_task_id (optional, when the accounting record is for a task of a tightly integrated parallel job)
* category
* failed
* exit_status
* deleted_by (optional, present if the job was deleted or rescheduled)
* granted_devices (optional, present if the job had devices of RSMAP ids on the hosts of the record)
* usage - array containing all rusage values
   * rusage
   * ru_wallclock
   * ru_utime
   * ru_stime
   * ru_maxrss
   * ru_ixrss
   * ru_ismrss
   * ru_idrss
   * ru_isrss
   * ru_minflt
   * ru_majflt
   * ru_nswap
   * ru_inblock
   * ru_oublock
   * ru_msgsnd
   * ru_msgrcv
   * ru_nsignals
   * ru_nvcsw
   * ru_nivcsw
* eusage - array containing all usage values gathered by sge_execd
   * wallclock
   * cpu
   * mem
   * io
   * ioops
   * iow
   * maxvmem
   * maxrss
   * maxpss - optional
* optionaly further usage containers (arrays) containing custom usage, see xxqs_name_sxx_conf(5), `reporting_params`, `usage_patterns`.

## Colon Separated Format

For compatibility reasons, the accounting file can be written in the colon-separated format. This format is still 
supported but is deprecated and will be removed in a future release.

To enable the colon separated format add `old_accounting=true` to the `reporting_params` in the global 
configuration.

The file path is `$SGE_ROOT/$SGE_CELL/common/accounting`.

The accounting file is a text file.  
Each line in the file represents an accounting record entry.  
Accounting record entries are separated by colon (':') signs.  
Empty lines and lines which contain one character or less are ignored.  

The entries denote in their order of appearance:

* qname
* hostname
* group
* owner
* job_name
* job_number
* account
* priority
* submission_time
* start_time
* end_time
* failed
* exit_status
* ru_wallclock
* ru_utime
* ru_stime
* ru_maxrss
* ru_ixrss
* ru_ismrss
* ru_idrss
* ru_isrss
* ru_minflt
* ru_majflt
* ru_nswap
* ru_inblock
* ru_oublock
* ru_msgsnd
* ru_msgrcv
* ru_nsignals
* ru_nvcsw
* ru_nivcsw
* project
* department
* granted_pe
* slots
* task_number
* cpu
* mem
* io
* category
* iow
* pe_task_id (an empty string if the accounting record is not for a task of a tightly integrated parallel job)
* maxvmem
* arid (0 if the job was not running in an advance reservation)
* ar_submission_time (0 if the job was not running in an advance reservation)


# SEE ALSO

xxqs_name_sxx_intro(1), xxqs_name_sxx_diagnostics(1), qacct(1), qalter(1), qsub(1), getrusage(2), xxqs_name_sxx_conf(5), xxqs_name_sxx_queue_conf(5), xxqs_name_sxx_reporting(5).

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
