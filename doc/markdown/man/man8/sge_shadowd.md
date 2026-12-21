---
title: sge_shadowd
section: 8
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

`xxqs_name_sxx_shadowd` - xxQS_NAMExx shadow master daemon

# SYNOPSIS

`xxqs_name_sxx_shadowd`

# DESCRIPTION

`xxqs_name_sxx_shadowd` is a "light weight" process which can be run on so-called shadow master hosts in a 
xxQS_NAMExx cluster to detect failure of the current xxQS_NAMExx master daemon, xxqs_name_sxx_qmaster(8),
and to start-up a new xxqs_name_sxx_qmaster(8) on the host on which the `xxqs_name_sxx_shadowd` runs. 
If multiple shadow daemons are active in a cluster, they run a protocol which ensures that only one of them
will start-up a new master daemon.

The hosts suitable for being used as shadow master hosts must have shared root read/write access to the directory
\$xxQS_NAME_Sxx_ROOT/\$xxQS_NAME_Sxx_CELL/common as well as to the master daemon spool directory (by default
\$xxQS_NAME_Sxx_ROOT/\$xxQS_NAME_Sxx_CELL/spool/qmaster). The names of the shadow master hosts need to be contained 
in the file \$xxQS_NAME_Sxx_ROOT/\$xQS_NAME_Sxx_CELL/common/shadow_masters.

A `xxqs_name_sxx_shadowd` considers a takeover when the heartbeat file of the master daemon has not changed for
xxQS_NAME_Sxx_GET_ACTIVE_INTERVAL seconds. It then sends a status request to the master daemon, as qping(1) does:

* A master daemon that does not answer is taken over.
* A master daemon that is still starting up answers with status 4 and its startup progress (see qping(1)). It is
  not taken over as long as the progress counter grows, however long the startup takes. While the master daemon
  starts up, `xxqs_name_sxx_shadowd` asks it again every xxQS_NAME_Sxx_CHECK_INTERVAL seconds, and takes it over
  once the counter has not moved for xxQS_NAME_Sxx_STARTUP_STALL_TIME seconds, counted from the first request
  that found it at its value, and at least three requests in a row found it there: the master daemon hangs. A gap
  of more than two check intervals between two requests, e.g. because `xxqs_name_sxx_shadowd` itself waited for
  the file server, starts the count anew. Only a phase that the master daemon marks as `takeable` can be taken
  over: a phase in which neither it nor a later phase before the second read of the act_qmaster file writes
  anything outside its process (see qping(1)). Opening the spool and everything from the second read of the
  act_qmaster file on are never taken over, and with berkeleydb spooling no phase is: the new master daemon recovers
  the database environment, which the hanging one still uses. The
  master daemon that `xxqs_name_sxx_shadowd` starts then asks the hanging one itself and takes over only if the
  counter still stands at the same value in a takeable phase; otherwise, also when it gets no answer, it exits.
  After it has written its host into the act_qmaster file it asks once more: if the hanging master daemon went on
  into the second read of the act_qmaster file meanwhile or does not answer, it writes the old host back and
  exits. A master daemon taken over during its startup that continues later finds the new master in the
  act_qmaster file and exits without writing to its spool.
* A master daemon that cannot be asked, e.g. because the certificate needed for TLS is missing, is not taken over;
  `xxqs_name_sxx_shadowd` logs an error at most every ten minutes.
* A master daemon that answers in any other way is running and is not taken over.

# RESTRICTIONS

`xxqs_name_sxx_shadowd` may only be started by root.

# ENVIRONMENT VARIABLES

For a complete list of common environment variables used by all xxQS_NAMExx commands, see xxqs_name_sxx_intro(1).

xxQS_NAME_Sxx_DELAY_TIME  
This variable controls the interval in which `xxqs_name_sxx_shadowd` pauses if a takeover bid fails. This value is 
used only when there are multiple `xxqs_name_sxx_shadowd` instances, and they are contending to be the master. 
The default is 600 seconds. It does not have to cover the startup time of the master daemon: a starting master
daemon is watched through its startup progress.

xxQS_NAME_Sxx_CHECK_INTERVAL  
This variable controls the interval in which the `xxqs_name_sxx_shadowd` checks the heartbeat file (60 seconds 
by default).

xxQS_NAME_Sxx_GET_ACTIVE_INTERVAL  
This variable controls the interval when a `xxqs_name_sxx_shadowd` instance tries to take over when the heartbeat 
file has not changed. The default is 240 seconds.

xxQS_NAME_Sxx_STARTUP_STALL_TIME  
This variable controls how long the startup progress of a master daemon that is still starting up may stand still
before `xxqs_name_sxx_shadowd` takes it over, counted from the first status request that found the counter at its
value. The default is 300 seconds; a value below twice xxQS_NAME_Sxx_CHECK_INTERVAL or below 60 seconds is raised
to the larger of the two, with a warning. Keep it generous: with the spool on a network file system, a pause of
the file server stops the progress of a healthy master daemon, and it must not lead to a takeover. Some steps of
the startup count no progress of their own, e.g. building the host group caches, checking a large share tree or a
single large database query; choose the value larger than these steps can take in the cluster.

# FILES

For a complete list of files used by all xxQS_NAMExx commands, see xxqs_name_sxx_intro(1).

## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/common
Default configuration directory
    
## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/common/shadow_masters
Shadow master hostname file.
    
## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/spool/qmaster
Default master daemon spool directory
    
## \<xxQS_NAME_Sxx_ROOT\>/\<xxQS_NAME_Sxx_CELL\>/spool/qmaster/heartbeat
The heartbeat file.

# SEE ALSO

xxqs_name_sxx_intro(1), xxqs_name_sxx_conf(5), xxqs_name_sxx_qmaster(8), 

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
