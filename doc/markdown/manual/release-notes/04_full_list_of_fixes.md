# Full List of Fixes

## v9.1.9

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-1211](https://hpc-gridware.atlassian.net/browse/CS-1211) Add user sessions and CSRF protections to API backend and frontend code
- [CS-2752](https://hpc-gridware.atlassian.net/browse/CS-2752) Qontrol: User group configuration in ACLs should be more userfriendly
- [CS-3250](https://hpc-gridware.atlassian.net/browse/CS-3250) Qontrol: two admins saving the same host, PE, calendar, complex, user set or project silently overwrite each other
- [CS-3251](https://hpc-gridware.atlassian.net/browse/CS-3251) Qontrol: show recently finished jobs, so an admin can see what happened to a job that is no longer running
- [CS-3323](https://hpc-gridware.atlassian.net/browse/CS-3323) Qontrol: know whether the cluster runs OCS or GCS, so a page can hide what only GCS has
- [CS-3324](https://hpc-gridware.atlassian.net/browse/CS-3324) Qontrol: search box finds the individual qmaster_params, execd_params and reporting_params settings
- [CS-3329](https://hpc-gridware.atlassian.net/browse/CS-3329) Qontrol: Host Configurations page opens at once on large clusters (no per-host read at load; all hosts in one batched qconf read)
- [CS-3429](https://hpc-gridware.atlassian.net/browse/CS-3429) Qontrol: Resource quota rules should be easier to read and write (a sentence per rule, braces as a choice, rule order)
- [CS-3443](https://hpc-gridware.atlassian.net/browse/CS-3443) Qontrol: change sets - stage configuration changes, review them as one unit, apply them later (also the safe way for an assistant to propose a change)
- [CS-3594](https://hpc-gridware.atlassian.net/browse/CS-3594) Qontrol: update Go and golang.org/x dependencies to fix known CVEs

### [CS-1626](https://hpc-gridware.atlassian.net/browse/CS-1626) CRA Part1: Compliance Foundation

- [CS-3446](https://hpc-gridware.atlassian.net/browse/CS-3446) dbwriter: update jackson to the 2.21 LTS branch to fix CVE-2026-142546 (re-buffering denial of service)

### [CS-1699](https://hpc-gridware.atlassian.net/browse/CS-1699) Improvements of JSV

- [CS-873](https://hpc-gridware.atlassian.net/browse/CS-873) JSV in the core code will cut environment variables longer that (about) 10000 characters

### [CS-2703](https://hpc-gridware.atlassian.net/browse/CS-2703) RSMAP improvements and fixes

- [CS-2712](https://hpc-gridware.atlassian.net/browse/CS-2712) In qstat -j job_id show the devices of the granted RSMAP ids
- [CS-3396](https://hpc-gridware.atlassian.net/browse/CS-3396) Write the devices of the granted RSMAP IDs to the accounting and reporting records and show them in qacct
- [CS-3398](https://hpc-gridware.atlassian.net/browse/CS-3398) A device named by two granted RSMAP ids, once without an access mode and once with "w", is allowed write access only

### [CS-2869](https://hpc-gridware.atlassian.net/browse/CS-2869) dbwriter improvements and bug fixes

- [CS-3385](https://hpc-gridware.atlassian.net/browse/CS-3385) dbwriter junit tests fail with Oracle: the driver class oracle.jdbc.OracleDriver is not recognized
- [CS-3402](https://hpc-gridware.atlassian.net/browse/CS-3402) dbwriter installation shall accept additional JDBC URL parameters, e.g. for an encrypted database connection
- [CS-3444](https://hpc-gridware.atlassian.net/browse/CS-3444) inst_dbwriter offers the values of the existing dbwriter.conf as defaults for all questions
- [CS-3454](https://hpc-gridware.atlassian.net/browse/CS-3454) inst_dbwriter writes the new dbwriter.conf with the database passwords to a world-readable file in /tmp
- [CS-3457](https://hpc-gridware.atlassian.net/browse/CS-3457) dbwriter checks wait a fixed time for the dbwriter to store data

### [CS-3510](https://hpc-gridware.atlassian.net/browse/CS-3510) Scalability of huge share trees

- [CS-3509](https://hpc-gridware.atlassian.net/browse/CS-3509) qmaster deadlocks when the sharelog is written while a load report is processed (lock order inversion)
- [CS-3516](https://hpc-gridware.atlassian.net/browse/CS-3516) Deleting a user or project is refused when a share tree node of the other type has the same name

### [CS-640](https://hpc-gridware.atlassian.net/browse/CS-640) RQS verifications, fixes and improvements

- [CS-3289](https://hpc-gridware.atlassian.net/browse/CS-3289) A change of a resource quota set books the jobs running in an advance reservation, the usage stays after they end

### [CS-973](https://hpc-gridware.atlassian.net/browse/CS-973) commlib documentation, cleanup and improvements

- [CS-3482](https://hpc-gridware.atlassian.net/browse/CS-3482) sge_execd stopped with SIGTERM often does not send the connection close message, so the qmaster sets the host to unknown only after max_unheard
- [CS-3496](https://hpc-gridware.atlassian.net/browse/CS-3496) sge_execd stopped with SIGTERM can still reset its connection, so sge_qmaster sets the host to unknown only after max_unheard
- [CS-978](https://hpc-gridware.atlassian.net/browse/CS-978) sge_execd commlib layer sometimes not responding to connection close message from shutting down sge_qmaster

### Bug

- [CS-2998](https://hpc-gridware.atlassian.net/browse/CS-2998) Testsuite: upgrade_config does not load the backup's version of objects that a fresh installation already created
- [CS-3134](https://hpc-gridware.atlassian.net/browse/CS-3134) Client-supplied JB_exec_file is unlinked by qmaster and by execd as root when the job ends
- [CS-3136](https://hpc-gridware.atlassian.net/browse/CS-3136) JSV parameter c_occasion sets the checkpoint interval instead of the checkpoint occasion
- [CS-3137](https://hpc-gridware.atlassian.net/browse/CS-3137) JSV receives the -a and -dl dates with the month off by one
- [CS-3138](https://hpc-gridware.atlassian.net/browse/CS-3138) JSV reject message and JSV stderr text are used as printf format strings
- [CS-3139](https://hpc-gridware.atlassian.net/browse/CS-3139) Crash on a malformed JSV protocol line with a missing command, subcommand or variable name
- [CS-3142](https://hpc-gridware.atlassian.net/browse/CS-3142) JSV CMDARG modifications are lost for jobs without arguments or when n equals the argument count
- [CS-3193](https://hpc-gridware.atlassian.net/browse/CS-3193) qmaster job resend handler can free the array task list while the job still references it
- [CS-3202](https://hpc-gridware.atlassian.net/browse/CS-3202) execd removes the job's TMPDIR recursively as root, a symlink swapped in during the removal redirects it
- [CS-3203](https://hpc-gridware.atlassian.net/browse/CS-3203) execd creates the job's TMPDIR as root and chowns a pre-existing path, following a symlink planted there
- [CS-3204](https://hpc-gridware.atlassian.net/browse/CS-3204) Execd and shepherd miss a job's additional group ID when the "Groups:" line in /proc/<pid>/status is longer than 1023 characters
- [CS-3205](https://hpc-gridware.atlassian.net/browse/CS-3205) Execd ignores job processes whose command name contains whitespace
- [CS-3208](https://hpc-gridware.atlassian.net/browse/CS-3208) JSV communication reads script output lines into a fixed 10000 byte buffer without a length limit
- [CS-3209](https://hpc-gridware.atlassian.net/browse/CS-3209) Load sensor output is read into fixed stack buffers without a length limit in sge_execd
- [CS-3212](https://hpc-gridware.atlassian.net/browse/CS-3212) An execution host re-added while its sge_execd is running reports 0 processors until the sge_execd is restarted
- [CS-3214](https://hpc-gridware.atlassian.net/browse/CS-3214) verify_host_name() reports a too long host name but still returns success
- [CS-3218](https://hpc-gridware.atlassian.net/browse/CS-3218) JSV parameter c_interval is sent as hh:mm:ss but parsed back as a date
- [CS-3220](https://hpc-gridware.atlassian.net/browse/CS-3220) A JSV CMDARG with a huge index makes the receiver allocate billions of list elements
- [CS-3222](https://hpc-gridware.atlassian.net/browse/CS-3222) A job owner who deletes the job's TMPDIR puts the queue into error state on the next task of a parallel job
- [CS-3226](https://hpc-gridware.atlassian.net/browse/CS-3226) Testsuite: installer_save_config reuses a shared reference backup taken from a cluster with other execution hosts, and load_config then replaces the current cluster's hosts
- [CS-3242](https://hpc-gridware.atlassian.net/browse/CS-3242) The accounting record of a tightly integrated parallel job does not show who ended it when a task that died with the job is reported first
- [CS-3244](https://hpc-gridware.atlassian.net/browse/CS-3244) Postgres configuration restore hangs in the psql pager when run from a terminal
- [CS-3273](https://hpc-gridware.atlassian.net/browse/CS-3273) sge_getpwnam_r() does not distinguish a missing user from a failed lookup and logs no error
- [CS-3276](https://hpc-gridware.atlassian.net/browse/CS-3276) Deleted dependent jobs stay in the successor list of their predecessor until the predecessor ends
- [CS-3278](https://hpc-gridware.atlassian.net/browse/CS-3278) TLS: certificate has no host name when the FQDN is longer than 64 characters, all clients fail with "certificate verify failed"
- [CS-3282](https://hpc-gridware.atlassian.net/browse/CS-3282) shepherd expands prolog/epilog/pe and checkpoint methods into fixed buffers without a length check
- [CS-3283](https://hpc-gridware.atlassian.net/browse/CS-3283) shepherd does not disable the regular checkpoint alarm while a kernel level checkpoint or a migration runs
- [CS-3286](https://hpc-gridware.atlassian.net/browse/CS-3286) Forked children of sge_peopen()/sge_peopen_r() and the mail child run exit handlers, continue after a failed exec, or log after fork()
- [CS-3287](https://hpc-gridware.atlassian.net/browse/CS-3287) Host name compare of the commlib ignores the last character with long host names (ignore_fqdn false)
- [CS-3288](https://hpc-gridware.atlassian.net/browse/CS-3288) TLS: qrsh -inherit with a short host name fails, tightly integrated MPI jobs do not start
- [CS-3290](https://hpc-gridware.atlassian.net/browse/CS-3290) sge_execd keeps a job whose start failed before its slot was counted, and ignores every later delivery of the job, which stays in state t
- [CS-3291](https://hpc-gridware.atlassian.net/browse/CS-3291) A PE task which sge_execd refuses stays in its job: it is started later anyway, or it gives back a slot of the job, so that the job's TMPDIR is removed while it runs and the job is kept after it ends
- [CS-3293](https://hpc-gridware.atlassian.net/browse/CS-3293) qstat -j does not show successor list changes of a predecessor job: no event is sent for the predecessor, so the reader data store never sees them
- [CS-3294](https://hpc-gridware.atlassian.net/browse/CS-3294) Shell JSV cuts protocol lines longer than 8 KiB, the rest is taken as an unknown command and the job is rejected
- [CS-3295](https://hpc-gridware.atlassian.net/browse/CS-3295) sge_qmaster aborts when an advance reservation is deleted while one of its array jobs has a finished task
- [CS-3296](https://hpc-gridware.atlassian.net/browse/CS-3296) A deleted advance reservation stays in state d when its jobs have tasks which never ran
- [CS-3297](https://hpc-gridware.atlassian.net/browse/CS-3297) Shell JSV splits protocol lines with an unquoted echo_raw: blanks collapse, wildcards expand and lines above 128 KiB fail
- [CS-3298](https://hpc-gridware.atlassian.net/browse/CS-3298) Shell JSV library runs the value passed to jsv_add_env and jsv_mod_env as shell code
- [CS-3299](https://hpc-gridware.atlassian.net/browse/CS-3299) Shell JSV runs code from the name of a job environment variable (command injection via qsub -v)
- [CS-3301](https://hpc-gridware.atlassian.net/browse/CS-3301) Job data sent to a JSV can forge protocol lines: newlines in job arguments, context and environment names are not escaped
- [CS-3302](https://hpc-gridware.atlassian.net/browse/CS-3302) Python JSV library logs every job to a world-readable /tmp/jsv_<pid>.log by default
- [CS-3303](https://hpc-gridware.atlassian.net/browse/CS-3303) sge_qmaster crashes when a JSV cannot be restarted after a timeout
- [CS-3304](https://hpc-gridware.atlassian.net/browse/CS-3304) jsv_allowed_mod does not restrict qalter -tc and changes of the job arguments
- [CS-3305](https://hpc-gridware.atlassian.net/browse/CS-3305) JSV libraries split sub-parameter lists differently from qmaster after an unmatched closing bracket
- [CS-3306](https://hpc-gridware.atlassian.net/browse/CS-3306) Shell JSV getters change values: unquoted echo expands wildcards and interprets backslashes
- [CS-3307](https://hpc-gridware.atlassian.net/browse/CS-3307) Shell JSV jsv_del_param unsets the variables named in the parameter value instead of the parameter
- [CS-3308](https://hpc-gridware.atlassian.net/browse/CS-3308) Partial JSV answer lines are processed as complete commands and the rest is read for the next job
- [CS-3309](https://hpc-gridware.atlassian.net/browse/CS-3309) Starting a server JSV changes the credentials of the whole qmaster process
- [CS-3310](https://hpc-gridware.atlassian.net/browse/CS-3310) Example Tcl JSV aborts on -ac a=..., the obvious fix would allow code injection
- [CS-3311](https://hpc-gridware.atlassian.net/browse/CS-3311) JSV libraries write their log files to predictable /tmp names and follow symbolic links
- [CS-3312](https://hpc-gridware.atlassian.net/browse/CS-3312) Perl JSV library runs its callbacks for protocol lines named like them and dies on master_l_hard and other list parameters
- [CS-3313](https://hpc-gridware.atlassian.net/browse/CS-3313) Python JSV library ends on invalid UTF-8 or a blank line and changes values with blanks
- [CS-3314](https://hpc-gridware.atlassian.net/browse/CS-3314) Example shell JSV passes -ac a=... to bc unchecked, a crafted value keeps the JSV busy
- [CS-3315](https://hpc-gridware.atlassian.net/browse/CS-3315) Environment values in the JSV protocol are escaped one way only: backslashes are not escaped and ENV MOD is not unescaped
- [CS-3316](https://hpc-gridware.atlassian.net/browse/CS-3316) qalter reports success when jsv_allowed_mod rejects the change
- [CS-3317](https://hpc-gridware.atlassian.net/browse/CS-3317) A server JSV inherits the blocked signal mask of the qmaster thread that starts it
- [CS-3318](https://hpc-gridware.atlassian.net/browse/CS-3318) jsv_list_add() creates a JSV although its URL could not be parsed
- [CS-3319](https://hpc-gridware.atlassian.net/browse/CS-3319) A literal linefeed in a job environment value arrives in the job as a line break; escape sequences in environment and context values are not handled consistently
- [CS-3322](https://hpc-gridware.atlassian.net/browse/CS-3322) JSV libraries send values with a line break unchecked and so let a value forge protocol lines towards qmaster
- [CS-3328](https://hpc-gridware.atlassian.net/browse/CS-3328) jsv_show_envs of the shell and Tcl JSV libraries lets an environment value forge protocol lines
- [CS-3342](https://hpc-gridware.atlassian.net/browse/CS-3342) commlib frees an uninitialised pointer and leaks the host name when a new connection meets a closing one to the same endpoint
- [CS-3343](https://hpc-gridware.atlassian.net/browse/CS-3343) The mail child may inherit a blocked signal mask, so its timeout never fires and a hanging mailer is never stopped
- [CS-3344](https://hpc-gridware.atlassian.net/browse/CS-3344) qalter -verify aborts when the qstat job view reads a field the reduced job does not hold
- [CS-3346](https://hpc-gridware.atlassian.net/browse/CS-3346) The mail timeout kills only the mailer, its children such as sendmail keep running
- [CS-3347](https://hpc-gridware.atlassian.net/browse/CS-3347) commlib leaks a new connection and logs it as created when appending it to the connection list fails
- [CS-3352](https://hpc-gridware.atlassian.net/browse/CS-3352) issue_2899 fails intermittently: qevent did not deregister within 60 s after CTRL-C
- [CS-3353](https://hpc-gridware.atlassian.net/browse/CS-3353) Copy upgrade of a cluster with security mode munge,tls ends up with security mode none
- [CS-3355](https://hpc-gridware.atlassian.net/browse/CS-3355) qalter -cwd clears the working directory of the job instead of setting it to the current directory
- [CS-3356](https://hpc-gridware.atlassian.net/browse/CS-3356) qconf -kec does not remove an event client whose process is gone, it stays registered until the ack timeout
- [CS-3370](https://hpc-gridware.atlassian.net/browse/CS-3370) JSV round trip waits in steps of 10 ms
- [CS-3394](https://hpc-gridware.atlassian.net/browse/CS-3394) qstat(1) man page references non existing load_parameters.asc
- [CS-3406](https://hpc-gridware.atlassian.net/browse/CS-3406) IJS shepherd: unsynchronized descriptor and thread teardown between the I/O threads
- [CS-3408](https://hpc-gridware.atlassian.net/browse/CS-3408) Configuration parameters with a value are matched by prefix and read past the token when the "=" is missing
- [CS-3410](https://hpc-gridware.atlassian.net/browse/CS-3410) Shepherd switches the process-wide euid for trace writes without serialisation against its other threads
- [CS-3414](https://hpc-gridware.atlassian.net/browse/CS-3414) qstat -j <unknown job id> -xml writes malformed XML
- [CS-3415](https://hpc-gridware.atlassian.net/browse/CS-3415) After qmaster rejects a line of a server JSV, the next job gets the answer of the rejected job
- [CS-3416](https://hpc-gridware.atlassian.net/browse/CS-3416) qstat -j -xml writes bytes that are not valid in XML, e.g. for every qrsh job
- [CS-3417](https://hpc-gridware.atlassian.net/browse/CS-3417) Every qsub with a client JSV takes one second longer, because stopping the JSV sleeps a full second
- [CS-3419](https://hpc-gridware.atlassian.net/browse/CS-3419) sharetree check counts extra jobs when it notices the end of project2 late on NFS
- [CS-3421](https://hpc-gridware.atlassian.net/browse/CS-3421) A JSV that sets an environment variable to an empty value gets the job rejected
- [CS-3425](https://hpc-gridware.atlassian.net/browse/CS-3425) commlib: cl_commlib_close_connection() takes the received message list lock before messages_ready, inverting the lock order of the receive path
- [CS-3427](https://hpc-gridware.atlassian.net/browse/CS-3427) With classic spooling, qalter -pe of a pending job is rejected when it changes the spool layout of the job
- [CS-3428](https://hpc-gridware.atlassian.net/browse/CS-3428) sge_qmaster aborts on qalter or qdel of a job after a modification of the job could not be spooled
- [CS-3430](https://hpc-gridware.atlassian.net/browse/CS-3430) The error reason of a job script whose first line ends with a carriage return names the job script instead of the interpreter
- [CS-3431](https://hpc-gridware.atlassian.net/browse/CS-3431) qalter -ar accepts an advance reservation that does not exist or that the job does not fit into
- [CS-3433](https://hpc-gridware.atlassian.net/browse/CS-3433) sge_peopen_r() child uses a freed passwd entry when an environment is passed (9.1)
- [CS-3441](https://hpc-gridware.atlassian.net/browse/CS-3441) qmod -rj / -rq of a job or queue on a deleted execution host throws in reschedule_job() and leaves the request half done
- [CS-3445](https://hpc-gridware.atlassian.net/browse/CS-3445) commlib ACK parser cuts off the last digit of the acknowledged message id
- [CS-3448](https://hpc-gridware.atlassian.net/browse/CS-3448) qstat -t -xml does not write the task information of parallel jobs
- [CS-3449](https://hpc-gridware.atlassian.net/browse/CS-3449) An array job held by -hold_jid_ad loses its tasks when an advance reservation is submitted and can no longer be deleted
- [CS-3451](https://hpc-gridware.atlassian.net/browse/CS-3451) qtelemetry: the NVIDIA GPU totals report the free GPUs, so the "total" drops whenever a job takes a GPU
- [CS-3456](https://hpc-gridware.atlassian.net/browse/CS-3456) qstat -xml leaves out values that the plain output shows
- [CS-3461](https://hpc-gridware.atlassian.net/browse/CS-3461) commlib client crashes on a connect response (CRM) without rdata from the server
- [CS-3462](https://hpc-gridware.atlassian.net/browse/CS-3462) commlib client adopts component id and parameters from a connect response that refuses the connection
- [CS-3472](https://hpc-gridware.atlassian.net/browse/CS-3472) load_formula: a complex name starting with inf or nan is read as a number
- [CS-3473](https://hpc-gridware.atlassian.net/browse/CS-3473) Scheduler truncates RSMAP same= and id= values to 64 and 256 bytes
- [CS-3474](https://hpc-gridware.atlassian.net/browse/CS-3474) JSON reporting file truncates the queue state to 9 characters
- [CS-3476](https://hpc-gridware.atlassian.net/browse/CS-3476) Scheduler formats complex values with %8.3f into a 20 byte buffer and truncates large values
- [CS-3478](https://hpc-gridware.atlassian.net/browse/CS-3478) RSMAP id range ending at 4294967295 makes the flatfile parser loop forever
- [CS-3479](https://hpc-gridware.atlassian.net/browse/CS-3479) scaled_mixed_load can divide by zero and truncates operands of the bit operators to 32 bit
- [CS-3480](https://hpc-gridware.atlassian.net/browse/CS-3480) RSMAP with a consistent huge amount expands billions of ids (MAX_RSMAP_IDS only checked for the short form)
- [CS-3481](https://hpc-gridware.atlassian.net/browse/CS-3481) RSMAP parser ignores the result of store_resl for id ranges and accepts conflicting values
- [CS-3484](https://hpc-gridware.atlassian.net/browse/CS-3484) Flatfile reader calls strtod with a null pointer when the first uint32 field of an object is empty
- [CS-3486](https://hpc-gridware.atlassian.net/browse/CS-3486) Parsing an RSMAP value with a large id range takes quadratic time
- [CS-3487](https://hpc-gridware.atlassian.net/browse/CS-3487) shepherd passes already formatted error text as printf format string
- [CS-3488](https://hpc-gridware.atlassian.net/browse/CS-3488) execd and shepherd error paths lose or misprint information
- [CS-3498](https://hpc-gridware.atlassian.net/browse/CS-3498) A failing getgroups() deadlocks clients and daemons on the component mutex
- [CS-3499](https://hpc-gridware.atlassian.net/browse/CS-3499) More log calls under the component mutex can deadlock like CS-3498
- [CS-3506](https://hpc-gridware.atlassian.net/browse/CS-3506) go-drmaa: gestatus cannot read the qstat -xml output of 9.0 and 9.1
- [CS-3507](https://hpc-gridware.atlassian.net/browse/CS-3507) go-drmaa: HasAborted() reports signaled jobs and Wait() loses jobs deleted while pending
- [CS-3508](https://hpc-gridware.atlassian.net/browse/CS-3508) go-drmaa: start time, long values, job IDs and other job template bugs
- [CS-3514](https://hpc-gridware.atlassian.net/browse/CS-3514) Testsuite: an installation without install_rc leaves the enabled systemd units of an earlier install_rc installation on the same port
- [CS-3532](https://hpc-gridware.atlassian.net/browse/CS-3532) commlib log call in an application thread costs a getpid() syscall and a global mutex even when logging is off
- [CS-3536](https://hpc-gridware.atlassian.net/browse/CS-3536) JSV URL parser accepts a client JSV with a user and takes an @ in the path for a user name
- [CS-3542](https://hpc-gridware.atlassian.net/browse/CS-3542) execd overflows a stack buffer when it expands a job working directory starting with ~
- [CS-3550](https://hpc-gridware.atlassian.net/browse/CS-3550) qmaster start hangs forever when a mirror thread fails on a duplicate initial event
- [CS-3551](https://hpc-gridware.atlassian.net/browse/CS-3551) upgrade_config.sh never applies its general upgrade step correctly (wrong argument, literal variable name, broken path)
- [CS-3556](https://hpc-gridware.atlassian.net/browse/CS-3556) ar_initialize_timer adds the AR start timer twice and changes ARs without MOD/DEL events
- [CS-3558](https://hpc-gridware.atlassian.net/browse/CS-3558) ReplaceLineWithMatch corrupts values containing & or backslash
- [CS-3560](https://hpc-gridware.atlassian.net/browse/CS-3560) execd stack overflow in mailrec_unparse() with a long qsub -M list
- [CS-3561](https://hpc-gridware.atlassian.net/browse/CS-3561) Suspend and continue mails (-m s) have an empty body
- [CS-3562](https://hpc-gridware.atlassian.net/browse/CS-3562) Shepherd pty output forwarding duplicates data on a partial write and loops forever on a write error
- [CS-3565](https://hpc-gridware.atlassian.net/browse/CS-3565) No load sensor starts when the load_sensor list is longer than MAX_STRING_SIZE
- [CS-3566](https://hpc-gridware.atlassian.net/browse/CS-3566) qmaster reads freed memory when qalter -N gets an invalid job name
- [CS-3570](https://hpc-gridware.atlassian.net/browse/CS-3570) The MPI example testmpi shows no progress under Open MPI, so mpi_basic cannot checkpoint the job
- [CS-3574](https://hpc-gridware.atlassian.net/browse/CS-3574) commlib XML parser misreads the following fields after a field longer than 254 characters
- [CS-3575](https://hpc-gridware.atlassian.net/browse/CS-3575) OpenSSL certificate check treats a certificate with an OU of 256+ characters as the component's own
- [CS-3576](https://hpc-gridware.atlassian.net/browse/CS-3576) GDI packet cuts user and group names to 127 characters and uses the cut name as key
- [CS-3577](https://hpc-gridware.atlassian.net/browse/CS-3577) var_list_copy_prefix_vars cuts variable names at 2047 characters
- [CS-3578](https://hpc-gridware.atlassian.net/browse/CS-3578) qmaster crashes on qstat when a queue in alarm state has long load or suspend thresholds
- [CS-3582](https://hpc-gridware.atlassian.net/browse/CS-3582) testsuite leaves job output files in the home directory
- [CS-3600](https://hpc-gridware.atlassian.net/browse/CS-3600) qgpu: healthcheck run as a job checks all NVIDIA GPUs of the host instead of only the granted ones

### Improvement

- [CS-3125](https://hpc-gridware.atlassian.net/browse/CS-3125) qmaster verifies the structure of GDI request data in the listener thread before a worker takes it
- [CS-3211](https://hpc-gridware.atlassian.net/browse/CS-3211) qconf -sep truncates host names to 24 characters; there is no way to widen the host name column
- [CS-3221](https://hpc-gridware.atlassian.net/browse/CS-3221) Directories moved aside as .stale at the job's TMPDIR path are never removed
- [CS-3224](https://hpc-gridware.atlassian.net/browse/CS-3224) GDI client/server copies the sender host and component name with unbounded strcpy
- [CS-3268](https://hpc-gridware.atlassian.net/browse/CS-3268) Qontrol: sort recently finished jobs like the live job list, so an admin can find the jobs that stand out
- [CS-3272](https://hpc-gridware.atlassian.net/browse/CS-3272) Host name cache of the commlib: drop the entry when an automatically added host is removed, and make the cache times a documented setting
- [CS-3447](https://hpc-gridware.atlassian.net/browse/CS-3447) qtelemetry: export the configured capacity of global consumables, so a license panel can show "0 of 15 left" instead of a bare 0

### New Feature

- [CS-1051](https://hpc-gridware.atlassian.net/browse/CS-1051) XML schema files have not been updated for recent changes done since 9.0.0
- [CS-3381](https://hpc-gridware.atlassian.net/browse/CS-3381) Add agent instructions (AGENTS.md, skills, subagents) to quickinstall for agent-driven OCS/GCS sandbox clusters

### Task

- [CS-3284](https://hpc-gridware.atlassian.net/browse/CS-3284) config_execd_params_keep_active waits too briefly for the active_jobs directory to be removed after KEEP_ACTIVE is reset
- [CS-3333](https://hpc-gridware.atlassian.net/browse/CS-3333) 9.1.9: verify fix of CS-3288 (qrsh -inherit with short host name under TLS) with Open MPI on Google Cloud
- [CS-3450](https://hpc-gridware.atlassian.net/browse/CS-3450) The qstat check compares the plain and the XML output of qstat again
- [CS-3544](https://hpc-gridware.atlassian.net/browse/CS-3544) The commlib_shutdown check provokes its close-with-unread-messages case on purpose instead of waiting for a race
- [CS-3546](https://hpc-gridware.atlassian.net/browse/CS-3546) mpi_basic reports why an MPI job failed instead of a bare timeout
- [CS-3572](https://hpc-gridware.atlassian.net/browse/CS-3572) The MPI Readme explains how to set up libfabric for Intel MPI 2021.19 and later
- [CS-3597](https://hpc-gridware.atlassian.net/browse/CS-3597) license-manager: update Go and golang.org/x dependencies to fix known CVEs
- [CS-3598](https://hpc-gridware.atlassian.net/browse/CS-3598) qtelemetry: update Go, OpenTelemetry SDK, compress and golang.org/x dependencies to fix known CVEs
- [CS-3599](https://hpc-gridware.atlassian.net/browse/CS-3599) qgpu: update Go and golang.org/x dependencies to fix known CVEs

## v9.1.8

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-1210](https://hpc-gridware.atlassian.net/browse/CS-1210) Qontrol: Implement system and host status in the backend and connect it the UI
- [CS-2606](https://hpc-gridware.atlassian.net/browse/CS-2606) Qontrol: a refresh token is accepted as an access token
- [CS-2835](https://hpc-gridware.atlassian.net/browse/CS-2835) Qontrol: In complex config slots example needs to be corrected
- [CS-2925](https://hpc-gridware.atlassian.net/browse/CS-2925) Qontrol: Support the new AUTO_ADD_HOSTS and AUTO_REMOVE_HOSTS_AFTER qmaster_params in the UI
- [CS-2926](https://hpc-gridware.atlassian.net/browse/CS-2926) Qontrol: Let an advance reservation choose its PE allocation rule (qrsub -par)
- [CS-2958](https://hpc-gridware.atlassian.net/browse/CS-2958) Qontrol: Cluster Queues page hides some resource limits
- [CS-2975](https://hpc-gridware.atlassian.net/browse/CS-2975) Qontrol: Cluster State - let admins clear errors, release, hold, delete and reschedule jobs
- [CS-2981](https://hpc-gridware.atlassian.net/browse/CS-2981) Qontrol: Share Tree, Log Files, Config Files and License Manager are missing from the menu when a remote cluster is selected
- [CS-2982](https://hpc-gridware.atlassian.net/browse/CS-2982) Qontrol: Cluster State - show resource quota usage and when a quota keeps a job from starting
- [CS-2999](https://hpc-gridware.atlassian.net/browse/CS-2999) Qontrol: Cluster State - show which resources are free now (licenses, GPUs, consumable memory)
- [CS-3004](https://hpc-gridware.atlassian.net/browse/CS-3004) Qontrol: search bar to get to any page or cluster object quickly
- [CS-3014](https://hpc-gridware.atlassian.net/browse/CS-3014) Qontrol: Share Tree - show configured vs actual share so an admin sees whether the policy works
- [CS-3015](https://hpc-gridware.atlassian.net/browse/CS-3015) Qontrol: Remove cluster and Delete snapshot dialogs show only a title, no message
- [CS-3024](https://hpc-gridware.atlassian.net/browse/CS-3024) Qontrol: Calendars - say "no rules" in one sentence instead of drawing an all-On week grid
- [CS-3035](https://hpc-gridware.atlassian.net/browse/CS-3035) Qontrol MCP: the older job tools miss jobs in combined states (Eqw, hqw, ...) - an assistant cannot find a stalled job
- [CS-3036](https://hpc-gridware.atlassian.net/browse/CS-3036) Qontrol: Cluster State - show in the header whether the scheduler is active, and let managers start it
- [CS-3040](https://hpc-gridware.atlassian.net/browse/CS-3040) Qontrol: complex form - help text says what Default, Requestable, Consumable and Urgency really do
- [CS-3060](https://hpc-gridware.atlassian.net/browse/CS-3060) Qontrol: operations log shows the etag as a change; a config file's etag could be an issue
- [CS-3070](https://hpc-gridware.atlassian.net/browse/CS-3070) Qontrol: MCP tool get_unstarted_jobs fails on hosts with a time zone east of UTC
- [CS-3201](https://hpc-gridware.atlassian.net/browse/CS-3201) Qontrol: Cluster State Queues tab is searchable and all tabs share one look

### [CS-1336](https://hpc-gridware.atlassian.net/browse/CS-1336) Add RSMAP features and combine with binding

- [CS-2523](https://hpc-gridware.atlassian.net/browse/CS-2523) Restoring a backup older than the built-in complex "devices" fails: qconf -Mc refuses to remove it

### [CS-1388](https://hpc-gridware.atlassian.net/browse/CS-1388) improvements and fixes to systemd and cgroups integration

- [CS-1389](https://hpc-gridware.atlassian.net/browse/CS-1389) re-evaluate IOAccounting
- [CS-1414](https://hpc-gridware.atlassian.net/browse/CS-1414) add a separate error code for systemd methods failing at job start
- [CS-2917](https://hpc-gridware.atlassian.net/browse/CS-2917) Job start fails when a shepherd is moved into the shepherds scope while systemd is stopping it
- [CS-2920](https://hpc-gridware.atlassian.net/browse/CS-2920) qconf -km deactivates the qmaster systemd service, whose stop command then kills a qmaster started afterwards
- [CS-2924](https://hpc-gridware.atlassian.net/browse/CS-2924) Validate the devices characteristic of an RSMAP instance against what systemd accepts
- [CS-3019](https://hpc-gridware.atlassian.net/browse/CS-3019) make the MemoryMax / MemoryHigh of the job scope configurable
- [CS-3020](https://hpc-gridware.atlassian.net/browse/CS-3020) set OOMPolicy=kill on the job scope, so that a memory cgroup OOM kill ends the whole job
- [CS-3021](https://hpc-gridware.atlassian.net/browse/CS-3021) failed job scopes are never reset and pile up in systemd
- [CS-3022](https://hpc-gridware.atlassian.net/browse/CS-3022) sge_execd reports a memory cgroup OOM kill of a job in the accounting record
- [CS-3023](https://hpc-gridware.atlassian.net/browse/CS-3023) sge_execd logs which systemd related features are not available on its host
- [CS-3033](https://hpc-gridware.atlassian.net/browse/CS-3033) the job environment contains the name of the job's systemd scope (SGE_JOB_SCOPE)

### [CS-1439](https://hpc-gridware.atlassian.net/browse/CS-1439) improvement and fixes related to job rescheduling

- [CS-3067](https://hpc-gridware.atlassian.net/browse/CS-3067) A rescheduled task of a tightly integrated parallel array job hangs in state Rt when it is dispatched to a host where its old slave task still runs
- [CS-3076](https://hpc-gridware.atlassian.net/browse/CS-3076) After qmod -r, the old master task of a rescheduled job keeps running when the first report from its host does not contain the job's report
- [CS-3080](https://hpc-gridware.atlassian.net/browse/CS-3080) After qmod -r, the scheduler does not defer the start of the new run because it checks JDEFERRED_REQ in JAT_status, while qmaster sets it in JAT_state
- [CS-3081](https://hpc-gridware.atlassian.net/browse/CS-3081) After a restart of sge_qmaster, the old run of a job rescheduled with qmod -r keeps running and its reports are taken as reports of the new run

### [CS-1575](https://hpc-gridware.atlassian.net/browse/CS-1575) improvements and fixes to encryption of messages between commands and daemons

- [CS-1578](https://hpc-gridware.atlassian.net/browse/CS-1578) verify and improve commlib connection shutdown
- [CS-2600](https://hpc-gridware.atlassian.net/browse/CS-2600) commlib keeps a connection whose SSL accept failed and misreports the socket error as "Success"
- [CS-3006](https://hpc-gridware.atlassian.net/browse/CS-3006) support OpenSSL 4 for TLS encryption
- [CS-3065](https://hpc-gridware.atlassian.net/browse/CS-3065) With TLS encryption, a client that connects without sending a TLS handshake blocks the daemon, and the requests of all other clients time out
- [CS-3073](https://hpc-gridware.atlassian.net/browse/CS-3073) Continue an incomplete TLS handshake from the commlib select loop

### [CS-1626](https://hpc-gridware.atlassian.net/browse/CS-1626) CRA Part1: Compliance Foundation

- [CS-1633](https://hpc-gridware.atlassian.net/browse/CS-1633) Automate CVE monitoring
- [CS-3160](https://hpc-gridware.atlassian.net/browse/CS-3160) Add CPEs to the C/C++ components of the core SBOM
- [CS-3162](https://hpc-gridware.atlassian.net/browse/CS-3162) Assess the 16 NVD CVEs of Berkeley DB 5.3.28 for the spooling
- [CS-3177](https://hpc-gridware.atlassian.net/browse/CS-3177) dbwriter: update jackson to 2.18.12 to fix 19 vulnerabilities in jackson-core and jackson-databind

### [CS-1627](https://hpc-gridware.atlassian.net/browse/CS-1627) CRA Part2: Full Compliance

- [CS-1667](https://hpc-gridware.atlassian.net/browse/CS-1667) Document update & patch strategy

### [CS-2441](https://hpc-gridware.atlassian.net/browse/CS-2441) event master / client cleanup, improvements and issues

- [CS-2937](https://hpc-gridware.atlassian.net/browse/CS-2937) DRMAA exit takes too long for non-manager users

### [CS-2869](https://hpc-gridware.atlassian.net/browse/CS-2869) dbwriter improvements and bug fixes

- [CS-1492](https://hpc-gridware.atlassian.net/browse/CS-1492) dbwriter junit test does not restore the dbwriter database after testing
- [CS-3187](https://hpc-gridware.atlassian.net/browse/CS-3187) dbwriter: a failed batch insert blames the wrong reporting line and drops valid lines (PostgreSQL, MySQL with batch rewriting)

### [CS-767](https://hpc-gridware.atlassian.net/browse/CS-767) provide means to run performance tests on cloud resources

- [CS-955](https://hpc-gridware.atlassian.net/browse/CS-955) reduce load on testsuite itself when running the performance/throughput test

### [CS-991](https://hpc-gridware.atlassian.net/browse/CS-991) Reservation or advance reservation issues and enhancements

- [CS-1706](https://hpc-gridware.atlassian.net/browse/CS-1706) When queue access is controlled via projects then ARs cannot be submitted
- [CS-3057](https://hpc-gridware.atlassian.net/browse/CS-3057) qrsub -help describes the options for a job instead of an advance reservation and lists the unsupported -dept

### Bug

- [CS-1697](https://hpc-gridware.atlassian.net/browse/CS-1697) sending of administrator mail, esp. suppressing repeated sends of the same message, is not behaving as expected
- [CS-1972](https://hpc-gridware.atlassian.net/browse/CS-1972) qstat: TOCTOU race in switch_list_qstat_parse_from_file allows reading arbitrary files
- [CS-1980](https://hpc-gridware.atlassian.net/browse/CS-1980) qrstat: XML output vulnerable to injection via unescaped scheduler strings
- [CS-2005](https://hpc-gridware.atlassian.net/browse/CS-2005) qstat -j: job ID parsed with strtoul without overflow or end-pointer check
- [CS-2352](https://hpc-gridware.atlassian.net/browse/CS-2352) qmaster flatfile spool files created world-writable (mode 0666)
- [CS-2356](https://hpc-gridware.atlassian.net/browse/CS-2356) sge_peopen/sge_peopen_r: unbounded strcat of shell into fixed arg0[256] (latent stack overflow)
- [CS-2360](https://hpc-gridware.atlassian.net/browse/CS-2360) sge_peopen: sizeof(pointer) used as write() length truncates error diagnostics
- [CS-2361](https://hpc-gridware.atlassian.net/browse/CS-2361) sge_gettext_: heap overflow for negative msg_id (sprintf prefix exceeds allocation)
- [CS-2362](https://hpc-gridware.atlassian.net/browse/CS-2362) sge_strtok: overlapping strcpy (UB) when re-tokenizing its own static buffer (sge_jobname, resolves CS-347 @todo)
- [CS-2364](https://hpc-gridware.atlassian.net/browse/CS-2364) Flatfile spool: host object key not validated as a safe path component (directory traversal)
- [CS-2366](https://hpc-gridware.atlassian.net/browse/CS-2366) qstat default view: queue_summary_t stores pointers into stack locals (latent use-after-scope)
- [CS-2367](https://hpc-gridware.atlassian.net/browse/CS-2367) qstat default view: signed int overflow computing per-task line-count loop bound
- [CS-2368](https://hpc-gridware.atlassian.net/browse/CS-2368) qstat -g c: uint32 slot-accumulator overflow in cluster-queue totals
- [CS-2434](https://hpc-gridware.atlassian.net/browse/CS-2434) Missing error handling for setuid()/seteuid()/setgid() calls in shepherd pty, adminrun, and sge_edit
- [CS-2484](https://hpc-gridware.atlassian.net/browse/CS-2484) Null function pointer call when munge is configured but not initialized
- [CS-2531](https://hpc-gridware.atlassian.net/browse/CS-2531) execd passes a byte size where sge_get_pids() expects an element count, allowing a 4x stack overflow
- [CS-2695](https://hpc-gridware.atlassian.net/browse/CS-2695) $sge_root is not expanded in the paths of load_sensor, starter_method and the queue control methods, and is rejected for the global prolog/epilog
- [CS-2757](https://hpc-gridware.atlassian.net/browse/CS-2757) With max_reservation > 0 a job requesting a load-only consumable is rejected as an unknown resource
- [CS-2895](https://hpc-gridware.atlassian.net/browse/CS-2895) DSTRING_STATIC and sge_dstring_init disagree about dstring size, so a full static buffer gets one byte of overflow
- [CS-2912](https://hpc-gridware.atlassian.net/browse/CS-2912) Job verification writes default requests into the global complex definitions, qconf -Mc then always reports them as modified
- [CS-2913](https://hpc-gridware.atlassian.net/browse/CS-2913) A normal qmaster shutdown skips the final spooling, job and AR IDs can be handed out twice after a restart
- [CS-2914](https://hpc-gridware.atlassian.net/browse/CS-2914) sge_execd restarted shortly after a job start computes h_rt/s_rt from its own restart time
- [CS-2915](https://hpc-gridware.atlassian.net/browse/CS-2915) Single-threaded commlib server does not send data to qping -dump while qping -info polls it every second
- [CS-2921](https://hpc-gridware.atlassian.net/browse/CS-2921) PDC_INTERVAL=NEVER switches off the enforcement of h_rt and s_rt and the online wallclock usage
- [CS-2923](https://hpc-gridware.atlassian.net/browse/CS-2923) ioops counts only read syscalls because syscw is never parsed
- [CS-2930](https://hpc-gridware.atlassian.net/browse/CS-2930) Three job error codes have no description, and the sge_diagnostics tables do not list all codes
- [CS-2931](https://hpc-gridware.atlassian.net/browse/CS-2931) sge_queue_conf.5 promises s_vmem/h_vmem as a combined virtual memory limit, which the default usage collection mode on a systemd host does not deliver
- [CS-2932](https://hpc-gridware.atlassian.net/browse/CS-2932) inst_sge -bup / -rst do not back up and restore sge_aliases and sge_request
- [CS-2934](https://hpc-gridware.atlassian.net/browse/CS-2934) Stray backticks in submit.include.md and sge_binding.md are rendered literally in the man pages
- [CS-2942](https://hpc-gridware.atlassian.net/browse/CS-2942) test_sgeobj_RequestLimits fails on 9.1 on every host that cannot resolve h007
- [CS-2944](https://hpc-gridware.atlassian.net/browse/CS-2944) slurm-shim: srun -N 2 -n 2 runs both tasks on one node (step nodes without tasks)
- [CS-2945](https://hpc-gridware.atlassian.net/browse/CS-2945) slurm-shim: jobs sharing a node pin their tasks to the same CPUs and ignore OCS core binding
- [CS-2980](https://hpc-gridware.atlassian.net/browse/CS-2980) CULL hash lookups treat 64-bit keys that differ only above bit 31 as equal; lDelElemUlong cannot remove the value 0
- [CS-2988](https://hpc-gridware.atlassian.net/browse/CS-2988) Testsuite: the setup function of a check runs before the execds have reconnected after the previous check restarted sge_qmaster
- [CS-2989](https://hpc-gridware.atlassian.net/browse/CS-2989) Testsuite: upgrade_config reports a difference when only the order of a queue's pe_list or the case of starter_method NONE changed
- [CS-3000](https://hpc-gridware.atlassian.net/browse/CS-3000) Testsuite: the kill command line option does not remove the systemd services installed with install_rc
- [CS-3002](https://hpc-gridware.atlassian.net/browse/CS-3002) AUTO_ADD_HOSTS rule with a plain host name never matches when ignore_fqdn is true or a default_domain is set
- [CS-3003](https://hpc-gridware.atlassian.net/browse/CS-3003) sgeexecd start script silences its own error message and the output of sge_execd
- [CS-3005](https://hpc-gridware.atlassian.net/browse/CS-3005) execd keeps PDC_INTERVAL=NEVER after the parameter is removed from execd_params
- [CS-3013](https://hpc-gridware.atlassian.net/browse/CS-3013) Admin mail subject starts with "NONE" when mail_tag is unset or set to the default NONE
- [CS-3017](https://hpc-gridware.atlassian.net/browse/CS-3017) sge_execd checks the limits of a parallel job against a different value than sge_shepherd applies
- [CS-3018](https://hpc-gridware.atlassian.net/browse/CS-3018) sge_execd checks the hard memory limits against the current usage instead of the peak usage
- [CS-3030](https://hpc-gridware.atlassian.net/browse/CS-3030) sge_shepherd reports exit status 129 for a qrsh task whose qrsh_starter was killed
- [CS-3032](https://hpc-gridware.atlassian.net/browse/CS-3032) After a mirror resync the qmaster's reader mirror receives no more events, and every read request of a user hangs
- [CS-3034](https://hpc-gridware.atlassian.net/browse/CS-3034) A qrsh command is not run and its job fails when the job starts before the shepherd has connected to qrsh
- [CS-3037](https://hpc-gridware.atlassian.net/browse/CS-3037) Rarely, a tightly integrated parallel task is killed with SIGKILL because its shepherd loses the qrsh connection about 30 s after the task starts
- [CS-3063](https://hpc-gridware.atlassian.net/browse/CS-3063) slurm-shim: mpirun of an OpenMPI built with SGE and Slurm support starts ranks on the wrong nodes (job hangs or crashes)
- [CS-3064](https://hpc-gridware.atlassian.net/browse/CS-3064) fgl lock and statistics tables are created with an invalid log2 size (undefined shift)
- [CS-3066](https://hpc-gridware.atlassian.net/browse/CS-3066) range_list_parse_from_string() leaks the partly parsed list on a syntax error
- [CS-3071](https://hpc-gridware.atlassian.net/browse/CS-3071) lx-riscv64: all binaries crash with stack overflow when NSS loads a module with TLS (jemalloc)
- [CS-3086](https://hpc-gridware.atlassian.net/browse/CS-3086) sge_qmaster refuses to deliver a job to a host whose load_report_time is close to max_unheard, because the delivery check ignores load_report_time
- [CS-3090](https://hpc-gridware.atlassian.net/browse/CS-3090) usage_patterns: group names usage/rusage/eusage are accepted, the accounting record gets duplicate JSON keys and qacct -j reports zero usage
- [CS-3093](https://hpc-gridware.atlassian.net/browse/CS-3093) testsuite does not find Java on the dbwriter host if this host is not a cluster host
- [CS-3094](https://hpc-gridware.atlassian.net/browse/CS-3094) qacct: when several jobs are listed, custom usage values (usage_patterns) of an earlier job are shown for the jobs after it
- [CS-3095](https://hpc-gridware.atlassian.net/browse/CS-3095) sge_execd keeps the time of its next load report when load_report_time is lowered, its host can become unknown
- [CS-3096](https://hpc-gridware.atlassian.net/browse/CS-3096) std::string passed through varargs in the systemd error message of ocs_Systemd.cc
- [CS-3101](https://hpc-gridware.atlassian.net/browse/CS-3101) Backup/restore with PostgreSQL spooling does not save jobseqnum and arseqnum, the IDs start again at 1 after a restore
- [CS-3113](https://hpc-gridware.atlassian.net/browse/CS-3113) Deleting an advance reservation with core binding does not release the reserved cores
- [CS-3128](https://hpc-gridware.atlassian.net/browse/CS-3128) qmaster executes a GDI request although sge_security_verify_user() refused the sender
- [CS-3130](https://hpc-gridware.atlassian.net/browse/CS-3130) libmunge load check tests the wrong pointer, and sge_peopen child error messages are overwritten by a newline
- [CS-3135](https://hpc-gridware.atlassian.net/browse/CS-3135) qmaster: ACK from a wrong munge uid is processed, event client exit has no owner check, sge_string2file() misses open() errors
- [CS-3161](https://hpc-gridware.atlassian.net/browse/CS-3161) Job add with RETURN_NEW_VERSION and more than one job per task submits the returned copies again
- [CS-3169](https://hpc-gridware.atlassian.net/browse/CS-3169) Complex relop "??" is accepted and stored as an invalid operator
- [CS-3191](https://hpc-gridware.atlassian.net/browse/CS-3191) qmaster shutdown frees the default spooling context while it is still linked in the default context list
- [CS-3192](https://hpc-gridware.atlassian.net/browse/CS-3192) qmaster stores the internal topology of a load report on the wrong host or loses it
- [CS-3198](https://hpc-gridware.atlassian.net/browse/CS-3198) sge_execd child can hang between fork() and exec of sge_shepherd
- [CS-3199](https://hpc-gridware.atlassian.net/browse/CS-3199) qconf -secl, -stl and -sep leak the answer list and exit with 0 when sge_qmaster rejects the request
- [CS-363](https://hpc-gridware.atlassian.net/browse/CS-363) high overhead of executing a job within sge_execd

### Improvement

- [CS-1184](https://hpc-gridware.atlassian.net/browse/CS-1184) With Munge authentication, sge_qmaster on FreeBSD ignores the supplementary groups of a user
- [CS-2764](https://hpc-gridware.atlassian.net/browse/CS-2764) LD_LIBRARY_PATH etc. filtering is incomplete and should be done only for scripts running with different UID as user
- [CS-2933](https://hpc-gridware.atlassian.net/browse/CS-2933) testsuite: Move the RESTRING pattern cases of the complex check into a module test
- [CS-2943](https://hpc-gridware.atlassian.net/browse/CS-2943) Add experimental MPI pmix support to slurm-shim to simplify adoption
- [CS-3082](https://hpc-gridware.atlassian.net/browse/CS-3082) slurm-shim: support dagster-slurm (Dagster assets as cluster jobs)
- [CS-3087](https://hpc-gridware.atlassian.net/browse/CS-3087) Accounting does not show that a tightly integrated parallel job ended at its h_rt limit
- [CS-3091](https://hpc-gridware.atlassian.net/browse/CS-3091) qacct -j: custom usage values (usage_patterns) repeat standard names, are cut to three decimals and show no group
- [CS-3092](https://hpc-gridware.atlassian.net/browse/CS-3092) Custom usage: a non-numeric value in the job's usage file is silently accounted as 0.0
- [CS-3157](https://hpc-gridware.atlassian.net/browse/CS-3157) Fix errors and internal names in the installation guide
- [CS-928](https://hpc-gridware.atlassian.net/browse/CS-928) drmaa_job_ps() should use the data provided via event client interface instead of doing GDI requests

### New Feature

- [CS-2253](https://hpc-gridware.atlassian.net/browse/CS-2253) qstat -j does not apply the user filter -u
- [CS-2964](https://hpc-gridware.atlassian.net/browse/CS-2964) Qontrol: Cluster State - show host state, and let admins drain and clear hosts

### Task

- [CS-2345](https://hpc-gridware.atlassian.net/browse/CS-2345) Document TLS vs Munge authentication scope (GDI security review, by-design clarification)
- [CS-2382](https://hpc-gridware.atlassian.net/browse/CS-2382) do memory testing on V91_BRANCH for 9.1.8
- [CS-3129](https://hpc-gridware.atlassian.net/browse/CS-3129) Backport the security fixes of 9.2 that are missing in the 9.1 line

## v9.1.7

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-2836](https://hpc-gridware.atlassian.net/browse/CS-2836) Qontrol: Advance Reservations should be configurable in UI
- [CS-2870](https://hpc-gridware.atlassian.net/browse/CS-2870) Qontrol: Cluster configuration snapshots and comparison

### [CS-1263](https://hpc-gridware.atlassian.net/browse/CS-1263) Refresh qrsh/qlogin/qsh

- [CS-539](https://hpc-gridware.atlassian.net/browse/CS-539) submit man page still contains telnet example.

### [CS-1388](https://hpc-gridware.atlassian.net/browse/CS-1388) improvements and fixes to systemd and cgroups integration

- [CS-2552](https://hpc-gridware.atlassian.net/browse/CS-2552) execd aborts in Systemd destructor after the D-Bus connection is reset, and the host stops accepting tasks
- [CS-2604](https://hpc-gridware.atlassian.net/browse/CS-2604) Systemd::init() checks the wrong function pointer after loading two libsystemd symbols
- [CS-2871](https://hpc-gridware.atlassian.net/browse/CS-2871) Systemd errors are not classified, so a dead D-Bus connection costs all job usage and floods the messages file
- [CS-2872](https://hpc-gridware.atlassian.net/browse/CS-2872) ptf_get_usage_from_systemd() connects to systemd without switching to the start user
- [CS-2873](https://hpc-gridware.atlassian.net/browse/CS-2873) Systemd::has_property() caches a property as unavailable when the unit has disappeared
- [CS-2874](https://hpc-gridware.atlassian.net/browse/CS-2874) systemd calls from the execd main loop are unbounded, so a stalled D-Bus can hang the daemon
- [CS-2880](https://hpc-gridware.atlassian.net/browse/CS-2880) load sensor keeps pointers to closed FILE streams after a sensor has been stopped
- [CS-2883](https://hpc-gridware.atlassian.net/browse/CS-2883) Use sge_close_all_fds() instead of closing file descriptors by number
- [CS-2911](https://hpc-gridware.atlassian.net/browse/CS-2911) Binding instance "set" is not applied on execution hosts with cgroup v1

### [CS-1626](https://hpc-gridware.atlassian.net/browse/CS-1626) CRA Part1: Compliance Foundation

- [CS-1642](https://hpc-gridware.atlassian.net/browse/CS-1642) Generate SBOM using Syft or Trivy.

### [CS-1710](https://hpc-gridware.atlassian.net/browse/CS-1710) Provide integration which allow SLURM scripts and users with SLURM knowledge to use OCS/GCS

- [CS-2837](https://hpc-gridware.atlassian.net/browse/CS-2837) slurm-shim: Bundle slurm-shim package with OCS and GCS packages
- [CS-2838](https://hpc-gridware.atlassian.net/browse/CS-2838) Qontrol: Configuration Files section should support slurm-shim
- [CS-2846](https://hpc-gridware.atlassian.net/browse/CS-2846) slurm-shim: Add hot-spare nodes so that training and inference jobs survive k node outages

### [CS-2441](https://hpc-gridware.atlassian.net/browse/CS-2441) event master / client cleanup, improvements and issues

- [CS-2899](https://hpc-gridware.atlassian.net/browse/CS-2899) Registering an event client ends the event master transaction of the GDI request early

### [CS-2618](https://hpc-gridware.atlassian.net/browse/CS-2618) Provide a SLURM shim that allows applications integrated with SLURM to run unchanged on OCS / GCS


### [CS-2697](https://hpc-gridware.atlassian.net/browse/CS-2697) As a user I want to request specific RSMAP instances and the relationship between them so that a job gets e.g. all ids of one device

- [CS-2731](https://hpc-gridware.atlassian.net/browse/CS-2731) Extend the same= constraint across all hosts of a job (scope=job)
- [CS-2732](https://hpc-gridware.atlassian.net/browse/CS-2732) Select resource map instances by id or id pattern
- [CS-2733](https://hpc-gridware.atlassian.net/browse/CS-2733) Match a resource map request against the characteristics of an instance
- [CS-2805](https://hpc-gridware.atlassian.net/browse/CS-2805) Decide the granted resource map instances while matching, not while booking

### [CS-2703](https://hpc-gridware.atlassian.net/browse/CS-2703) RSMAP improvements and fixes

- [CS-2714](https://hpc-gridware.atlassian.net/browse/CS-2714) A RSMAP complex is accepted as a characteristic of a RSMAP id, which cannot have a sensible value
- [CS-2813](https://hpc-gridware.atlassian.net/browse/CS-2813) SGE_HGR_ is wrong on multi-node jobs
- [CS-2814](https://hpc-gridware.atlassian.net/browse/CS-2814) Any user can widen the device isolation of their own job via SGE_DEBUG_DEVICES_ALLOW

### [CS-991](https://hpc-gridware.atlassian.net/browse/CS-991) Reservation or advance reservation issues and enhancements

- [CS-1000](https://hpc-gridware.atlassian.net/browse/CS-1000) no resource reservations are done before a calendar disabled time period
- [CS-2863](https://hpc-gridware.atlassian.net/browse/CS-2863) qrdel with an exact AR name deletes the advance reservations of all users
- [CS-2864](https://hpc-gridware.atlassian.net/browse/CS-2864) qrsub: support -par to choose the PE allocation rule of an advance reservation

### Bug

- [CS-2624](https://hpc-gridware.atlassian.net/browse/CS-2624) Scheduler thread dies when running on laptop and laptop is closed
- [CS-2653](https://hpc-gridware.atlassian.net/browse/CS-2653) Year calendar: a window starting at 00:00 on a future day never switches the queue
- [CS-2670](https://hpc-gridware.atlassian.net/browse/CS-2670) qinstance_change_state_on_calendar() computes the next calendar state change and discards it - no timed event is armed
- [CS-2804](https://hpc-gridware.atlassian.net/browse/CS-2804) Documentation: All generated docs have wrong Copyright chapter
- [CS-2833](https://hpc-gridware.atlassian.net/browse/CS-2833) settings.sh should not set the LD_LIBRARY_PATH on Linux (and Solaris)
- [CS-2839](https://hpc-gridware.atlassian.net/browse/CS-2839) The spooling library is not found when a preloaded library wraps dlopen()
- [CS-2844](https://hpc-gridware.atlassian.net/browse/CS-2844) testsuite: wait_for_unknown_load exits early for hosts having multiple queue instances
- [CS-2847](https://hpc-gridware.atlassian.net/browse/CS-2847) Every cmake run appends the warning flags to the cached compile flags again, so every build is a full rebuild
- [CS-2848](https://hpc-gridware.atlassian.net/browse/CS-2848) Disable PostgreSQL spooling on the Solaris architectures
- [CS-2857](https://hpc-gridware.atlassian.net/browse/CS-2857) testsuite: shall not pause on ts_log_config when option wait_on_error is set
- [CS-2859](https://hpc-gridware.atlassian.net/browse/CS-2859) a mirror client which loses synchronisation can never recover, because nothing requests a total update
- [CS-2860](https://hpc-gridware.atlassian.net/browse/CS-2860) check_if_test_cleaned_up fails a check silently when is_qmaster_alive returns false
- [CS-2865](https://hpc-gridware.atlassian.net/browse/CS-2865) man pages use gendered pronouns, and qping(1) calls a thread's time stamp "his"
- [CS-2882](https://hpc-gridware.atlassian.net/browse/CS-2882) pt_dispatch_proc_to_job() closes a stale file descriptor
- [CS-2888](https://hpc-gridware.atlassian.net/browse/CS-2888) After a PostgreSQL restart, sge_qmaster spools via stale connections, rejects jobs and reports accepted jobs as failed
- [CS-2889](https://hpc-gridware.atlassian.net/browse/CS-2889) sge_qmaster ignores a failed spooling transaction start and returns low-level spooling errors to the client instead of logging them
- [CS-2890](https://hpc-gridware.atlassian.net/browse/CS-2890) testsuite: translate_macro does not know the messages defined in gcs-extensions
- [CS-2893](https://hpc-gridware.atlassian.net/browse/CS-2893) qmaster crashes in the scheduler when a PE job is scheduled after an advance reservation using the PE was deleted following a qmaster restart

### Improvement

- [CS-2812](https://hpc-gridware.atlassian.net/browse/CS-2812) Make the 3rdparty build version-aware
- [CS-2834](https://hpc-gridware.atlassian.net/browse/CS-2834) Provide a shepherd wrapper example which sets up per-task prolog and epilog
- [CS-2858](https://hpc-gridware.atlassian.net/browse/CS-2858) testsuite: add a compile_binaries option which replaces the binaries without emptying SGE_ROOT
- [CS-2884](https://hpc-gridware.atlassian.net/browse/CS-2884) testsuite: add a check_all option which runs all runlevels a check defines
- [CS-2885](https://hpc-gridware.atlassian.net/browse/CS-2885) Remove the ineffective ENOENT tests in pt_dispatch_proc_to_job()

### New Feature

- [CS-1876](https://hpc-gridware.atlassian.net/browse/CS-1876) Add AMD GPU support to qgpu
- [CS-2807](https://hpc-gridware.atlassian.net/browse/CS-2807) Qontrol: Configuration snapshots with compare (manual and scheduled)
- [CS-2886](https://hpc-gridware.atlassian.net/browse/CS-2886) inst_sge -tls should be available in Open Cluster Scheduler
- [CS-2902](https://hpc-gridware.atlassian.net/browse/CS-2902) Let an execution daemon on an unknown host join the cluster on its own

### Task

- [CS-2810](https://hpc-gridware.atlassian.net/browse/CS-2810) Update jemalloc to the current version 5.4.0
- [CS-2811](https://hpc-gridware.atlassian.net/browse/CS-2811) Pin rapidjson to a commit of the master branch
- [CS-2887](https://hpc-gridware.atlassian.net/browse/CS-2887) Update CPM.cmake to the current version 0.43.2 and add it to the SBOM file
- [CS-2891](https://hpc-gridware.atlassian.net/browse/CS-2891) Standardize on CycloneDX 1.7 SBOMs in Makefiles
- [CS-2907](https://hpc-gridware.atlassian.net/browse/CS-2907) Add copyright headers to slurm-shim
- [CS-2910](https://hpc-gridware.atlassian.net/browse/CS-2910) Add munge installation to OCS/GCS quickinstall's docker compose

## v9.1.6

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-2722](https://hpc-gridware.atlassian.net/browse/CS-2722) Qontrol: operations log is invisible and unattributed when managing only remote clusters

### [CS-2554](https://hpc-gridware.atlassian.net/browse/CS-2554) Qontrol: Pluggable Authentication

- [CS-2555](https://hpc-gridware.atlassian.net/browse/CS-2555) Qontrol: OIDC login for the web console

### [CS-2697](https://hpc-gridware.atlassian.net/browse/CS-2697) As a user I want to request specific RSMAP instances and the relationship between them so that a job gets e.g. all ids of one device

- [CS-1080](https://hpc-gridware.atlassian.net/browse/CS-1080) add RSMAP ids to AR booking
- [CS-2720](https://hpc-gridware.atlassian.net/browse/CS-2720) Give a job with a per id RSMAP constraint a resource reservation
- [CS-2725](https://hpc-gridware.atlassian.net/browse/CS-2725) New man page sge_rsmap.5 describing resource maps, characteristics and requests
- [CS-2726](https://hpc-gridware.atlassian.net/browse/CS-2726) Parse a bracketed parameter list on a resource map request
- [CS-2727](https://hpc-gridware.atlassian.net/browse/CS-2727) Validate resource map request parameters and reserve the keyword names
- [CS-2728](https://hpc-gridware.atlassian.net/browse/CS-2728) JSV libraries handle resource requests containing a bracketed parameter list
- [CS-2729](https://hpc-gridware.atlassian.net/browse/CS-2729) Grant all instances of a resource map request from the same id (same=id)
- [CS-2730](https://hpc-gridware.atlassian.net/browse/CS-2730) Advance reservations grant resource map instances from the reserved set
- [CS-2735](https://hpc-gridware.atlassian.net/browse/CS-2735) Extend same= to any characteristic, not only the id
- [CS-2767](https://hpc-gridware.atlassian.net/browse/CS-2767) Cover parallel jobs, allocation rules and the global host layer in the resource map checks

### [CS-2703](https://hpc-gridware.atlassian.net/browse/CS-2703) RSMAP improvements and fixes

- [CS-2669](https://hpc-gridware.atlassian.net/browse/CS-2669) Initializing a RSMAP value with bare number should add IDs automatically
- [CS-2672](https://hpc-gridware.atlassian.net/browse/CS-2672) A consumable that cannot be booked discards the whole granted resource list of the task
- [CS-2673](https://hpc-gridware.atlassian.net/browse/CS-2673) Granted resources can be discarded silently - no message when add_granted_resource_list() fails
- [CS-2719](https://hpc-gridware.atlassian.net/browse/CS-2719) The man pages document the RSMAP device isolation characteristic under the wrong name and without its access mode
- [CS-2745](https://hpc-gridware.atlassian.net/browse/CS-2745) An invalid RSMAP complex definition is accepted because centry_elem_validate() discards the earlier result
- [CS-2750](https://hpc-gridware.atlassian.net/browse/CS-2750) A numeric resource map identifier cannot carry characteristics
- [CS-2751](https://hpc-gridware.atlassian.net/browse/CS-2751) A job whose resource map instances could not be booked is started without them
- [CS-2758](https://hpc-gridware.atlassian.net/browse/CS-2758) qrstat reports the resource map instances an advance reservation holds
- [CS-2801](https://hpc-gridware.atlassian.net/browse/CS-2801) RSMAP: writing a resource map drops repeated identifiers, so gpu=4(0 0 0 1) comes back as gpu=4(0 1)

### [CS-335](https://hpc-gridware.atlassian.net/browse/CS-335) dbwriter: bring-up and stabilization

- [CS-2716](https://hpc-gridware.atlassian.net/browse/CS-2716) dbwriter: sgedbwriter stop returns exit code 1 after a successful shutdown
- [CS-2723](https://hpc-gridware.atlassian.net/browse/CS-2723) dbwriter: daily derived values are stored on week boundaries on Oracle (TRUNC with 'DAY')

### [CS-991](https://hpc-gridware.atlassian.net/browse/CS-991) Reservation or advance reservation issues and enhancements

- [CS-2759](https://hpc-gridware.atlassian.net/browse/CS-2759) qrstat.1 man page shall describe all attributes printed by qrstat -ar ar_id

### Bug

- [CS-2532](https://hpc-gridware.atlassian.net/browse/CS-2532) clean_up_old_jobs() rescans the whole process table every 60s while jobs run, though it is documented to run once per execd lifetime
- [CS-2655](https://hpc-gridware.atlassian.net/browse/CS-2655) qmake: pre-generated config.h.<arch> answers C-library questions per architecture, so bsd_signal breaks on gcc 14 and newer
- [CS-2658](https://hpc-gridware.atlassian.net/browse/CS-2658) Berkeley DB 5.3 does not build with current tool chains: configure probes fail from gcc 14 on, and the link breaks under parallel make
- [CS-2659](https://hpc-gridware.atlassian.net/browse/CS-2659) Static libhwloc drags CUDA, NVML and pciaccess into every link, and no build host can satisfy all of them
- [CS-2661](https://hpc-gridware.atlassian.net/browse/CS-2661) OpenCL is not linked into SGE_TOPO_LIB: the condition was pinned to Ubuntu 24.04 in 9.1/9.2 and missing entirely in 9.0
- [CS-2693](https://hpc-gridware.atlassian.net/browse/CS-2693) qgpu: DCGM stats output file is written into the job's TMPDIR, breaking GPU accounting when prolog/epilog run as a non-root user
- [CS-2694](https://hpc-gridware.atlassian.net/browse/CS-2694) Admin guide GPU chapter: prolog/epilog example uses invalid [host@path] syntax and omits the required root@ user prefix
- [CS-2696](https://hpc-gridware.atlassian.net/browse/CS-2696) testsuite: a version range naming one version per release branch is evaluated as the first version only
- [CS-2739](https://hpc-gridware.atlassian.net/browse/CS-2739) A resource quota limit on a non consumable complex rejects every parallel job that requests the complex
- [CS-2741](https://hpc-gridware.atlassian.net/browse/CS-2741) A character class containing a comma or a space in a resource request is split into two requests
- [CS-2768](https://hpc-gridware.atlassian.net/browse/CS-2768) testsuite: leftover systemd job slice check builds invalid unit names for tightly integrated jobs
- [CS-2791](https://hpc-gridware.atlassian.net/browse/CS-2791) Running a Python JSV writes a __pycache__ directory into $SGE_ROOT/util/resources/jsv

### Improvement

- [CS-2656](https://hpc-gridware.atlassian.net/browse/CS-2656) One tool chain definition for every build host in cmake/Toolchain.cmake
- [CS-2663](https://hpc-gridware.atlassian.net/browse/CS-2663) Qontrol: Provide the MCP server documentation with GCS release
- [CS-2717](https://hpc-gridware.atlassian.net/browse/CS-2717) testsuite needs to ensure consistent timezone setup over all hosts
- [CS-2784](https://hpc-gridware.atlassian.net/browse/CS-2784) Add SBOM to qgpu

### Task

- [CS-2674](https://hpc-gridware.atlassian.net/browse/CS-2674) qgpu: close documentation gaps in the GPU admin guide chapter (prolog/epilog user, accounting mode, device isolation, global config)

## v9.1.5

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-2421](https://hpc-gridware.atlassian.net/browse/CS-2421) Qontrol: Improve Edit Calendar description and add live-preview
- [CS-2423](https://hpc-gridware.atlassian.net/browse/CS-2423) Qontrol: Load sensors should be configurable from templates
- [CS-2428](https://hpc-gridware.atlassian.net/browse/CS-2428) Qontrol: Some env variables used as argument replacements are not active
- [CS-2429](https://hpc-gridware.atlassian.net/browse/CS-2429) Qontrol: JSV scripts needs to be editable and installable from templates
- [CS-2433](https://hpc-gridware.atlassian.net/browse/CS-2433) Qontrol: DBWriter log file viewer displays unknown log levels
- [CS-2439](https://hpc-gridware.atlassian.net/browse/CS-2439) Qontrol needs a dark mode
- [CS-2505](https://hpc-gridware.atlassian.net/browse/CS-2505) Qontrol: Allow remote cluster registration using qontrol-agent
- [CS-2506](https://hpc-gridware.atlassian.net/browse/CS-2506) Qontrol: Add favicon
- [CS-2511](https://hpc-gridware.atlassian.net/browse/CS-2511) Qontrol: update internal API, adapt to serialized extra_fields and ErrNoModification
- [CS-2528](https://hpc-gridware.atlassian.net/browse/CS-2528) Qontrol: Remove the requirement to have a local cluster available
- [CS-2534](https://hpc-gridware.atlassian.net/browse/CS-2534) Qontrol: Provide a helm chart for deploying on Kubernetes
- [CS-2553](https://hpc-gridware.atlassian.net/browse/CS-2553) Qontrol: Provide a Dockerfile for qontrol for running in Kubernetes
- [CS-2629](https://hpc-gridware.atlassian.net/browse/CS-2629) qontrol: execd_params editor never ticks its switches and cannot express false
- [CS-2630](https://hpc-gridware.atlassian.net/browse/CS-2630) Provide Qontrol Dockerfile and helm chart under "util/container/qontrol/"
- [CS-2638](https://hpc-gridware.atlassian.net/browse/CS-2638) Qontrol: version gating asks the central server, not the selected cluster

### [CS-1336](https://hpc-gridware.atlassian.net/browse/CS-1336) Add RSMAP features and combine with binding

- [CS-1338](https://hpc-gridware.atlassian.net/browse/CS-1338) Add infrastructure to add RSMAP characteristics to RSMAP devices
- [CS-2462](https://hpc-gridware.atlassian.net/browse/CS-2462) Use the "devices" RSMAP characteristic for device isolation

### [CS-1626](https://hpc-gridware.atlassian.net/browse/CS-1626) CRA Part1: Compliance Foundation

- [CS-1639](https://hpc-gridware.atlassian.net/browse/CS-1639) Document authentication and authorization model

### [CS-217](https://hpc-gridware.atlassian.net/browse/CS-217) Provide an observability solution so that GCS can be integrated in any ops/management dashboards

- [CS-1027](https://hpc-gridware.atlassian.net/browse/CS-1027) qtelemetry dashboards should filter "global" hostname
- [CS-1032](https://hpc-gridware.atlassian.net/browse/CS-1032) As an admin I want to monitor specific jobs with qtelemetry to better understand their behaviour

### [CS-2441](https://hpc-gridware.atlassian.net/browse/CS-2441) event master / client cleanup, improvements and issues

- [CS-2454](https://hpc-gridware.atlassian.net/browse/CS-2454) remove dead code for event client flush_delay / env variable SGE_JAPI_FLUSH_DELAY_RATE
- [CS-2510](https://hpc-gridware.atlassian.net/browse/CS-2510) modifying the event delivery interval flushes all events

### [CS-2442](https://hpc-gridware.atlassian.net/browse/CS-2442) timed event thread cleanup, improvements and issues

- [CS-971](https://hpc-gridware.atlassian.net/browse/CS-971) reporting_trigger flushing reporting data in the configured flush_time interval is called twice per interval

### [CS-2578](https://hpc-gridware.atlassian.net/browse/CS-2578) Allow to submit jobs from Kubernetes pods

- [CS-2607](https://hpc-gridware.atlassian.net/browse/CS-2607) create a testsuite test reproducing the described issues
- [CS-2608](https://hpc-gridware.atlassian.net/browse/CS-2608) add qmaster_params ALLOW_ANY_SUBMITHOSTS
- [CS-2609](https://hpc-gridware.atlassian.net/browse/CS-2609) add communication_params to bootstrap file
- [CS-2610](https://hpc-gridware.atlassian.net/browse/CS-2610) add communication_params address_from_hostname
- [CS-2611](https://hpc-gridware.atlassian.net/browse/CS-2611) add communication_params trust_client_hostname
- [CS-2613](https://hpc-gridware.atlassian.net/browse/CS-2613) document the new parameters and correct the affected guide text
- [CS-2627](https://hpc-gridware.atlassian.net/browse/CS-2627) qontrol: add qmaster_params ALLOW_ANY_SUBMITHOSTS
- [CS-2628](https://hpc-gridware.atlassian.net/browse/CS-2628) Qontrol: add editing of bootstrap file attribute communication_params

### [CS-335](https://hpc-gridware.atlassian.net/browse/CS-335) dbwriter: bring-up and stabilization

- [CS-2426](https://hpc-gridware.atlassian.net/browse/CS-2426) dbwriter: inst_dbwriter and the dbwriter.conf template lack the SEVERE debug level
- [CS-2427](https://hpc-gridware.atlassian.net/browse/CS-2427) installation guide is missing the section header for dbwriter
- [CS-2430](https://hpc-gridware.atlassian.net/browse/CS-2430) admin guide should explain the dbwriter.log file format

### [CS-822](https://hpc-gridware.atlassian.net/browse/CS-822) Provide Support for AI Workloads

- [CS-2435](https://hpc-gridware.atlassian.net/browse/CS-2435) Qontrol: Add MCP tools for reading daemon log files
- [CS-2436](https://hpc-gridware.atlassian.net/browse/CS-2436) Qontrol: Add MCP tools for reading cluster config files (prologs, load sensors, JSV, ...)
- [CS-2626](https://hpc-gridware.atlassian.net/browse/CS-2626)  Qontrol MCP: paginate + filter accounting history for programmatic consumers

### Bug

- [CS-1461](https://hpc-gridware.atlassian.net/browse/CS-1461) load threshold on a consumable: parallel jobs and ARs rejected without a reason
- [CS-1967](https://hpc-gridware.atlassian.net/browse/CS-1967) A testsuite setup installed from product packages does not install the drmaaj package
- [CS-2375](https://hpc-gridware.atlassian.net/browse/CS-2375) commlib: TCP listen backlog hardcoded to 5 - connection bursts overflow the accept queue (qrsh -inherit task delivery fails with "can't find connection")
- [CS-2412](https://hpc-gridware.atlassian.net/browse/CS-2412) qontrol: Add reporting_params sync_write
- [CS-2422](https://hpc-gridware.atlassian.net/browse/CS-2422) testsuite: get_standard_job_info() truncates queue names
- [CS-2425](https://hpc-gridware.atlassian.net/browse/CS-2425) testsuite: Remove all init_level functions from tests
- [CS-2449](https://hpc-gridware.atlassian.net/browse/CS-2449) testsuite: resource_quota_dynamic_limit cleanup times out on high-core hosts (hardcoded wait_for_end_of_all_jobs 20)
- [CS-2464](https://hpc-gridware.atlassian.net/browse/CS-2464) qmaster logs misleading ERRORs at startup: "event client not properly initialized" for events that are simply not subscribed
- [CS-2477](https://hpc-gridware.atlassian.net/browse/CS-2477) Build fails on Ubuntu 26.04 with gcc 15: qmake bsd_signal and -Werror=unused-result on setuid/seteuid/setgid
- [CS-2485](https://hpc-gridware.atlassian.net/browse/CS-2485) id and groups fail inside jobs because the gid_range group has no name
- [CS-2487](https://hpc-gridware.atlassian.net/browse/CS-2487) TLS: side-by-side upgrade breaks because private key and certificate paths do not identify the installation
- [CS-2488](https://hpc-gridware.atlassian.net/browse/CS-2488) Backup does not include the TLS certificates, restore leaves the cluster without them
- [CS-2494](https://hpc-gridware.atlassian.net/browse/CS-2494) functional/usage/io: accounting comparison is unsatisfiable for small io values (qacct prints 3 decimals, tolerance is relative)
- [CS-2495](https://hpc-gridware.atlassian.net/browse/CS-2495) execd loses track of running jobs: no wallclock usage, no h_rt enforcement, no deleted_by
- [CS-2516](https://hpc-gridware.atlassian.net/browse/CS-2516) testsuite breaks order of global config entries
- [CS-2527](https://hpc-gridware.atlassian.net/browse/CS-2527) sge_qmaster installation with postgres spooling fails if root has no write permissions on the SGE_ROOT filesystem
- [CS-2540](https://hpc-gridware.atlassian.net/browse/CS-2540) inst_sge -start-all without settings file sourced prints garbled error message
- [CS-2541](https://hpc-gridware.atlassian.net/browse/CS-2541) inst_sge -start-all doesn't use systemd for starting up the cluster
- [CS-2543](https://hpc-gridware.atlassian.net/browse/CS-2543) inst_sge -um removes spooling_params with rm -rf regardless of the spooling method
- [CS-2549](https://hpc-gridware.atlassian.net/browse/CS-2549) testsuite: In tests ending jobs with shutdown sge_execd need to wait for systemd job slice to vanish
- [CS-2561](https://hpc-gridware.atlassian.net/browse/CS-2561) qtelemetry: filesystem metrics overstate size by up to 256x where f_bsize differs from f_frsize
- [CS-2562](https://hpc-gridware.atlassian.net/browse/CS-2562) testsuite messages file check prevents installation of older versions
- [CS-2566](https://hpc-gridware.atlassian.net/browse/CS-2566) sge_conf.5: parameter descriptions are duplicated
- [CS-2567](https://hpc-gridware.atlassian.net/browse/CS-2567) sge_conf.5 in 9.1.x documents 9.2-only finished-job retention parameters
- [CS-2569](https://hpc-gridware.atlassian.net/browse/CS-2569) Administrator Guide appendices are not the last chapter
- [CS-2593](https://hpc-gridware.atlassian.net/browse/CS-2593) JSONL reporting: final acct record of a long running job repeats the total usage instead of the delta since the last intermediate record
- [CS-2601](https://hpc-gridware.atlassian.net/browse/CS-2601) qtelemetry: host arch and topology labels split every host metric into a live and a stale series
- [CS-2614](https://hpc-gridware.atlassian.net/browse/CS-2614) in the sge_bootstrap.5 man page the list of security_modes is formatted incorrectly
- [CS-2616](https://hpc-gridware.atlassian.net/browse/CS-2616) JSONL acct record: wallclock is summed over the pe tasks of an accounting_summary parallel environment
- [CS-2619](https://hpc-gridware.atlassian.net/browse/CS-2619) scheduler_threads 0 in the bootstrap file does not switch the scheduler off
- [CS-2631](https://hpc-gridware.atlassian.net/browse/CS-2631) testsuite: inst_sge_upd test failed with local berkeleydb spooling
- [CS-2632](https://hpc-gridware.atlassian.net/browse/CS-2632) Job exit_status recorded as 0 in accounting when the PE has control_slaves TRUE and the job didn't run any tasks
- [CS-2633](https://hpc-gridware.atlassian.net/browse/CS-2633) qmaster listener evaluates permissions on the data store without holding its read lock
- [CS-2636](https://hpc-gridware.atlassian.net/browse/CS-2636) testsuite: a failing installation makes installer_reinstall_fresh_cluster recurse without bound
- [CS-2637](https://hpc-gridware.atlassian.net/browse/CS-2637) testsuite installation would hang in question for SGE_ROOT if started without SGE_ROOT env var set
- [CS-2640](https://hpc-gridware.atlassian.net/browse/CS-2640) component_ts0_data is destroyed once per loaded module: double free of the auth_info strings at shutdown
- [CS-2641](https://hpc-gridware.atlassian.net/browse/CS-2641) RequestLimits::parse_from_config() caches the gdi_request_limits string in an unguarded static: double free between listener threads
- [CS-2644](https://hpc-gridware.atlassian.net/browse/CS-2644) qconf -as/-ah exit 0 when the host is already in the list, while -am/-ao exit 1 for the same kind of error
- [CS-2652](https://hpc-gridware.atlassian.net/browse/CS-2652) inst_sge -upd: SGE_ROOT write test runs as user root and loops endlessly when root has no write permission

### Improvement

- [CS-2445](https://hpc-gridware.atlassian.net/browse/CS-2445) Installation Guide: Clarify the handling of remote hosts (execution and shadow master hosts)
- [CS-2466](https://hpc-gridware.atlassian.net/browse/CS-2466) Qontrol: define and initialize a complex resource in one step
- [CS-2479](https://hpc-gridware.atlassian.net/browse/CS-2479) Add settings for filedescriptor limit to systemd unit files
- [CS-2480](https://hpc-gridware.atlassian.net/browse/CS-2480) Document how the default max_dyn_ec limit is determined.
- [CS-2489](https://hpc-gridware.atlassian.net/browse/CS-2489) Installer tests: dissolve the dependency group and split upgrade_config per minor release
- [CS-2501](https://hpc-gridware.atlassian.net/browse/CS-2501) go-clusterscheduler: Validate CLI arguments to qconf and sibling wrappers to prevent argument injection
- [CS-2518](https://hpc-gridware.atlassian.net/browse/CS-2518) global/host configuration should be output in a defined order
- [CS-2522](https://hpc-gridware.atlassian.net/browse/CS-2522) testsuite: For postgres spooling automatically create a unique database per cluster
- [CS-2546](https://hpc-gridware.atlassian.net/browse/CS-2546) testsuite: report the number of runs when running a test endlessly (menu item 13)
- [CS-2571](https://hpc-gridware.atlassian.net/browse/CS-2571) testsuite: use fast_add (qconf -Aconf/Mconf) once CS-2518 is fixed
- [CS-2615](https://hpc-gridware.atlassian.net/browse/CS-2615) test that the bootstrap file is parsed correctly
- [CS-2639](https://hpc-gridware.atlassian.net/browse/CS-2639) Build option for the thread sanitizer (ENABLE_TSAN), mutually exclusive with ENABLE_SANITIZERS
- [CS-2643](https://hpc-gridware.atlassian.net/browse/CS-2643) Make a sanitizer-built cluster installable by the testsuite: TSAN exit code, and a raisable qmaster startup wait

### New Feature

- [CS-2535](https://hpc-gridware.atlassian.net/browse/CS-2535) qtelemetry: Support running on execd hosts
- [CS-2542](https://hpc-gridware.atlassian.net/browse/CS-2542) qtelemetry: Per-job on-host telemetry in execution host mode
- [CS-2547](https://hpc-gridware.atlassian.net/browse/CS-2547) qtelemetry: Update Grafana Dashboard on Grafana Cloud to contain execd data
- [CS-2563](https://hpc-gridware.atlassian.net/browse/CS-2563) qtelemetry: Provide an example dashboard for execution host metrics at Grafana Cloud

### Task

- [CS-2602](https://hpc-gridware.atlassian.net/browse/CS-2602) qtelemetry: Update man page to version 9.1.5
- [CS-2603](https://hpc-gridware.atlassian.net/browse/CS-2603) qtelemetry: Update Admin Guide to include qtelemetry 9.1.5 changes
- [CS-2642](https://hpc-gridware.atlassian.net/browse/CS-2642) First thread-sanitizer testsuite check (sanitizer/tsan_listener_ds_race) and the pattern for further ones

## v9.1.4

### [CS-1105](https://hpc-gridware.atlassian.net/browse/CS-1105) Go API Interface Updates

- [CS-2416](https://hpc-gridware.atlassian.net/browse/CS-2416) go-clusterscheduler: Unknown parameters lost or breaking qconf Add/Modify for PE and calendar
- [CS-2417](https://hpc-gridware.atlassian.net/browse/CS-2417) go-clusterscheduler: Calendar year/week values with multiple ranges truncated on read

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-2377](https://hpc-gridware.atlassian.net/browse/CS-2377) Qontrol: Add log file tracing support
- [CS-2407](https://hpc-gridware.atlassian.net/browse/CS-2407) Qontrol: Add --config-dir: dedicated writable config directory for admin-managed files (scripts, loadsensors, license-manager)
- [CS-2409](https://hpc-gridware.atlassian.net/browse/CS-2409) Provide a quick-start guide for Qontrol
- [CS-2413](https://hpc-gridware.atlassian.net/browse/CS-2413) Qontrol should not load artifacts (icons etc.) from external sources
- [CS-2414](https://hpc-gridware.atlassian.net/browse/CS-2414) Qontrol: Allow to add calendars from templates
- [CS-2419](https://hpc-gridware.atlassian.net/browse/CS-2419) Create-from-template driven by config-dir templates (PE, Calendar, Config Files)
- [CS-2420](https://hpc-gridware.atlassian.net/browse/CS-2420) Qontrol: Duplicate PE/calendar creation returned 500 or silently overwrote

### [CS-335](https://hpc-gridware.atlassian.net/browse/CS-335) dbwriter: bring-up and stabilization

- [CS-1266](https://hpc-gridware.atlassian.net/browse/CS-1266) make dbwriter handle the custom usage values in accounting records

### Bug

- [CS-2340](https://hpc-gridware.atlassian.net/browse/CS-2340) event_master build_subscription(): unbounded client EVS_id indexes fixed sub_array (OOB heap write)
- [CS-2341](https://hpc-gridware.atlassian.net/browse/CS-2341) cull getByteArray(): NULL-deref on unset PACK_string crashes qmaster (remote DoS)
- [CS-2342](https://hpc-gridware.atlassian.net/browse/CS-2342) cull unpackstr(): out-of-bounds read (reads before bounds check) on crafted network buffer
- [CS-2343](https://hpc-gridware.atlassian.net/browse/CS-2343) commlib cl_xml_parse_version: pre-auth OOB write via unsigned underflow on crafted version attribute
- [CS-2346](https://hpc-gridware.atlassian.net/browse/CS-2346) component_parse_auth_info: unbounded pre-auth allocation from client-supplied supplementary-group count
- [CS-2347](https://hpc-gridware.atlassian.net/browse/CS-2347) shepherd IJS: heap over-read via strlen/sscanf on non-NUL-terminated wire buffer (SETTINGS_CTRL_MSG, reconnect ACCEPT)
- [CS-2348](https://hpc-gridware.atlassian.net/browse/CS-2348) qquota controller: crash on malformed server-supplied RQS limit value (std::stoul) and RUE key (wild pointer)
- [CS-2349](https://hpc-gridware.atlassian.net/browse/CS-2349) Off-by-one stack buffer overflow in ulong_parse_date_time_from_string (date/time parse)
- [CS-2350](https://hpc-gridware.atlassian.net/browse/CS-2350) NULL deref / reachable assert in var_list_parse_from_string on all-delimiter variable token
- [CS-2353](https://hpc-gridware.atlassian.net/browse/CS-2353) sge_afs_extend_token: unbounded strcpy into err_str ignores err_str_size (latent)
- [CS-2354](https://hpc-gridware.atlassian.net/browse/CS-2354) Format-string vulnerability in sge_tmpnam via TMPDIR (sge_dstring_sprintf)
- [CS-2392](https://hpc-gridware.atlassian.net/browse/CS-2392) license-manager: fix lm-loadsensor.sh quote bugs, stale deployment-guide env names, and doc/runtime contract gaps (R7)
- [CS-2403](https://hpc-gridware.atlassian.net/browse/CS-2403) qrsh/qlogin: builtin-IJS background job stuck as "Stopped (tty input)" (SIGTTIN on background stdin read; also SIGTTOU in raw mode)
- [CS-2404](https://hpc-gridware.atlassian.net/browse/CS-2404) DRMAA: -hard -q from native spec is unioned with sge_request default instead of overriding it
- [CS-2406](https://hpc-gridware.atlassian.net/browse/CS-2406) qsub / DRMAA: sge_request -q entries survive a command-line / native-spec -q override
- [CS-2408](https://hpc-gridware.atlassian.net/browse/CS-2408) message from the communication library are sometimes truncated, e.g., "can't send response for this message id - protoco"
- [CS-2410](https://hpc-gridware.atlassian.net/browse/CS-2410) qacct sometimes reports unreasonably high values for cpu and maxrss (UINT64_MAX-as-double) on systemd hosts

### Improvement

- [CS-2385](https://hpc-gridware.atlassian.net/browse/CS-2385) Qontrol: Add support for configuring license-manager
- [CS-2387](https://hpc-gridware.atlassian.net/browse/CS-2387) qstat -f should display np_load_avg instead of load_avg
- [CS-2391](https://hpc-gridware.atlassian.net/browse/CS-2391) license-manager: tolerant YAML decoding and schemaVersion key for GUI forward compatibility (R3)
- [CS-2393](https://hpc-gridware.atlassian.net/browse/CS-2393) license-manager: log a config fingerprint at startup for restart verification (R6)
- [CS-2399](https://hpc-gridware.atlassian.net/browse/CS-2399) qgpu: Prolog and epilog commands should work with self-defined RSMAPs
- [CS-2402](https://hpc-gridware.atlassian.net/browse/CS-2402) qgpu should provide NVML support as fallback for load-sensor only
- [CS-2411](https://hpc-gridware.atlassian.net/browse/CS-2411) add option to reporting_params to write the reporting file synchronously

### New Feature

- [CS-2389](https://hpc-gridware.atlassian.net/browse/CS-2389) license-manager: add "version --json" with capabilities and supported env vars (R1)
- [CS-2390](https://hpc-gridware.atlassian.net/browse/CS-2390) license-manager: add "validate-config" subcommand with stable exit codes (R2)

## v9.1.3

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-1962](https://hpc-gridware.atlassian.net/browse/CS-1962) Edit dbwriter configuration and rules file in qontrol to simplify administration
- [CS-2214](https://hpc-gridware.atlassian.net/browse/CS-2214) Add "Configuration Files" section in Qontrol to manage GCS configuration files (prolog,epilog,bootstrap etc.)
- [CS-2261](https://hpc-gridware.atlassian.net/browse/CS-2261) Add port_range to qontrol
- [CS-2265](https://hpc-gridware.atlassian.net/browse/CS-2265) Improve forward compatibility in Qontrol to display unknown parameters in global / scheduler configuration
- [CS-2296](https://hpc-gridware.atlassian.net/browse/CS-2296) Associating a PE with a queue fails due to a missing if/match header
- [CS-2328](https://hpc-gridware.atlassian.net/browse/CS-2328) Qontrol: Assigning a Calendar to a queue fails with if/match tag
- [CS-2332](https://hpc-gridware.atlassian.net/browse/CS-2332) Qontrol: API Keys should be dynamically loaded when new keys are added

### [CS-335](https://hpc-gridware.atlassian.net/browse/CS-335) dbwriter: bring-up and stabilization

- [CS-2255](https://hpc-gridware.atlassian.net/browse/CS-2255) dbwriter installer should support an auto-install template file for simple installation
- [CS-2263](https://hpc-gridware.atlassian.net/browse/CS-2263) inst_dbwriter tries to systemctl start non-existent unit when user declines startup-script install if a leftover ocs<port>-dbwriter.service unit was present at the start of the run
- [CS-2319](https://hpc-gridware.atlassian.net/browse/CS-2319) dbwriter installation prints "./inst_dbwriter: 366: queryJavaDataModel: not found"
- [CS-2321](https://hpc-gridware.atlassian.net/browse/CS-2321) dbwriter installation on MySQL fails when there are multiple ARCo databases on one server being accessible by the same user
- [CS-2323](https://hpc-gridware.atlassian.net/browse/CS-2323) dbwriter installation fails when an existing dbwriter.conf file is loaded
- [CS-2325](https://hpc-gridware.atlassian.net/browse/CS-2325) add unit tests for dbwriter related shell functions
- [CS-2374](https://hpc-gridware.atlassian.net/browse/CS-2374) dbwriter discards reporting data when sge_checkpoint table has no row for ch_id=1

### [CS-822](https://hpc-gridware.atlassian.net/browse/CS-822) Provide Support for AI Workloads

- [CS-2335](https://hpc-gridware.atlassian.net/browse/CS-2335) Qontrol: MCP get_job_history hangs on large accounting logs
- [CS-2337](https://hpc-gridware.atlassian.net/browse/CS-2337) Add structured logging facility to MCP server

### Bug

- [CS-2258](https://hpc-gridware.atlassian.net/browse/CS-2258) sge_execd does not retry connecting to sge_qmaster when in TLS mode and sge_qmaster hostname is not resolvable
- [CS-2279](https://hpc-gridware.atlassian.net/browse/CS-2279) sge_qmaster can terminate due to TOCTOU race in ReportingFileWriter::flush()
- [CS-2317](https://hpc-gridware.atlassian.net/browse/CS-2317) sge_share_mon reports usage_time=0 for project-only nodes in the share tree
- [CS-2329](https://hpc-gridware.atlassian.net/browse/CS-2329) on a shadow host the shadowd/qmaster service is not registered with systemd
- [CS-2333](https://hpc-gridware.atlassian.net/browse/CS-2333) sge_peopen/sge_peopen_r drop UID without GID (missing setgid) — server JSV runs with gid=0 in root qmaster
- [CS-2351](https://hpc-gridware.atlassian.net/browse/CS-2351) testsuite does not install the systemd unit on shadow only host
- [CS-2357](https://hpc-gridware.atlassian.net/browse/CS-2357) On shadow-only hosts the qmaster systemd service (ocs<port>-qmaster.service) starts sge_shadowd successfully but then immediately stops it again
- [CS-2358](https://hpc-gridware.atlassian.net/browse/CS-2358) qrsh prints spurious "commlib error: can't bind socket" when a port_range candidate port is busy
- [CS-2363](https://hpc-gridware.atlassian.net/browse/CS-2363) after sgemaster -migrate the sge_qmaster process is not shown in systemctl status ocs-qmaster.service
- [CS-2369](https://hpc-gridware.atlassian.net/browse/CS-2369) upgrade procedure logs "infotext: too few arguments"
- [CS-2370](https://hpc-gridware.atlassian.net/browse/CS-2370) upgrade procedure logs "touch: cannot touch '/tmp/cs_2026-06-26_16:01:30/centry.tmp': Permission denied"
- [CS-2372](https://hpc-gridware.atlassian.net/browse/CS-2372) sge_execd logs INFO message "TLS certificate lifetime: 31536000s" when TLS is not enabled

### New Feature

- [CS-2260](https://hpc-gridware.atlassian.net/browse/CS-2260) Add a way that only licenses defined in alias file are added as GCS complexes
- [CS-2326](https://hpc-gridware.atlassian.net/browse/CS-2326) Add spooling to PostgreSQL

## v9.1.2

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-1969](https://hpc-gridware.atlassian.net/browse/CS-1969) Add copy / move operations in Qontrol Share Tree editor
- [CS-2069](https://hpc-gridware.atlassian.net/browse/CS-2069) qontrol: add ETag/If-Match optimistic concurrency to queue configurations
- [CS-2070](https://hpc-gridware.atlassian.net/browse/CS-2070) qontrol: add ETag/If-Match optimistic concurrency to global configuration (version-aware)
- [CS-2071](https://hpc-gridware.atlassian.net/browse/CS-2071) qontrol: add ETag/If-Match optimistic concurrency to scheduler configuration
- [CS-2072](https://hpc-gridware.atlassian.net/browse/CS-2072) qontrol: add ETag/If-Match optimistic concurrency to resource quota sets

### [CS-1575](https://hpc-gridware.atlassian.net/browse/CS-1575) improvements and fixes to encryption of messages between commands and daemons

- [CS-1858](https://hpc-gridware.atlassian.net/browse/CS-1858) with TLS encryption enabled profiling messages sometimes start with some binary data

### [CS-174](https://hpc-gridware.atlassian.net/browse/CS-174) add wallclock, rss, maxrss to job usage

- [CS-184](https://hpc-gridware.atlassian.net/browse/CS-184) add wallclock time, rss and maxrss to dbwriter

### [CS-1986](https://hpc-gridware.atlassian.net/browse/CS-1986) Add additional missing information to the dbwriter database.

- [CS-2147](https://hpc-gridware.atlassian.net/browse/CS-2147) Add all usage values which are available in qacct to the dbwriter sge_job_usage table

### [CS-2159](https://hpc-gridware.atlassian.net/browse/CS-2159) IJS — documentation and test-coverage improvements

- [CS-2165](https://hpc-gridware.atlassian.net/browse/CS-2165) Re-enable qrsh -pty + stdin-redirect test scenarios (CS-1759 follow-up)

### [CS-335](https://hpc-gridware.atlassian.net/browse/CS-335) dbwriter: bring-up and stabilization

- [CS-1334](https://hpc-gridware.atlassian.net/browse/CS-1334) add online usage to the dbwriter database
- [CS-1948](https://hpc-gridware.atlassian.net/browse/CS-1948) dbwriter creates daily derived values of the current day at startup
- [CS-1983](https://hpc-gridware.atlassian.net/browse/CS-1983) Make dbwriter work with current Java versions
- [CS-1984](https://hpc-gridware.atlassian.net/browse/CS-1984) In dbwriter the fields for job_number, task_number and ar_number cannot hold ids > 2³¹
- [CS-2009](https://hpc-gridware.atlassian.net/browse/CS-2009) dbwriter duplicates records in the sge_job_requests table due to intermediate accounting records
- [CS-2015](https://hpc-gridware.atlassian.net/browse/CS-2015) replace deprecated boxed type instantiation in dbwriter by factory methods
- [CS-2055](https://hpc-gridware.atlassian.net/browse/CS-2055) remove code from dbwriter handling the (no longer existing) statistics file
- [CS-2065](https://hpc-gridware.atlassian.net/browse/CS-2065) With the mysql JDBC sgedbwriter logs an info message
- [CS-2067](https://hpc-gridware.atlassian.net/browse/CS-2067) Document how dbwriter is updated
- [CS-2215](https://hpc-gridware.atlassian.net/browse/CS-2215) dbwriter JobManager calls usageManager.setParentManager twice, never sets requestManager's parent
- [CS-2227](https://hpc-gridware.atlassian.net/browse/CS-2227) dbwriter: package as a single shaded uber-jar for safe patch delivery
- [CS-2244](https://hpc-gridware.atlassian.net/browse/CS-2244) dbwriter: online_usage records create orphaned sparse sge_job rows for PE tasks
- [CS-2245](https://hpc-gridware.atlassian.net/browse/CS-2245) JSONL ar_acct record omits ar_number, so dbwriter never fills sge_ar_usage
- [CS-2247](https://hpc-gridware.atlassian.net/browse/CS-2247) dbwriter: logs AdvanceReservationResource.splitError when running advance reservations
- [CS-2249](https://hpc-gridware.atlassian.net/browse/CS-2249) JSONL reporting omits pe_taskid sentinel "NONE" for non-PE jobs
- [CS-338](https://hpc-gridware.atlassian.net/browse/CS-338) make dbwriter process the json format

### [CS-822](https://hpc-gridware.atlassian.net/browse/CS-822) Provide Support for AI Workloads

- [CS-2209](https://hpc-gridware.atlassian.net/browse/CS-2209) Add host resource overview to cli qontrol mcp server

### Bug

- [CS-1385](https://hpc-gridware.atlassian.net/browse/CS-1385) sharetree usage booking is storing too much data in user/project objects
- [CS-1597](https://hpc-gridware.atlassian.net/browse/CS-1597) only static load values shall be written to spooling
- [CS-1759](https://hpc-gridware.atlassian.net/browse/CS-1759) qrsh -pty yes fails when characters are sent to stdin at startup time
- [CS-1963](https://hpc-gridware.atlassian.net/browse/CS-1963) testsuite tests calling qrsh -inherit fail in a setup with TLS encryption and long host names
- [CS-1964](https://hpc-gridware.atlassian.net/browse/CS-1964) commlib error messages in a TLS setup can contain "(null)"
- [CS-2068](https://hpc-gridware.atlassian.net/browse/CS-2068) testsuite dbwriter build as part of a full product build sometimes fails as it uses the wrong Java version
- [CS-2111](https://hpc-gridware.atlassian.net/browse/CS-2111) qlogin / qrsh without command: 100% CPU in idle builtin IJS session
- [CS-2157](https://hpc-gridware.atlassian.net/browse/CS-2157) Requests are rejected when hostname resolving is not consistent regarding short vs. long host names
- [CS-2228](https://hpc-gridware.atlassian.net/browse/CS-2228) jdrmaa build on CentOS 8 creates jdrmaa.jar instead of jdrmaa-1.0.jar
- [CS-2230](https://hpc-gridware.atlassian.net/browse/CS-2230) qrsh client tty_to_commlib spins at 100% CPU due to undrained wakeup pipe
- [CS-2231](https://hpc-gridware.atlassian.net/browse/CS-2231) sge_shepherd spins at 100% CPU after PTY POLLHUP in non-builtin IJS mode (GH #81)
- [CS-2243](https://hpc-gridware.atlassian.net/browse/CS-2243) testsuite framework function wait_for_end_of_all_jobs only waits for jobs of the testsuite user

### Improvement

- [CS-1333](https://hpc-gridware.atlassian.net/browse/CS-1333) add reporting of online usage to reporting file
- [CS-1955](https://hpc-gridware.atlassian.net/browse/CS-1955) commlib resolving error message(s) should contain all available information
- [CS-1968](https://hpc-gridware.atlassian.net/browse/CS-1968) remove logging "Got telnet client name from global/local config: builtin" from qlogin client output
- [CS-1970](https://hpc-gridware.atlassian.net/browse/CS-1970) in scheduler use pre-parsed allocation rules where possible
- [CS-1985](https://hpc-gridware.atlassian.net/browse/CS-1985) In accounting records add the information who deleted a job.
- [CS-2014](https://hpc-gridware.atlassian.net/browse/CS-2014) normalize requests in the job category
- [CS-2216](https://hpc-gridware.atlassian.net/browse/CS-2216) dbwriter: unify RecordManager construction for JobManager sub-managers
- [CS-2254](https://hpc-gridware.atlassian.net/browse/CS-2254) Harden MCP analysis tools: efficiency, pattern truncation, rolling windows, ctx cancellation

### New Feature

- [CS-2013](https://hpc-gridware.atlassian.net/browse/CS-2013) Add port_range to global configuration to restrict ephemeral ports for GCS/OCS commands
- [CS-2146](https://hpc-gridware.atlassian.net/browse/CS-2146) qacct should not print keys (like submit cmd) without values when old accounting file is used
- [CS-2251](https://hpc-gridware.atlassian.net/browse/CS-2251) Add pending_tasks to qstat -j output for better array job tasks insights

## v9.1.1

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-1857](https://hpc-gridware.atlassian.net/browse/CS-1857) Add sharetree support to Qontrol
- [CS-1886](https://hpc-gridware.atlassian.net/browse/CS-1886) Add operations JSONL operations log history to Qontrol interface to track changes done with UI
- [CS-1933](https://hpc-gridware.atlassian.net/browse/CS-1933) Add MCP server to Qontrol to provide tools for read only cluster analysis

### [CS-217](https://hpc-gridware.atlassian.net/browse/CS-217) Provide an observability solution so that GCS can be integrated in any ops/management dashboards

- [CS-1864](https://hpc-gridware.atlassian.net/browse/CS-1864) Improve qtelemetry section in Admin Guide

### [CS-335](https://hpc-gridware.atlassian.net/browse/CS-335) dbwriter: bring-up and stabilization

- [CS-1489](https://hpc-gridware.atlassian.net/browse/CS-1489) test dbwriter with MySQL
- [CS-1924](https://hpc-gridware.atlassian.net/browse/CS-1924) run dbwriter as systemd services
- [CS-1940](https://hpc-gridware.atlassian.net/browse/CS-1940) dbwriter reports an error when parsing accounting records around midnight
- [CS-1943](https://hpc-gridware.atlassian.net/browse/CS-1943) dbwriter doesn't create the daily derived d_jobs_finished values for hosts
- [CS-1949](https://hpc-gridware.atlassian.net/browse/CS-1949) inst_dbwriter prints "Welcome to the @@GRID_ENGINE_NAME@@ ARCo dbwriter module installation"
- [CS-1950](https://hpc-gridware.atlassian.net/browse/CS-1950) inst_dbwriter is not executable
- [CS-336](https://hpc-gridware.atlassian.net/browse/CS-336) provide a Maven build for dbwriter

### [CS-767](https://hpc-gridware.atlassian.net/browse/CS-767) provide means to run performance tests on cloud resources

- [CS-1869](https://hpc-gridware.atlassian.net/browse/CS-1869) make sure that throughput test results can be re-read and reports can be re-generated
- [CS-1870](https://hpc-gridware.atlassian.net/browse/CS-1870) make testsuite create an overview page comparing and linking multiple performance test results
- [CS-1875](https://hpc-gridware.atlassian.net/browse/CS-1875) speed up testsuite cluster shutdown

### Bug

- [CS-1812](https://hpc-gridware.atlassian.net/browse/CS-1812) remove dbwriter logging "0 lines marked as erroneous, these will be skipped"
- [CS-1834](https://hpc-gridware.atlassian.net/browse/CS-1834) PE round robin allocation rule does not respect the masterq and scope switch
- [CS-1850](https://hpc-gridware.atlassian.net/browse/CS-1850) if master and slave queue requests are overlapping slave tasks can be scheduled to queue instances which do not match the slave queue request
- [CS-1859](https://hpc-gridware.atlassian.net/browse/CS-1859) with profiling enabled qmaster messages file contains empty lines
- [CS-1861](https://hpc-gridware.atlassian.net/browse/CS-1861) Munge installation in the GCP deployment seems to be incomplete
- [CS-1863](https://hpc-gridware.atlassian.net/browse/CS-1863) GDI multi call (as done by cetrain client apps) can cause core of client application
- [CS-1867](https://hpc-gridware.atlassian.net/browse/CS-1867) qtelemetry fails parsing qhost
- [CS-1871](https://hpc-gridware.atlassian.net/browse/CS-1871) testsuite framework function ge_has_feature sometimes returns an incorrect result
- [CS-1872](https://hpc-gridware.atlassian.net/browse/CS-1872) Malformed qstat -j output for job arrays
- [CS-1894](https://hpc-gridware.atlassian.net/browse/CS-1894) Runtime crash due to mixed compiler/runtime libraries when using non-system toolchain (xlx-amd64)
- [CS-1904](https://hpc-gridware.atlassian.net/browse/CS-1904) loadcheck shows product name as OGE
- [CS-1905](https://hpc-gridware.atlassian.net/browse/CS-1905) Zombie jobs are not displayed
- [CS-1922](https://hpc-gridware.atlassian.net/browse/CS-1922) shepherd_cmd does not work with qrsh jobs

### Improvement

- [CS-1176](https://hpc-gridware.atlassian.net/browse/CS-1176) Installation on xlx-amd64 fails due to core of qping
- [CS-1860](https://hpc-gridware.atlassian.net/browse/CS-1860) remove extra string copy operation in logging to messages files
- [CS-1887](https://hpc-gridware.atlassian.net/browse/CS-1887) Add support for linux kernel release 7.*
- [CS-1893](https://hpc-gridware.atlassian.net/browse/CS-1893) testsuite test tight_integration shall ignore non test related warning messages
- [CS-1918](https://hpc-gridware.atlassian.net/browse/CS-1918) Improve logging of lmstat requests in license-manager for better traceability
- [CS-1919](https://hpc-gridware.atlassian.net/browse/CS-1919) Make license-manager lmstat data caching timeout configurable
- [CS-1923](https://hpc-gridware.atlassian.net/browse/CS-1923) qgpu requires a flag which influences CUDA_VISIBLE_DEVICES numbering scheme for device isolation
- [CS-1928](https://hpc-gridware.atlassian.net/browse/CS-1928) Provide an example of enforcing GPU device isolation using a shepherd wrapper script
- [CS-1960](https://hpc-gridware.atlassian.net/browse/CS-1960) Add license aliasing / pooling feature description to admin guide
- [CS-1961](https://hpc-gridware.atlassian.net/browse/CS-1961) Add license aliasing / pooling feature description to man page
- [CS-612](https://hpc-gridware.atlassian.net/browse/CS-612) allow to overwrite the PE allocation rule on the submission command line

### New Feature

- [CS-1900](https://hpc-gridware.atlassian.net/browse/CS-1900) Add license feature aggregation supporting multiple license servers to license-manager
- [CS-1917](https://hpc-gridware.atlassian.net/browse/CS-1917) license-manager should have a configurable timeout for individual license server requests

### Task

- [CS-1878](https://hpc-gridware.atlassian.net/browse/CS-1878) in testsuite reports containing tables allow to set the background color per individual cell
- [CS-1954](https://hpc-gridware.atlassian.net/browse/CS-1954) Add management of single users to User Management in Qontrol

## v9.1.0

### [CS-1105](https://hpc-gridware.atlassian.net/browse/CS-1105) Go API Interface Updates

- [CS-1106](https://hpc-gridware.atlassian.net/browse/CS-1106) Go Interface: Add gdi_request_limits from global config in qconf v91 types
- [CS-1109](https://hpc-gridware.atlassian.net/browse/CS-1109) Go Interface: Add mail_tag from global conf
- [CS-1113](https://hpc-gridware.atlassian.net/browse/CS-1113) Go Interface: Consider fix CS-761 for v9.1

### [CS-1129](https://hpc-gridware.atlassian.net/browse/CS-1129) Provide a UI for a modern qmon replacement for cluster configuration

- [CS-1149](https://hpc-gridware.atlassian.net/browse/CS-1149) Add basic support for certificates in the UI backend to encrypt traffic
- [CS-1203](https://hpc-gridware.atlassian.net/browse/CS-1203) Fully implement "Add Host Group" in Host Management in qcontrol
- [CS-1206](https://hpc-gridware.atlassian.net/browse/CS-1206) Delete User Set configuration confirmation modal displays text twice
- [CS-1829](https://hpc-gridware.atlassian.net/browse/CS-1829) Add "Clone" functionality for queues, PEs, user sets, projects, quotas and calendars in Qontrol
- [CS-1833](https://hpc-gridware.atlassian.net/browse/CS-1833) In complex configuration in qontrol an exclusive consumable for a bool can not be selected

### [CS-1388](https://hpc-gridware.atlassian.net/browse/CS-1388) improvements and fixes to systemd and cgroups integration

- [CS-1753](https://hpc-gridware.atlassian.net/browse/CS-1753) side-by-side installation creates incorrect files for systemd

### [CS-1550](https://hpc-gridware.atlassian.net/browse/CS-1550) Scheduler Binding Improvements

- [CS-106](https://hpc-gridware.atlassian.net/browse/CS-106) create a test binary that detects and outputs its binding
- [CS-1784](https://hpc-gridware.atlassian.net/browse/CS-1784) Optimize scheduler binding performance for PE jobs on Epic compute nodes

### [CS-1575](https://hpc-gridware.atlassian.net/browse/CS-1575) improvements and fixes to encryption of messages between commands and daemons

- [CS-1855](https://hpc-gridware.atlassian.net/browse/CS-1855) re-creating certificates sometimes is not done

### [CS-1626](https://hpc-gridware.atlassian.net/browse/CS-1626) CRA Part1: Compliance Foundation

- [CS-1628](https://hpc-gridware.atlassian.net/browse/CS-1628) Establish vulnerability reporting process
- [CS-1629](https://hpc-gridware.atlassian.net/browse/CS-1629) Publish security.txt on Web Server
- [CS-1630](https://hpc-gridware.atlassian.net/browse/CS-1630) Document internal vulnerability response process
- [CS-1631](https://hpc-gridware.atlassian.net/browse/CS-1631) Define 24h incident reporting process (ENISA)
- [CS-1632](https://hpc-gridware.atlassian.net/browse/CS-1632) Assign security incident responsible personnel
- [CS-1634](https://hpc-gridware.atlassian.net/browse/CS-1634) Introduce periodic security reviews
- [CS-1636](https://hpc-gridware.atlassian.net/browse/CS-1636) Create STRIDE threat model
- [CS-1637](https://hpc-gridware.atlassian.net/browse/CS-1637) Define security governance
- [CS-1643](https://hpc-gridware.atlassian.net/browse/CS-1643) Add SECURITY.md

### [CS-1627](https://hpc-gridware.atlassian.net/browse/CS-1627) CRA Part2: Full Compliance

- [CS-1659](https://hpc-gridware.atlassian.net/browse/CS-1659) Define patch policy

### [CS-1699](https://hpc-gridware.atlassian.net/browse/CS-1699) Improvements of JSV

- [CS-59](https://hpc-gridware.atlassian.net/browse/CS-59) Add a Python JSV implementation.

### [CS-204](https://hpc-gridware.atlassian.net/browse/CS-204) Add scheduler categories to qmaster

- [CS-1160](https://hpc-gridware.atlassian.net/browse/CS-1160) Create TS module that parses client output of category specific commands
- [CS-211](https://hpc-gridware.atlassian.net/browse/CS-211) Create new test scenarios for categories

### [CS-31](https://hpc-gridware.atlassian.net/browse/CS-31) Create product manuals

- [CS-224](https://hpc-gridware.atlassian.net/browse/CS-224) Add GDI limit section to admin guide

### [CS-640](https://hpc-gridware.atlassian.net/browse/CS-640) RQS verifications, fixes and improvements

- [CS-1515](https://hpc-gridware.atlassian.net/browse/CS-1515) Create a RQS performance test

### [CS-767](https://hpc-gridware.atlassian.net/browse/CS-767) provide means to run performance tests on cloud resources

- [CS-1755](https://hpc-gridware.atlassian.net/browse/CS-1755) make sure that the current GCP deployment works for performance testing
- [CS-1847](https://hpc-gridware.atlassian.net/browse/CS-1847) improve performance of functions setting/resetting host slots for binding
- [CS-771](https://hpc-gridware.atlassian.net/browse/CS-771) make commlib performance test run in the cloud environment
- [CS-772](https://hpc-gridware.atlassian.net/browse/CS-772) make max_dyn_ec test run in the cloud environment

### Bug

- [CS-1101](https://hpc-gridware.atlassian.net/browse/CS-1101) Create an upgrade procedure for 9.1
- [CS-1282](https://hpc-gridware.atlassian.net/browse/CS-1282) Build on Ubuntu 24.04 fails due to default dependencies of hwloc to other libs like opencl or nvml
- [CS-162](https://hpc-gridware.atlassian.net/browse/CS-162) enable jemalloc for lx-riscv64 which failed with previous versions
- [CS-1714](https://hpc-gridware.atlassian.net/browse/CS-1714) in job info mails for aborted jobs the reason for the abort is truncated
- [CS-1735](https://hpc-gridware.atlassian.net/browse/CS-1735) qrsh doing massive output reports a commlib read error and truncates output
- [CS-1749](https://hpc-gridware.atlassian.net/browse/CS-1749) qrsh -V does not handle multi line environment variables (and shell functions)
- [CS-1756](https://hpc-gridware.atlassian.net/browse/CS-1756) Adding an execd in Qontrol tries to add it twice
- [CS-1757](https://hpc-gridware.atlassian.net/browse/CS-1757) When adding a new hostgroup with Qontrol host selections of former host group is preset
- [CS-1760](https://hpc-gridware.atlassian.net/browse/CS-1760) with reporting disabled there is increased spooling activity at midnight for 10 minutes
- [CS-1761](https://hpc-gridware.atlassian.net/browse/CS-1761) Debug checks are active even in a Release build
- [CS-1769](https://hpc-gridware.atlassian.net/browse/CS-1769) When adding a userset in Qontrol the entries are space separated and not comma separated in the backend
- [CS-1773](https://hpc-gridware.atlassian.net/browse/CS-1773) sge_execd crash in specific job error situation on a systemd host with no toplevel systemd slice configured
- [CS-1774](https://hpc-gridware.atlassian.net/browse/CS-1774) verify if toplevel systemd slice name is always created (installation, backup, restore, ...)
- [CS-1775](https://hpc-gridware.atlassian.net/browse/CS-1775) Simulated exec hosts do not inherit topology from parent
- [CS-1776](https://hpc-gridware.atlassian.net/browse/CS-1776) Deleting a manager or operator in Qontrol fails with a JSON error message
- [CS-1778](https://hpc-gridware.atlassian.net/browse/CS-1778) the pseudo terminal slave device created for jobs with option -pty y has  wrong ownership
- [CS-1781](https://hpc-gridware.atlassian.net/browse/CS-1781) Omit timestamp in gperf file names so that testsuite can generate pdf's automatically
- [CS-1783](https://hpc-gridware.atlassian.net/browse/CS-1783) Avoid characteristics updates from topology strings if they are not needed to improve performance
- [CS-1785](https://hpc-gridware.atlassian.net/browse/CS-1785) Stabilize sort order of different core types so that faster cores appear first
- [CS-1788](https://hpc-gridware.atlassian.net/browse/CS-1788) When adding a hostgroup to a hostgroup in Qontrol the hostgroup list is not loaded properly
- [CS-1791](https://hpc-gridware.atlassian.net/browse/CS-1791) Update Admin Guide with new qgpu parameters
- [CS-1793](https://hpc-gridware.atlassian.net/browse/CS-1793) qmaster ignores SIGHUB signal when running in debug mode which can cause freeze of component
- [CS-1800](https://hpc-gridware.atlassian.net/browse/CS-1800) mk_dist does not handle tar errors which can result in incomplete packages
- [CS-1801](https://hpc-gridware.atlassian.net/browse/CS-1801) In queue configuration dialog the allowed user list and denied user lists select dialog is not working
- [CS-1802](https://hpc-gridware.atlassian.net/browse/CS-1802) qevent reports incorrect numbers for jobs_running and jobs_registered
- [CS-1803](https://hpc-gridware.atlassian.net/browse/CS-1803) throughput test scenario mixed_qstat runs endlessly
- [CS-1811](https://hpc-gridware.atlassian.net/browse/CS-1811) topology in use missing in qhost -F output
- [CS-1818](https://hpc-gridware.atlassian.net/browse/CS-1818) Qontrol: Displaying userset in User Management does not display where the list is used
- [CS-1826](https://hpc-gridware.atlassian.net/browse/CS-1826) qsub -terse switch is ignored when embedded in a script file
- [CS-1828](https://hpc-gridware.atlassian.net/browse/CS-1828) clustermq does not terminate pending worker in case R workload has already been processed
- [CS-1837](https://hpc-gridware.atlassian.net/browse/CS-1837) Solaris SMF related scripts in $SGE_ROOT/util/sgeSMF are not executable
- [CS-1843](https://hpc-gridware.atlassian.net/browse/CS-1843) installation with munge enabled fails since munge update
- [CS-1849](https://hpc-gridware.atlassian.net/browse/CS-1849) testsuite auto-install fails when started with option install_rc
- [CS-1854](https://hpc-gridware.atlassian.net/browse/CS-1854) When modifying a resource quota set in Qontrol it deletes other resource quota sets
- [CS-427](https://hpc-gridware.atlassian.net/browse/CS-427) qhost -F prints capacity of INT or RSMAP resources as double, not as integer

### Improvement

- [CS-1471](https://hpc-gridware.atlassian.net/browse/CS-1471) Install Debian Trixie in our test lab environment.
- [CS-1590](https://hpc-gridware.atlassian.net/browse/CS-1590) improve sge_resource_quota.5 man page, esp. regarding expansion of filters
- [CS-1739](https://hpc-gridware.atlassian.net/browse/CS-1739) cleanup in builtin interactive job support: do not call cl_commlib_trigger()
- [CS-1780](https://hpc-gridware.atlassian.net/browse/CS-1780) Allow filtering of components debug output by thread name
- [CS-1782](https://hpc-gridware.atlassian.net/browse/CS-1782) Improve binding performance in scheduler by replacing the characteristics-value-type
- [CS-1794](https://hpc-gridware.atlassian.net/browse/CS-1794) Improve debug support for qmaster in performance test environment
- [CS-1798](https://hpc-gridware.atlassian.net/browse/CS-1798) Optimization: Certain host name operations unnecessarily normalize names
- [CS-1804](https://hpc-gridware.atlassian.net/browse/CS-1804) Optimization: Improve code related to pattern matching by introducing lookup tabels
- [CS-1805](https://hpc-gridware.atlassian.net/browse/CS-1805) Optimization: Improve RQS performance by optimizing low level core functions
- [CS-1827](https://hpc-gridware.atlassian.net/browse/CS-1827) Support adjustments of clustermq template parameters
- [CS-1836](https://hpc-gridware.atlassian.net/browse/CS-1836) testsuite shall allow empty shadowd_hosts list

### New Feature

- [CS-1730](https://hpc-gridware.atlassian.net/browse/CS-1730) Final QA tasks for new scheduler based binding.
- [CS-1762](https://hpc-gridware.atlassian.net/browse/CS-1762) Add gdi_request_limits to global configuration in Qontrol in version 9.1
- [CS-1763](https://hpc-gridware.atlassian.net/browse/CS-1763) Add binding_params to global configuration in Qontrol for version 9.1
- [CS-1795](https://hpc-gridware.atlassian.net/browse/CS-1795) Add 9.1.0 features (core binding, mail tag, gdi request limits) to global configuration dialog and execd params
- [CS-1796](https://hpc-gridware.atlassian.net/browse/CS-1796) Qontrol needs to detect GCS version 9.0.* and 9.1.*  and use different backend library versions
- [CS-1797](https://hpc-gridware.atlassian.net/browse/CS-1797) Add Qontrol to 9.1beta2 and future 9.1.* packages
- [CS-1821](https://hpc-gridware.atlassian.net/browse/CS-1821) Add PE templates to Qontrol so that admin can easily select and install

### Task

- [CS-1731](https://hpc-gridware.atlassian.net/browse/CS-1731) Update all lab hosts before 9.1.0beta1 build
- [CS-1743](https://hpc-gridware.atlassian.net/browse/CS-1743) do memory testing on master branch for the 9.1.0 release
- [CS-1746](https://hpc-gridware.atlassian.net/browse/CS-1746) schedule file does not show entry for host for jobs started in an AR
- [CS-1752](https://hpc-gridware.atlassian.net/browse/CS-1752) Remove other product names from sge_conf page where possible
- [CS-1758](https://hpc-gridware.atlassian.net/browse/CS-1758) remove dependency on libtirp
- [CS-1786](https://hpc-gridware.atlassian.net/browse/CS-1786) Create sperf_binding test to measure performance of binding in scheduler with Google Performance Tools
- [CS-1822](https://hpc-gridware.atlassian.net/browse/CS-1822) Make a full TS run with Ubuntu 26.04 as master and preferred exec host
- [CS-1823](https://hpc-gridware.atlassian.net/browse/CS-1823) Add Ubuntu 26.04 to lab environment and document OCS/GCS build requirements
- [CS-1830](https://hpc-gridware.atlassian.net/browse/CS-1830) Add RHEL 10 to lab environment and document OCS/GCS build requirements
- [CS-1831](https://hpc-gridware.atlassian.net/browse/CS-1831) Add ALMA 10 to lab environment and document OCS/GCS build requirements
- [CS-1832](https://hpc-gridware.atlassian.net/browse/CS-1832) Add Rocky 10 to lab environment and document OCS/GCS build requirements


[//]: # (Each file has to end with two empty lines)

