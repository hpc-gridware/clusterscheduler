---
title: sge_conf
section: 5
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

xxqs_name_sxx_conf - xxQS_NAMExx configuration files

# DESCRIPTION

xxqs_name_sxx_conf defines the global and local xxQS_NAMExx configurations and can be shown/modified by qconf(1) 
using the `-sconf`/`-mconf` options. Only root or the cluster administrator may modify xxqs_name_sxx_conf.

At its initial start-up, xxqs_name_sxx_qmaster(8) checks to see if a valid xxQS_NAMExx configuration is available 
at a well known location in the xxQS_NAMExx internal directory hierarchy. If so, it loads that configuration 
information and proceeds. If not, xxqs_name_sxx_qmaster(8) writes a generic configuration containing default values 
to that same location. The xxQS_NAMExx execution daemons xxqs_name_sxx_execd(8) upon start-up retrieve their 
configuration from xxqs_name_sxx_qmaster(8).

The actual configuration for both xxqs_name_sxx_qmaster(8) and xxqs_name_sxx_execd(8) is a superposition of a 
*global* configuration and a *local* configuration pertinent for the host on which a master or execution daemon 
resides. If a local configuration is available, its entries overwrite the corresponding entries of the global 
configuration.
Note: The local configuration does not have to contain all valid configuration entries, but only those which need to 
be modified against the global entries.

Note: xxQS_NAMExx allows backslashes (\\) be used to escape newline (\\newline) characters. The backslash and the 
newline are replaced with a space (" ") character before any interpretation.

# FORMAT

The paragraphs that follow provide brief descriptions of the individual parameters that compose the global and 
local configurations for a xxQS_NAMExx cluster:

## execd_spool_dir

The execution daemon spool directory path. Again, a feasible spool directory requires read/write access permission 
for root. The entry in the global configuration for this parameter can be overwritten by execution host local 
configurations, i.e. each xxqs_name_sxx_execd(8) may have a private spool directory with a different path, 
in which case it needs to provide read/write permission for the root account of the corresponding execution host only.

Under *execd_spool_dir* a directory named corresponding to the unqualified hostname of the execution host is opened 
and contains all information spooled to disk. Thus, it is possible for the *execd_spool_dir*s of all execution hosts 
to physically reference the same directory path (the root access restrictions mentioned above need to be met, however).

Changing the global *execd_spool_dir* parameter set at installation time is not supported in a running system. 
If the change should still be done it is required to restart all affected execution daemons. Please make sure running 
jobs have finished before doing so, otherwise running jobs will be lost.

The default location for the execution daemon spool directory is \$xxQS_NAME_Sxx_ROOT/\$xxQS_NAME_Sxx_CELL/spool.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## mailer

*mailer* is the absolute pathname to the electronic mail delivery agent on your system. It must accept the 
following syntax:

    mailer -s <subject-of-mail-message> -- <recipient>

An optional prefix "user@" specifies the user under which the mailer is started, e.g.
`mailuser@/bin/mail`. The mailer then runs with the user ID, the groups, and the home directory of
this user only. The user must exist on every host which sends mail with this setting: the master
host and the execution hosts. If the user cannot be looked up when a mail is to be sent, an error is
written to the messages file of the component and the mail is not sent. qconf(1) checks the syntax
of the value, but not whether the user exists.

Without the prefix, the mailer is started with the real user ID of the component, which is root if
the component was started by root. A component which was not started by root cannot switch to
another user: it ignores the prefix and starts the mailer as the user it runs as.

Each xxqs_name_sxx_execd(8) may use a private mail agent. Changing *mailer* will take immediate effect.

The default for *mailer* depends on the operating system of the host on which the xxQS_NAMExx master installation 
was run. Common values are /bin/mail or /usr/bin/Mail.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## xterm

*xterm* is the absolute pathname to the X Window System terminal emulator, xterm(1).

Changing *xterm* will take immediate effect.

The default for *xterm* is /usr/bin/X11/xterm.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## load_sensor

A comma separated list of executable shell script paths or programs to be started by xxqs_name_sxx_execd(8) and to 
be used in order to retrieve site configurable load information (e.g. free space on a certain disk partition).

Each xxqs_name_sxx_execd(8) may use a set of private *load_sensor* programs or scripts. Changing *load_sensor* will 
take effect after two load report intervals (see *load_report_time*). A load sensor will be restarted automatically 
if the file modification time of the load sensor executable changes.

Each path has to start with a "/" or with the special variable *\$sge_root*. The following special
variables are expanded by xxqs_name_sxx_execd(8) before it starts the load sensor:

* \$sge_root
  The product root directory.

* \$sge_cell
  The name of the cell directory.

* \$host
  The name of the host on which the load sensor is started.

For example, `$sge_root/util/resources/loadsensors/load.sh` starts the load sensor of the
product root directory on every host.

The global configuration entry for this value may be overwritten by the execution host local configuration.

In addition to the load sensors configured via *load_sensor*, xxqs_name_sxx_exec(8) searches for an executable file 
named *qloadsensor* in the execution host's xxQS_NAMExx binary directory path. If such a file is found, it is treated 
like the configurable load sensors defined in *load_sensor*. This facility is intended for pre-installing a default 
load sensor.

## prolog

The executable path of a shell script that is started before execution of xxQS_NAMExx jobs with the same environment 
setting as that for the xxQS_NAMExx jobs to be started afterwards. An optional prefix "user@" specifies the user 
under which this procedure is to be started. The procedures standard output and the error output stream are written to
the same file used also for the standard output and error output of each job. This procedure is intended as a means 
for the xxQS_NAMExx administrator to automate the execution of general site specific tasks like the preparation of 
temporary file systems with the need for the same context information as the job. Each xxqs_name_sxx_execd(8) may
use a private prolog script. Correspondingly, the execution host local configurations is can be overwritten by the 
queue configuration (see xxqs_name_sxx_queue_conf(5) ). Changing *prolog* will take immediate effect.

A procedure which is configured with a "user@" prefix naming someone other than the job owner is
started without the environment variables of the submission which make the dynamic loader, the C
library or the shell read code or data from a path the submitter chose - see
*ENABLE_SUBMIT_LIB_PATH* under *qmaster_params* below.

The default for *prolog* is the special value NONE, which prevents from execution of a prolog script.

The path of the script has to start with a "/" or with the special variable *\$sge_root*, e.g.
`root@$sge_root/util/prolog.sh`.

The following special variables expanded at runtime can be used (besides any other strings which have to be 
interpreted by the procedure) to constitute a command line:

* \$sge_root
  The product root directory.

* \$sge_cell
  The name of the cell directory.

* \$host  
  The name of the host on which the prolog or epilog procedures are started.

* \$job_owner  
  The username of the job owner.
  
* \$job_id  
  xxQS_NAMExx's unique job identification number.

* \$ja_task_id  
  The task id of the job array task. 0 for non-array jobs.

* \$job_name  
  The name of the job.

* \$processors  
  The *processors* string as contained in the queue configuration (see xxqs_name_sxx_queue_conf(5)) of the master 
  queue (the queue in which the prolog and epilog procedures are started).

* \$queue  
  The cluster queue name of the master queue instance, i.e. the cluster queue in which the prolog and epilog 
  procedures are started.

* \$stdin_path \$stdout_path \$stderr_path
  The pathname of the stdin file. This is always /dev/null for prolog, pe_start, pe_stop and epilog. It is the 
  pathname of the stdin file for the job in the job script. When delegated file staging is enabled, this
  path is set to \$fs_stdin_tmp_path. When delegated file staging is not enabled, it is the stdin pathname given 
  via DRMAA or qsub.

  The pathname of the stdout/stderr file. This always points to the output/error file. When delegated file staging 
  is enabled, this path is set to \$fs_stdout_tmp_path/\$fs_stderr_tmp_path. When delegated file staging is not 
  enabled, it is the stdout/stderr pathname given via DRMAA or qsub.

* $merge_stderr  
  If merging of stderr and stdout is requested, this flag is "1", otherwise it is "0". If this flag is 1, stdout 
  and stderr are merged in one file, the stdout file. Merging of stderr and stdout can be requested via the DRMAA 
  job template attribute *drmaa_join_files* (see drmaa_attributes(3) ) or the qsub parameter `-j y` (see qsub(1) ).

* \$fs_stdin_host, \$fs_stdout_host, \$fs_stderr_host
  When delegated file staging is requested for the stdin file, this is the name of the host where the stdin file 
  has to be copied from before the job is started.

  When delegated file staging is requested for the stdout/stderr file, this is the name of the host where the 
  stdout/stderr file has to be copied to after the job has run.

* \$fs_stdin_path, \$fs_stdout_path, \$fs_stderr_path
  When delegated file staging is requested for the stdin file, this is the pathname of the stdin file on the host 
  \$fs_stdin_host.

  When delegated file staging is requested for the stdout/stderr file, this is the pathname of the stdout/stderr 
  file on the host \$fs_stdout_host/\$fs_stderr_host.

* \$fs_stdin_tmp_path, \$fs_stdout_tmp_path, \$fs_stderr_tmp_path
  When delegated file staging is requested for the stdin file, this is the destination pathname of the stdin file 
  on the execution host. The prolog script must copy the stdin file from \$fs_stdin_host:\$fs_stdin_path to
  localhost:\$fs_stdin_tmp_path to establish delegated file staging of the stdin file.

  When delegated file staging is requested for the stdout/stderr file, this is the source pathname of the 
  stdout/stderr file on the execution host. The epilog script must copy the stdout file from
  localhost:\$fs_stdout_tmp_path to \$fs_stdout_host:\$fs_stdout_path (the stderr file from 
  localhost:\$fs_stderr_tmp_path to \$fs_stderr_host:\$fs_stderr_path) to establish delegated file staging of
  the stdout/stderr file.

* \$fs_stdin_file_staging, \$fs_stdout_file_staging, \$fs_stderr_file_staging  
  When delegated file staging is requested for the stdin/stdout/stderr file, the flag is set to "1", otherwise it 
  is set to "0" (see in *delegated_file_staging* how to enable delegated file staging). These three flags correspond 
  to the DRMAA job template attribute *drmaa_transfer_files* (see drmaa_attributes(3) ).

The global configuration entry for this value may be overwritten by the execution host local configuration.

Exit codes for the prolog attribute can be interpreted based on the following exit values:

* 0: Success  
* 99: Reschedule job  
* 100: Put job in error state  
* Anything else: Put queue in error state

## epilog

The executable path of a shell script that is started after execution of xxQS_NAMExx jobs with the same environment 
setting as that for the xxQS_NAMExx jobs that has just completed. An optional prefix "user@" specifies the user under 
which this procedure is to be started. The procedures standard output and the error output stream are written to
the same file used also for the standard output and error output of each job. This procedure is intended as a means 
for the xxQS_NAMExx administrator to automate the execution of general site specific tasks like the cleaning up of 
temporary file systems with the need for the same context information as the job. Each xxqs_name_sxx_execd(8) may
use a private epilog script. Correspondingly, the execution host local configurations is can be overwritten by the 
queue configuration (see xxqs_name_sxx_queue_conf(5) ). Changing *epilog* will take immediate effect.

A procedure which is configured with a "user@" prefix naming someone other than the job owner is
started without the environment variables of the submission which make the dynamic loader, the C
library or the shell read code or data from a path the submitter chose - see
*ENABLE_SUBMIT_LIB_PATH* under *qmaster_params* below.

The default for *epilog* is the special value NONE, which prevents from execution of an epilog script. The same 
special variables as for *prolog* can be used to constitute a command line.

On a host where the jobs run under systemd control (see *ENABLE_SYSTEMD* under *execd_params* below), the
environment variable *SGE_JOB_SCOPE* contains the name of the job's systemd scope. The scope is kept until the epilog
has ended, so the epilog can query it with systemctl(1). For example,
`systemctl show -p Result --value $SGE_JOB_SCOPE` returns `oom-kill` when the memory cgroup OOM killer ended the
job, see *h_rss* in xxqs_name_sxx_queue_conf(5).

The global configuration entry for this value may be overwritten by the execution host local configuration.

Exit codes for the epilog attribute can be interpreted based on the following exit values:

* 0: Success  
* 99: Reschedule job  
* 100: Put job in error state  
* Anything else: Put queue in error state

## shell_start_mode

Note: Deprecated, may be removed in future release. This parameter defines the mechanisms which are used to 
actually invoke the job scripts on the execution hosts. The following values are recognized:

* *unix_behavior*  
  If a user starts a job shell script under UNIX interactively by invoking it just with the script name the 
  operating system's executable loader uses the information provided in a comment such as `#!/bin/csh` in the
  first line of the script to detect which command interpreter to start to interpret the script. This mechanism 
  is used by xxQS_NAMExx when starting jobs if *unix_behavior* is defined as *shell_start_mode.*

* *posix_compliant*  
  POSIX does not consider first script line comments such a `#!/bin/csh` as significant. The POSIX standard for 
  batch queuing systems (P1003.2d) therefore requires a compliant queuing system to ignore such lines but
  to use user specified or configured default command interpreters instead. Thus, if *shell_start_mode* is set to 
  *posix_compliant* xxQS_NAMExx will either use the command interpreter indicated by the `-S` option of the qsub(1) 
  command or the shell parameter of the queue to be used (see xxqs_name_sxx_queue_conf(5) for details).

* *script_from_stdin*  
  Setting the *shell_start_mode* parameter either to *posix_compliant* or *unix_behavior* requires you to set the 
  umask in use for xxqs_name_sxx_execd(8) such that every user has read access to the active_jobs directory in the 
  spool directory of the corresponding execution daemon. In case you have prolog and epilog scripts
  configured, they also need to be readable by any user who may execute jobs. If this violates your site's security 
  policies you may want to set *shell_start_mode* to *script_from_stdin*. This will force
  xxQS_NAMExx to open the job script as well as the epilog and prolog scripts for reading into STDIN as root (if 
  xxqs_name_sxx_execd(8) was started as root) before changing to the job owner's user account. The
  script is then fed into the STDIN stream of the command interpreter indicated by the `-S` option of the qsub(1) 
  command or the shell parameter of the queue to be used (see xxqs_name_sxx_queue_conf(5) for details).  
  Thus setting *shell_start_mode* to *script_from_stdin* also implies *posix_compliant* behavior. Note, however, 
  that feeding scripts into the STDIN stream of a command interpreter may cause trouble if commands like rsh(1) 
  are invoked inside a job script as they also process the STDIN stream of the command interpreter. These 
  problems can usually be resolved by redirecting the STDIN channel of those commands to come from /dev/null 
  (e.g. rsh host date \< /dev/null). Note also, that any command-line options associated with the job are passed to
  the executing shell. The shell will only forward them to the job if they are not recognized as valid shell options.

Changes to *shell_start_mode* will take immediate effect. The default for *shell_start_mode* is *posix_compliant*.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## login_shells

UNIX command interpreters like the Bourne-Shell (see sh(1)) or the C-Shell (see csh(1)) can be used by xxQS_NAMExx 
to start job scripts. The command interpreters can either be started as login-shells (i.e. all system and user default 
resource files like .login or .profile will be executed when the command interpreter is started and the environment for
the job will be set up as if the user has just logged in) or just for command execution (i.e. only shell specific 
resource files like .cshrc will be executed and a minimal default environment is set up by xxQS_NAMExx - see qsub(1)). 
The parameter login_shells contains a comma separated list of the executable names of the command interpreters to be 
started as login-shells. Shells in this list are only started as login shells if the parameter *shell_start_mode* 
(see above) is set to *posix_compliant*.

Changes to *login_shells* will take immediate effect. The default for *login_shells* is sh,bash,csh,tcsh,ksh.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## min_uid

*min_uid* places a lower bound on user IDs that may use the cluster. Users whose user ID (as returned by getpwnam(3)) 
is less than min_uid will not be allowed to run jobs on the cluster.

Changes to *min_uid* will take immediate effect. The default for *min_uid* is 0.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## min_gid

This parameter sets the lower bound on group IDs that may use the cluster. Users whose default group ID (as returned 
by getpwnam(3)) is less than *min_gid* will not be allowed to run jobs on the cluster.

Changes to *min_gid* will take immediate effect. The default for *min_gid* is 0.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## user_lists

The *user_lists* parameter contains a comma separated list of user access lists as described in 
xxqs_name_sxx_access_list(5). Each user contained in at least one of the enlisted access lists has access to the 
cluster. If the *user_lists* parameter is set to NONE (the default) any user has access not explicitly excluded via 
the *xuser_lists* parameter described below. If a user is contained both in an access list enlisted in *xuser_lists* 
and *user_lists* the user is denied access to the cluster.

Changes to *user_lists* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## xuser_lists

The *xuser_lists* parameter contains a comma separated list of user access lists as described in 
xxqs_name_sxx_access_list(5). Each user contained in at least one of the enlisted access lists is denied access 
to the cluster. If the *xuser_lists* parameter is set to NONE (the default) any user has access. If a user is 
contained both in an access list enlisted in *xuser_lists* and *user_lists* (see above) the user is denied access 
to the cluster.

Changes to *xuser_lists* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## projects

The *projects* list contains all projects which are granted access to xxQS_NAMExx. User belonging to none of these 
projects cannot use xxQS_NAMExx. If users belong to projects in the projects list and
the *xprojects* list (see below), they also cannot use the system.

Changing *projects* takes immediate effect. The default for *projects* is none.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## xprojects

The *xprojects* list contains all projects that are denied access to xxQS_NAMExx. User belonging to one of these 
projects cannot use xxQS_NAMExx. If users belong to projects in the *projects* list (see above) and the *xprojects* 
list, they also cannot use the system.

Changing *xprojects* takes immediate effect. The default for *xprojects* is none.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## enforce_project

If set to *true*, users are required to request a project whenever submitting a job. See the `-P` option to 
qsub(1) for details.

Changing *enforce_project* will take immediate effect. The default for *enforce_project* is *false*.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local 
configuration.

## enforce_user

If set to *true*, a xxqs_name_sxx_user(5) must exist to allow for job submission. Jobs are rejected if no corresponding user exists.

If set to *auto*, a xxqs_name_sxx_user(5) object for the submitting user will automatically be created during job submission, if 
one does not already exist. The *auto_user_oticket*, *auto_user_fshare*, *auto_user_default_project*, and 
*auto_user_delete_time* configuration parameters will be used as default attributes of the new xxqs_name_sxx_user(5)
object.

Changing *enforce_user* will take immediate effect. The default for *enforce_user* is *auto*.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## load_report_time

System load is reported periodically by the execution daemons to xxqs_name_sxx_qmaster(8). The parameter 
*load_report_time* defines the time interval between load reports.

Each xxqs_name_sxx_execd(8) may use a different load report time. Changing *load_report_time* will take immediate effect.
If *NOTIFY_EXECDS_ON_CONF_CHANGE* in *qmaster_params* is set to *false*, the change takes effect with the next load
report of an execution daemon.

Note: Be careful when modifying *load_report_time*. Reporting load too frequently might block 
xxqs_name_sxx_qmaster(8) especially if the number of execution hosts is large. Moreover, since the system load
typically increases and decreases smoothly, frequent load reports hardly offer any benefit.

The default for *load_report_time* is 40 seconds.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## max_unheard

If xxqs_name_sxx_qmaster(8) could not contact or was not contacted by the execution daemon of a host for 
*max_unheard* seconds, all queues residing on that particular host are set to status unknown. xxqs_name_sxx_qmaster(8), 
at least, should be contacted by the execution daemons in order to get the load reports. Thus, *max_unheard*
should by greater than the *load_report_time* (see above).

Changing *max_unheard* takes immediate effect. The default for *max_unheard* is 5 minutes.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## reschedule_unknown

Determines whether jobs on hosts in unknown state are rescheduled and thus sent to other hosts. Hosts are registered 
as unknown if xxqs_name_sxx_master(8) cannot establish contact to the xxqs_name_sxx_execd(8) on those hosts (see 
*max_unheard*). Likely reasons are a breakdown of the host or a breakdown of the network connection in between, 
but also xxqs_name_sxx_execd(8) may not be executing on such hosts.

In any case, xxQS_NAMExx can reschedule jobs running on such hosts to another system. *reschedule_unknown* controls 
the time which xxQS_NAMExx will wait before jobs are rescheduled after a host became unknown. The time format 
specification is hh:mm:ss. If the special value 00:00:00 is set, then jobs will not be rescheduled from this host.

Rescheduling is only initiated for jobs which have activated the rerun flag (see the `-r y` option of qsub(1) and 
the *rerun* option of xxqs_name_sxx_queue_conf(5)). Parallel jobs are only rescheduled if the host on which their 
master task executes is in unknown state. The behavior of *reschedule_unknown* for parallel jobs and for jobs 
without the rerun flag be set can be adjusted using the *qmaster_params* settings *ENABLE_RESCHEDULE_KILL* and 
*ENABLE_RESCHEDULE_SLAVE*.

Checkpointing jobs will only be rescheduled when the *when* option of the corresponding checkpointing environment 
contains an appropriate flag. (see xxqs_name_sxx_checkpoint(5)). Interactive jobs (see qsh(1), qrsh(1), are not 
rescheduled.

The default for *reschedule_unknown* is 00:00:00

The global configuration entry for this value may be overwritten by the execution host local configuration.

## loglevel

This parameter specifies the level of detail that xxQS_NAMExx components such as xxqs_name_sxx_qmaster(8) or 
xxqs_name_sxx_execd(8) use to produce informative, warning or error messages which are logged to the
*messages* files in the master and execution daemon spool directories (see the description of the *execd_spool_dir* 
parameter above). The following message levels are available:

* log_err  
  All error events being recognized are logged.

* log_warning  
  All error events being recognized and all detected signs of potentially erroneous behavior are logged.

* log_info  
  All error events being recognized, all detected signs of potentially erroneous behavior and a variety of 
  informative messages are logged.

Changing *loglevel* will take immediate effect.

The default for *loglevel* is *log_warning*.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## administrator_mail

*administrator_mail* specifies a comma separated list of the electronic mail address(es) of the cluster 
administrator(s) to whom internally-generated problem reports are sent. The mail address format
depends on your electronic mail system and how it is configured; consult your system's configuration guide for 
more information.

Each mail address is checked when the configuration is changed. The user part and the optional host
part of an address may contain only letters, digits and the characters ".", "-", "_", "+", "%" and
"@", and must not begin with a "-". A configuration that contains an address with any other
character is rejected, so that an address cannot be interpreted by the *mailer* as an option, a pipe
to a command, or a file name.

Changing *administrator_mail* takes immediate effect. The default for *administrator_mail* is an empty mail list.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## mail_tag

*mail_tag* is a string that will be prepended, followed by a space, to the subject line of the electronic
mail messages xxQS_NAMExx sends to the cluster administrator(s) (see *administrator_mail*). The tag is useful for
distinguishing messages from different clusters or for filtering messages. Mail sent to the job owner does not carry
the tag.

Changing *mail_tag* takes immediate effect. The default for *mail_tag* is *none* (in any case, e.g. *NONE*), which
means that no tag is prepended.

## set_token_cmd

Note: Deprecated, may be removed in future release. This parameter is only present if your xxQS_NAMExx system is 
licensed to support AFS.

*set_token_cmd* points to a command which sets and extends AFS tokens for xxQS_NAMExx jobs. In the standard 
xxQS_NAMExx AFS distribution, it is supplied as a script which expects two command line parameters. It
reads the token from STDIN, extends the token's expiration time and sets the token:

    <set_token_cmd> <user> <token_extend_after_seconds>

As a shell script this command will call the programs:

* SetToken
* forge

which are provided by your distributor as source code. The script looks as follows:

    --------------------------------
    #!/bin/sh
    # set_token_cmd
    forge -u $1 -t $2 | SetToken
    --------------------------------

Since it is necessary for *forge* to read the secret AFS server key, a site might wish to replace the *set_token_cmd* 
script by a command, which connects to a custom daemon at the AFS server. The token must be forged at the AFS server 
and returned to the local machine, where *SetToken* is executed.

Changing *set_token_cmd* will take immediate effect. The default for *set_token_cmd* is NONE. 

The global configuration entry for this value may be overwritten by the execution host local configuration.

## pag_cmd

Note: Deprecated, may be removed in future release. This parameter is only present if your xxQS_NAMExx system 
is licensed to support AFS.

The path to your *pagsh* is specified via this parameter. The xxqs_name_sxx_shepherd(8) process and the job run 
in a *pagsh*. Please ask your AFS administrator for details.

Changing *pag_cmd* will take immediate effect. The default for *pag_cmd* is none.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## token_extend_time

Note: Deprecated, may be removed in future release. This parameter is only present if your xxQS_NAMExx system is 
licensed to support AFS.

The *token_extend_time* is the time period for which AFS tokens are periodically extended. xxQS_NAMExx will call 
the token extension 30 minutes before the tokens expire until jobs have finished and the corresponding tokens are 
no longer required.

Changing *token_extend_time* will take immediate effect. The default for *token_extend_time* is 24:0:0, i.e. 24 hours.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## shepherd_cmd
  
Alternative path to the *shepherd_cmd* binary. Typically used to call the shepherd binary by a wrapper script 
or command.

Changing *shepherd_cmd* will take immediate effect. The default for *shepherd_cmd* is none.

The global configuration entry for this value may be overwritten by the execution host local configuration.

In a shepherd wrapper make sure to call the actual shepherd binary with the same arguments as the wrapper, e.g.,

```bash
#!/bin/sh

ARCH=`$SGE_ROOT/util/arch`
SHEPHERD="$SGE_ROOT/bin/$ARCH/sge_shepherd"

# Do the shepherd wrapper specific actions here.

exec "$SHEPHERD" "$@"
```

## qmaster_params

A list of additional parameters can be passed to the xxQS_NAMExx qmaster. The following values are recognized:

***ALLOW_ANY_SUBMITHOSTS***

If this parameter is set, any host which can reach the master daemon counts as a submit host, whether or not it is
in the submit host list. Default is *false*.

It is meant for clients whose host cannot be added to the list because it is not known in advance, for example a
container which is started for one job and carries a name and an address nobody else has seen before.

Such a host is granted what a submit host is granted and no more: it may submit jobs and advance reservations, read
cluster state, and change the state of a queue or a job with qmod(1) where the user is allowed to. Requests which
ask for an administrative host are refused as before, and what a user may do is unchanged - the request is still
made in the name of a user, and that user still has to be allowed to do it.

What is given up is the host as a place to say no. Every host which can reach the master daemon is then as good as
a submit host, so enable this only where the network reaching the daemons is trusted, or where requests are
authenticated by other means (see *security_mode* in xxqs_name_sxx_bootstrap(5)).

***AUTO_ADD_HOSTS***

A list of rules which let a host add itself to the cluster as an execution host when its execution daemon
registers at the master daemon. Default is an empty list, which means that a host has to be in the administrative
host list before its execution daemon may register, as before.

A rule names the hosts it applies to and, optionally, the host group the host is added to:

    AUTO_ADD_HOSTS=<matcher>[:@<hostgroup>][;<matcher>[:@<hostgroup>]...]

A matcher which contains a slash is an IPv4 network in CIDR notation, for example *10.42.0.0/16*. Every other
matcher is a pattern in the syntax of fnmatch(3) and is matched against the name of the host as well as against
its address, so *gpu-\*.example.com*, *10.42.\**, the full name of a single host and its address are all valid
matchers. The rules are evaluated in the order in which they are written and the first matching rule decides.
Rules are separated by a semicolon because a value in *qmaster_params* can contain neither a comma nor a blank.

If the matching rule names a host group, the host is added to that host group, and the host group is created if it
does not exist yet. Queue instances for the new host then appear wherever a cluster queue uses that host group, so
a cluster queue prepared for the host group is all the configuration a new host needs. If the rule names no host
group, the host is added to the execution host list only.

The slots of the new host are set to the number of processors it reports, which is also its *num_proc* load
value, as the execution host installation would do - that installation cannot run on such a host. A value which
an administrator configures for the host afterwards is not overwritten.

Only the execution daemon of the host itself may add the host, and the host is added as an execution host and
nothing else: it does not become an administrative host, and it does not become a submit host. Every other request
from the host is refused as before until an administrator grants more. In particular the execution host
installation cannot be run on such a host, because it configures the cluster on the host's behalf and needs
administrative rights to do so. A host which joins through these rules is expected to bring a prepared
installation, from a machine image or over the network, and to start its execution daemon.

A pattern is matched against the name of the host as the master daemon resolves it, and against the address that
name resolves to. Host names are compared as everywhere else in the cluster: case-insensitively, and following the
*ignore_fqdn* and *default_domain* settings of the bootstrap file (see xxqs_name_sxx_bootstrap(5)). With
*ignore_fqdn* set to *true*, which the installation writes by default, the matcher *hostA* applies to the host
*hostA.foo.com*. A pattern which contains a domain, such as *gpu-\*.example.com*, still matches the full name of the
host in that case. With *ignore_fqdn* set to *false* and a *default_domain* configured, a plain host name without a
domain is completed with the default domain, but a pattern is not: the pattern *server-0?* does not match the host
*server-00.example.com*. Write such a pattern fully qualified, e.g. *server-0?.example.com*.

A network is matched against that address as well, which is not necessarily the address the connection comes from
if the host has more than one. The communication layer accepts a connection only if the name the host announces is
also the name its address resolves back to, unless this check has been switched off with the communication
parameter *CL_COMMLIB_TRUST_CLIENT_HOSTNAME* (see xxqs_name_sxx_bootstrap(5)). With that check switched off, a
name or address matches a claim the host makes about itself.

Only IPv4 networks are supported. A rule which contains an IPv6 network is refused when the configuration is
modified.

Enable this only for networks or host names which are under the same administrative control as the cluster itself.
A host which matches a rule can occupy a host name, appear in a host group, and run jobs from the queues of that
host group.

Example:

    qmaster_params   AUTO_ADD_HOSTS=10.42.0.0/16:@cloud;gpu-*.example.com:@gpu

***AUTO_REMOVE_HOSTS_AFTER***

How long an execution host which added itself to the cluster through *AUTO_ADD_HOSTS* may stay silent before it is
removed again. Default is 0, which switches the automatic removal off.

    AUTO_REMOVE_HOSTS_AFTER=<time>

The value is a time, written either as a number of seconds or in the form *hours:minutes:seconds*. When such a
host has been unknown to the master daemon for that long, the host is taken out of the host groups it is a member
of and deleted from the execution host list, which removes its queue instances with it. This is what keeps a host
that disappeared without shutting its execution daemon down - a cloud instance that was reclaimed, for example -
from appearing in the output of xxqs_name_sxx_qhost(1) and xxqs_name_sxx_qstat(1) for good. The master daemon also
drops the host's name and address from its host name cache, so that a new host can take over the address at once;
see *communication_params* in xxqs_name_sxx_bootstrap(5) for the cache.

A host which an administrator added is never removed, however long it has been unreachable. A host which still has
jobs running is kept until they are gone. A host group is kept even when its last member is removed from it,
because a cluster queue may be configured on it.

The time is counted from the moment the host becomes unknown, which the master daemon notices after *max_unheard*,
and the hosts are checked once a minute. The whole span between the last contact and the removal of a host is
therefore *max_unheard* plus this time plus up to a minute.

With *classic* spooling a host which added itself is no longer recognized as such after a restart of the master
daemon, and it is then not removed automatically anymore. The other spooling methods are unaffected.

Example:

    qmaster_params   AUTO_ADD_HOSTS=10.42.0.0/16:@cloud,AUTO_REMOVE_HOSTS_AFTER=00:10:00

***DISABLE_SECONDARY_DS***

Do not use this parameter. It is for internal use only. Default is *false*.

If this parameter is set, the use of all secondary data stores is disabled. This means that all requests will be 
processed using data from the primary datastore only. The mode in which the system operates is similar to Sun/Some 
Grid Engine, Univa Grid Engine or Altair Grid Engine, where there are no threads within qmaster or multiple 
additional datastore's that could be used.

Enabling this parameter in a running system will cause qmaster to complete the processing of pending requests 
using secondary data stores. Existing threads will also be allowed to finish their work using those secondary data 
stores but for new requests, they will utilize the primary datastore only.

***DISABLE_SECONDARY_DS_EXECD***

Do not use this parameter. It is for internal use only. Default is *false*

If this parameter is set, the use of all secondary data stores is disabled for requests coming from execution hosts.
(see also *DISABLE_SECONDARY_DS* to disable data stores for all incoming requests).

Enabling this parameter in a running system will cause qmaster to complete the processing of pending requests
using secondary data stores. Existing threads will also be allowed to finish their work using those secondary data
stores but for new requests, they will utilize the primary datastore only.

***DISABLE_SECONDARY_DS_READER***

Do not use this parameter. It is for internal use only. Default depends on the product version. In product versions
without automatic GDI sessions (e.g. OCS) the default is *true*, in product versions with automatic GDI sessions
(newer GCS versions) the default is *false*.

If this parameter is set to *true* then the use of those secondary data stores is disabled that could be utilized by
read-only threads. This means that all requests will be processed using data from the primary datastore only.

***ENABLE_ENFORCE_MASTER_LIMIT***

If this parameter is set then the *s_rt*, *h_rt* limit of a running job are tested and executed by the 
xxqs_name_sxx_qmaster(8) when the xxqs_name_sxx_execd(8) where the job is in unknown state.

After *s_rt* or *h_rt* limit of a job is expired then the master daemon will wait additional time defined by 
*DURATION_OFFSET* (see xxqs_name_sxx_sched_conf(5)). If the execution daemon still cannot be contacted when this 
additional time is elapsed, then the master daemon will force the deletion of the job (see `-f` of qdel(1)).

For jobs which will be deleted that way an accounting record will be created. As usage the record will contain the 
last reported online usage, when the execution daemon could contact qmaster. The failed state in the record will 
be set to 37 to indicate that the job was terminated by a limit enforcement of master daemon.

After the restart of xxqs_name_sxx_qmaster(8) the limit enforcement will at first be triggered after the double 
of the biggest *load_report_interval interval* defined in sge_conf(5) has been elapsed. This will give the execution 
daemons enough time to reregister at master daemon.

***ENABLE_FORCED_QDEL_IF_UNKNOWN***

If this parameter is set then a deletion request for a job is automatically interpreted as a forced deletion request 
(see `-f` of qdel(1)) if the host, where the job is running is in unknown state.

***ENABLE_FORCED_QDEL***

If this parameter is set, non-administrative users can force deletion of their own jobs via the `-f` option of 
qdel(1). Without this parameter, forced deletion of jobs is only allowed by the xxQS_NAMExx manager or operator.

Note: Forced deletion for jobs is executed differently depending on whether users are xxQS_NAMExx administrators 
or not. In case of administrative users, the jobs are removed from the internal database of xxQS_NAMExx immediately. 
For regular users, the equivalent of a normal qdel(1) is executed first, and deletion is forced only if the normal
cancellation was unsuccessful.

***NOTIFY_EXECDS_ON_CONF_CHANGE***

If set to *true* (the default), xxqs_name_sxx_qmaster(8) notifies the execution daemons about a change of
the configuration at once, and they fetch the new configuration right away. A change of the global
configuration is sent to all execution daemons, a change of a local configuration to the execution daemon
of that host. Execution daemons on hosts in unknown state and execution daemons without a connection to
xxqs_name_sxx_qmaster(8), e.g. stopped ones, are not notified, they get the configuration when they register.

If set to *false*, an execution daemon gets a changed configuration only with the answer to its next load
report, up to one *load_report_time* later. Until then it works with the previous configuration, e.g. it
sends its load reports in the previous interval. In very large clusters, switching off the notification
avoids that all execution daemons request their configuration from xxqs_name_sxx_qmaster(8) at the same
time after a change of the global configuration.

***FORBID_RESCHEDULE***

If this parameter is set, re-queuing of jobs cannot be initiated by the job script which is under control of the user. 
Without this parameter jobs returning the value 99 are rescheduled. This can be used to cause the job to be restarted 
at a different machine, for instance if there are not enough resources on the current one.

***FORBID_APPERROR***

If this parameter is set, the application cannot set itself to error state. Without this parameter jobs returning 
the value 100 are set to error state (and therefore can be manually rescheduled by clearing the error state). This 
can be used to set the job to error state when a starting condition of the application is not fulfilled before the
application itself has been started, or when a cleanup procedure (e.g. in the epilog) decides that it is necessary 
to run the job again, by returning 100 in the prolog, pe_start, job script, pe_stop or epilog script.

***DISABLE_AUTO_RESCHEDULING***

Note: Deprecated, may be removed in future release.  
If set to "true" or "1", the *reschedule_unknown* parameter is not taken into account.

***ENABLE_RESCHEDULE_KILL***

If set to "true" or "1", the *reschedule_unknown* parameter affects also jobs which have the rerun flag not 
activated (see the `-r y` option of qsub(1) and the *rerun* option of xxqs_name_sxx_queue_conf(5)), but
they are just finished as they can't be rescheduled.

***ENABLE_RESCHEDULE_SLAVE***

If set to "true" or "1" xxQS_NAMExx triggers job rescheduling also when the host where the slave tasks of a 
parallel job executes is in unknown state, if the *reschedule_unknown* parameter is activated.

***MAX_DS_DEVIATION***

Defines the maximum deviation in milliseconds between the main and secondary data stores. If the maximum deviation
is reached, the system forces the secondary data stores to be updated. Valid values are in the range from 0 to 5000. 
The default value is 1000.

0 means that the secondary data stores are updated immediately whenever there is an offset between the main and secondary
data stores. 5000 means that the secondary data stores are updated only when the offset is 5 seconds. In reality,
the offset can be even larger because threads that use the secondary data stores must finish their work
 before the update can be performed.

Low values prevent parallelism in `sge_qmaster`, while high values either cause client commands such as `qstat` or `qhost`
to display outdated information or cause the system to delay the response of commands that access secondary data stores
till the update is performed. 

***MAX_DYN_EC***

Sets the max number of dynamic event clients (as used by qsub -sync y and by xxQS_NAMExx DRMAA API library 
sessions). The default is set to 1000. *MAX_DYN_EC* given without a value counts as *MAX_DYN_EC=0*.

Every event client occupies one file descriptor of the `sge_qmaster` process. Those descriptors are shared with
the connections to all exec hosts and with the files `sge_qmaster` holds open itself, so the configured value is
capped by the number of file descriptors available to the process. The cap is applied at startup and again
whenever the configuration is changed, and it is derived from the soft `RLIMIT_NOFILE` limit of `sge_qmaster`:

    MAX_DYN_EC <= soft RLIMIT_NOFILE - 45

Of those 45 reserved descriptors, 20 are held back by the communication library for its own use and 25 are left
for the remainder of `sge_qmaster`. In the unusual case that fewer than 25 descriptors remain after the
communication library has taken its share, the limit becomes 1.

A configured value is only ever reduced, never raised, so a value below the cap always takes effect unchanged.
When the value does exceed the cap, it is reduced and the following message is written to the `sge_qmaster`
messages file:

    nr of dynamic event clients exceeds max file descriptor limit, setting MAX_DYN_EC=<value>

The value that finally takes effect is logged as:

    max dynamic event clients is set to <value>

The cap is an upper bound, not a recommendation. Since the same descriptors also serve the connections to all
exec hosts, the number of dynamic event clients should be kept well below it - not more than half of the file
descriptors available to `sge_qmaster` is a reasonable guideline.

To allow more dynamic event clients, raise the file descriptor limit of the `sge_qmaster` process before
increasing *MAX_DYN_EC*. When `sge_qmaster` is started by systemd its limits come from the unit file, not from
`/etc/security/limits.conf`; the unit file shipped with xxQS_NAMExx sets `LimitNOFILE=65536`. A site-wide
default can be set with `DefaultLimitNOFILE=` in `/etc/systemd/system.conf`. Outside systemd, use `ulimit -n`
in the startup environment. No setting may exceed the kernel's `fs.nr_open` sysctl, commonly 1048576.

A soft `RLIMIT_NOFILE` limit below 32 is rejected by the communication library with "operating system provides
too few file descriptors (at least 32 are required)" and `sge_qmaster` cannot set up communication at all.

***MAX_RSMAP_IDS***

Limits how many resource map ids xxQS_NAMExx creates implicitly when a *RSMAP* complex value on an exec host is
written as a bare amount. `complex_values GPU=4` is read as four instances named 0 to 3 and is stored, and
displayed by `qconf -se`, as `GPU=4(0-3)`; see xxqs_name_sxx_complex(5). Valid values are in the range from 0 to
1048576. The default value is 512.

Every id is one entry of the exec host object, so it occupies memory in `sge_qmaster`, is written to the spool
and travels with the object whenever it is transferred. The limit exists to keep a mistyped or simply very large
amount from doing that at scale. An amount above the limit is rejected with

    RSMAP "<name>" would create <amount> ids implicitly, which exceeds the limit of <limit> - list the ids
    explicitly or raise MAX_RSMAP_IDS in qmaster_params

and the exec host is not modified. Listing the ids explicitly is not affected by this setting. An explicit id list
holds at most 1048576 instances, the upper bound of *MAX_RSMAP_IDS*, whatever the setting is.

0 switches the implicit ids off, so that a *RSMAP* value written as a bare amount is rejected outright. Use this
if the ids should always be spelled out by the administrator, for instance because the instance names have to
match device names on the host.

The limit is applied when an exec host is added or modified and when exec hosts are read from the spool at
startup. Raising it therefore also lets existing hosts that were configured with a large bare amount be
expanded on the next start of `sge_qmaster`.

***MONITOR_TIME*** 

Specifies the time interval when the monitoring information should be printed. The monitoring is disabled by 
default and can be enabled by specifying an interval. The monitoring is per thread and is written to
the messages file or displayed by the `qping -f` command line tool. Example: *MONITOR_TIME=0:0:10* generates and 
prints the monitoring information approximately every 10 seconds. The specified time is a guideline only and not 
a fixed interval. The interval that is actually used is printed. In this example, the interval could be anything 
between 9 seconds and 20 seconds.

***LOG_MONITOR_MESSAGE*** 

Monitoring information is logged into the messages files by default. This information can be accessed via by 
qping(1). If monitoring is always enabled, the messages files can become quite large. This switch disables logging 
into the messages files, making `qping -f` the only source of monitoring data.

***PROF_SIGNAL***

Profiling provides the user with the possibility to get system measurements. This can be useful for debugging or 
optimization of the system. The profiling output will be done within the messages file.

Enables the profiling for qmaster signal thread. (e.g. PROF_SIGNAL=true)

***PROF_WORKER***

Enables the profiling for qmaster worker threads. (e.g. PROF_WORKER=true)

***PROF_LISTENER*** 

Enables the profiling for qmaster listener threads. (e.g. PROF_LISTENER=true)

***PROF_DELIVER***

Enables the profiling for qmaster event deliver thread. (e.g. PROF_DELIVER=true)

***PROF_TEVENT***

Enables the profiling for qmaster timed event thread. (e.g. PROF_TEVENT=true)

Please note, that the cpu utime and stime values contained in the profiling output are not per thread cpu times. 
These cpu usage statistics are per process statistics. So the printed profiling values for cpu mean "cpu time 
consumed by sge_qmaster (all threads) while the reported profiling level was active".

***STREE_SPOOL_INTERVAL*** 

Sets the time interval for spooling the sharetree usage. The default is set to 00:04:00. The setting accepts 
colon-separated string or seconds. There is no setting to turn the sharetree spooling off. (e.g. 
STREE_SPOOL_INTERVAL=00:02:00)

***MAX_JOB_DELETION_TIME***

Sets the value of how long the qmaster will spend deleting jobs. After this time, the qmaster will continue with 
other tasks and schedule the deletion of remaining jobs at a later time. The default value is 3 seconds, and will be 
used if no value is entered. The range of valid values is \> 0 and \<= 5. (e.g. MAX_JOB_DELETION_TIME=1)

***gdi_timeout***

Sets how long a client waits for the answer to a gdi request. The default value is set to 60 seconds. 
After this time, the communication library will retry, if *gdi_retries* is configured, receiving the gdi request. 
In case of not configured "gdi_retries" the communication will return with a "gdi receive failure" (e.g.
gdi_timeout=120 will set the timeout time to 120 sec) Configuring no gdi_timeout value, the value defaults to 60 sec.
A client receives the value from sge_qmaster(8) when it connects; the value applies already to the first request
of the client and does not need *gdi_retries*. It applies to all clients alike, qdel(1) included.

***gdi_retries***

Sets how often the gdi receive call will be repeated until the gdi receive error appears. The default is set to 0. 
In this case the call will be done 1 time with no retry. Setting the value to -1 the call will be done permanently. 
In combination with gdi_timeout parameter it is possible to configure a system with eg. slow NFS, to make sure that 
all jobs will be submitted. (e.g. gdi_retries=4)

***cl_ping***

Turns on/off a communication library ping. This parameter will create additional debug output. This output shows 
information about the error messages which are returned by communication and it will give information about the 
application status of the qmaster. eg, if it's unclear what's the reason for gdi timeouts, this may show you some
useful messages. The default value is false (off) (e.g cl_ping=false)

***SCHEDULER_TIMEOUT***

Setting this parameter allows the scheduler GDI event acknowledge timeout to be manually configured to a specific 
value. Currently, the default value is 10 minutes with the default scheduler configuration and limited between 600 
and 1200 seconds. Value is limited only in case of default value. The default value depends on the current scheduler
configuration. The *SCHEDULER_TIMEOUT* value is specified in seconds.

***jsv_timeout***

This parameter measures the response time of the server JSV. In the event that the response time of the JSV is 
longer than the timeout value specified, this will cause the JSV to be re-started. The default value for the timeout 
is 10 seconds and if modified, must be greater than 0. If the timeout has been reach, the JSV will only try to 
re-start once, if the timeout is reached again an error will occur.

***jsv_threshold***

The threshold of a JSV is measured as the time it takes to perform a server job verification. If this value is 
greater than the user defined value, it will cause logging to appear in the qmaster messages file at the INFO level. 
By setting this value to 0, all jobs will be logged in the qmaster messages file. This value is specified in 
milliseconds and has a default value of 5000.

***OLD_RESCHEDULE_BEHAVIOR***

Beginning with version 8.0.0 of Univa Grid Engine the scheduling behavior changed for jobs that are rescheduled by 
users. Rescheduled jobs will not be put at the beginning of the pending job list anymore. The submit time of those 
jobs is set to the end time of the previous run. Due to that those rescheduled jobs will be appended at the end of
the pending job list as if a new job would have been submitted. To achive the old behaviour the paramter 
*OLD_RESCHEDULE_BEHAVIOR* has to be set. Please note that this parameter is declared as deprecated. So it
might be removed with next minor release.

***OLD_RESCHEDULE_BEHAVIOR_ARRAY_JOB***
As soon as a array job task gets scheduled all remaining pending tasks of that job will be 
put at the end of the pending job list. To achive the old scheduling behavior the paramter 
*OLD_RESCHEDULE_BEHAVIOR_ARRAY_JOB* has to be set. Please note that this parameter is declared as
deprecated. So it might be removed with next minor release.

***ENABLE_SUBMIT_LIB_PATH*** and ***ENABLE_SUBMIT_LD_PRELOAD***

Both parameters have no effect any more. They are still accepted, so that a configuration which carries them does
not have to be changed.

Environment variables like *LD_PRELOAD* and *LD_LIBRARY_PATH* used to be removed from a submission unless one of
these two parameters allowed them, and the two were commonly set to *TRUE* because jobs need such variables. They
reach the job now: a job runs as its owner, who may set whatever environment they like.

What they were meant to protect are the administrative procedures of a job - *prolog*, *epilog*, the PE *start*
and *stop* procedure - because those can be configured to run as another user, root among them, while they are
started with the environment of the job. The execution daemon protects them directly instead: a procedure which
does not run as the job owner is started without the variables which make the dynamic loader, the C library or
the shell read code or data from a path the submitter chose. The set is

    LD_PRELOAD LD_AUDIT LD_LIBRARY_PATH LD_LIBRARY_PATH_32 LD_LIBRARY_PATH_64
    LD_ORIGIN_PATH LD_CONFIG LIBPATH SHLIB_PATH DYLD_LIBRARY_PATH
    DYLD_INSERT_LIBRARIES GCONV_PATH LOCPATH NLSPATH BASH_ENV ENV
    HSA_TOOLS_LIB ROCM_PATH RDC_LOG

A procedure which runs as the job owner, which is the default, keeps them, as does the job itself and every task
of a parallel job.

Note that *SET_LIB_PATH* (see *execd_params* below) has the execution daemon put its own library path into the
environment of the job. That value is dropped for a procedure of another user as well, because it reaches the
procedure under the same name. A procedure which needs a library path has to set it itself.

In general the correct job environment should be set up in the job script or in a prolog, making the use of the
`-v` or `-V` option for this purpose unnecessary.

Changing *qmaster_params* will take immediate effect, except *gdi_timeout*, *gdi_retries*, *cl_ping*, these will
take effect only for new connections. The default for *qmaster_params* is *NONE*.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## execd_params

This is used for passing additional parameters to the xxQS_NAMExx execution daemon. The following values are recognized:

***ACCT_RESERVED_USAGE*** 

If this parameter is set to true, the usage of reserved resources is used for the accounting entries *cpu*, *mem* 
and *io* instead of the measured usage.

***ENABLE_HWLOC***

If this parameter is set to *true* (default), the execution daemon will use the HWLOC library to detect the hardware 
topology of the execution host if the HWLOC library is available on the host. If the parameter is set to *false*, 
the HWLOC library will not be used even if it is available. Disabling the HWLOC library can be useful 
if the library causes problems on a specific host (incorrect detection of the hardware topology, performance issues, etc.).
Disabling the HWLOC library will also disable the support for CPU binding of jobs on that host. This means that
jobs with binding requests will not be started on that host. If an administrator wants to allow starting jobs with 
CPU binding requests, the *binding_params* parameter *on_any_host* has to be set to *true*.
Please note that changing the *ENABLE_HWLOC* parameter requires a restart of the execution daemon.

***IGNORE_NGROUPS_MAX_LIMIT***

If a user is assigned to *NGROUPS_MAX-1* supplementary groups so that xxQS_NAMExx is not able to add an addition one 
for job tracking then the job will go into error state when it is started. Administrators that want prevent the 
system doing so can set this parameter. In this case the NGROUPS_MAX limit is ignored and the additional group (see
*gid_range*) is not set. As a result for those jobs no online usage will be available. Also, the parameter 
*ENABLE_ADDGRP_KILL* will have no effect. Please note that it is not recommended to use this parameters. Instead, the 
group membership of the submit user should be reduced.

***KEEP_ACTIVE***

During normal operation, the spool directory for a job on the execution host is removed after a job terminates. This
has the consequence that also low level information about the job execution is removed. To change this behavior, the
parameter *KEEP_ACTIVE* can be set to *true* or *error*. *true* means that the spool directory is not removed 
independent if the job terminated with or without error. *error* means that the spool directory is not removed 
for failing jobs only. The default value is *false*. In this case the spool directory is removed for all jobs at the end
of the job execution.

This parameter provides a way to debug failing jobs by keeping the spool directory. It is not recommended to set this
parameter to *true* for productive systems, because it can lead to a large number of spool directories on the execution
hosts. To get rid of all kept spool directories, the administrator can set the parameter to *false*. This will trigger
the deletion of all previously kept spool directories within the first minute after an execution daemon has received 
the new setting.

Different from the boolean parameters, which count as *true* when given without a value, *KEEP_ACTIVE* given
without a value counts as *false*.

***PTF_MIN_PRIORITY, PTF_MAX_PRIORITY***

The maximum/minimum priority which xxQS_NAMExx will assign to a job. Typically, this is a negative/positive value in 
the range of -20 (maximum) to 19 (minimum) for systems which allow setting of priorities with the nice(2) system 
call. Other systems may provide different ranges.  
The default priority range (varies from system to system) is installed either by removing the parameters or by 
setting a value of -999. See the "messages" file of the execution daemon for the predefined default value on your 
hosts. The values are logged during the startup of the execution daemon. A parameter given without a value counts as 0,
not as the default.

***PROF_EXECD***

Enables the profiling for the execution daemon. (e.g. PROF_EXECD=true)

***NOTIFY_KILL***  

The parameter allows you to change the notification signal for the signal SIGKILL (see `-notify` option of qsub(1)). 
The parameter either accepts signal names (use the `-l` option of kill(1)) or the special value *NONE*. If set to 
*NONE*, no notification signal will be sent. If it is set to *TERM*, for instance, or another signal name then
this signal will be sent as notification signal.

***NOTIFY_SUSP***

With this parameter it is possible to modify the notification signal for the signal SIGSTOP (see `-notify` parameter 
of qsub(1)). The parameter either accepts signal names (use the `-l` option of kill(1)) or the special value *NONE*. 
If set to *NONE*, no notification signal will be sent. If it is set to *TSTP*, for instance, or another signal name 
then this signal will be sent as notification signal.

***SHARETREE_RESERVED_USAGE*** 

Note: Deprecated, may be removed in future release. If this parameter is set to true, the usage of reserved resources is
taken for the xxQS_NAMExx share tree consumption instead of measured usage.  

Note: When running tightly integrated jobs with *SHARETREE_RESERVED_USAGE* set, and with having *accounting_summary*
enabled in the parallel environment, reserved usage will only be reported by the master task of the parallel job. 
No per parallel task usage records will be sent from execd to qmaster, which can significantly reduce load on 
qmaster when running large tightly integrated parallel jobs.

Note: The setting only affects the usage reporting. It does not affect the monitoring of limits which is still based
on the real usage of the job.

***USE_QSUB_GID***

If this parameter is set to true, the primary group ID active when a job was submitted will be used as the primary 
group ID for job execution. If the parameter is not set (default), the primary group ID defined for the job owner is used. 
The information will be taken from the configured directory service on the execution node. If no such service is
available, then it is usually taken from the host's `passwd` file.

This feature is only available for jobs submitted via `qsub`, `qrsh`, and `qmake`. It only works for `qrsh` and 
`qmake` jobs if the underlying transport mechanism is either `builtin` (default) or if provided `rsh` and `rshd` 
components provided with xxQS_NAMExx are used.

***S_DESCRIPTORS, H_DESCRIPTORS, S_MAXPROC, H_MAXPROC, S_MEMORYLOCKED, H_MEMORYLOCKED, S_LOCKS, H_LOCKS***

Specifies soft and hard resource limits as implemented by the setrlimit(2) system call. See this manual page on 
your system for more information. These parameters complete the list of limits set by the RESOURCE LIMITS parameter 
of the queue configuration as described in xxqs_name_sxx_queue_conf(5). Unlike the resource limits in the queue configuration,
these resource limits are set for every job on this execution host. If a value is not specified, the resource limit 
is inherited from the execution daemon process. Because this would lead to unpredicted results, if only one limit 
of a resource is set (soft or hard), the corresponding other limit is set to the same value.  
When the execution daemon is started by systemd, the limits it inherits come from its unit file and not from
`/etc/security/limits.conf`. A unit file without a `LimitNOFILE=` setting gets systemd's default soft limit of
1024 file descriptors, which then applies to every job on the host unless *S_DESCRIPTORS* / *H_DESCRIPTORS* are
set here. The unit file shipped with xxQS_NAMExx carries a commented-out `LimitNOFILE=` line for that reason.  
*S_DESCRIPTORS* and *H_DESCRIPTORS* specify a value one greater than the maximum file descriptor number that can 
be opened by any process of a job. *S_MAXPROC* and *H_MAXPROC* specify the maximum number of processes that
can be created by the job user on this execution host *S_MEMORYLOCKED* and *H_MEMORYLOCKED* specify the maximum 
number of bytes of virtual memory that may be locked into RAM.  
*S_LOCKS* and *H_LOCKS* specify the maximum number of file locks any process of a job may establish.  
All of these values can be specified using the multiplier letters k, K, m, M, g and G, see xxqs_name_sxx_types(1) 
for details. A parameter given without a value, or with an empty value, sets the limit to infinity
(*S_DESCRIPTORS* and *H_DESCRIPTORS* to their maximum of 65535).

***INHERIT_ENV***

This parameter indicates whether the shepherd should allow the environment inherited by the execution daemon from 
the shell that started it to be inherited by the job it's starting. When true, any environment variable that is set 
in the shell which starts the execution daemon at the time the execution daemon is started will be set in the
environment of any jobs run by that execution daemon, unless the environment variable is explicitly overridden, such 
as PATH or LOGNAME. If set to false, each job starts with only the environment variables that are explicitly passed 
on by the execution daemon, such as PATH and LOGNAME. The default value is true.

***SET_LIB_PATH***

This parameter tells the execution daemon whether to add the xxQS_NAMExx shared library directory to the library 
path of executed jobs. If set to true, and INHERIT_ENV is also set to true, the xxQS_NAMExx shared library 
directory will be prepended to the library path which is inherited from the shell which started the execution 
daemon. If INHERIT_ENV is set to false, the library path will contain only the xxQS_NAMExx shared library 
directory. If set to false, and INHERIT_ENV is set to true, the library path exported to the job will be the one
inherited from the shell which started the execution daemon. If INHERIT_ENV is also set to false, the library 
path will be empty. After the execution daemon has set the library path, it may be further altered by the 
shell in which the job is executed, or by the job script itself. The default value for SET_LIB_PATH is false.

***ENABLE_ADDGRP_KILL*** 

If this parameter is set then xxQS_NAMExx uses the supplementary group ids (see *gid_range*) to identify all 
processes which are to be terminated when a job is deleted, or when xxqs_name_sxx_shepherd(8) cleans up after 
job termination.

***PDC_INTERVAL***  

This parameter defines the interval how often the PDC (Portable Data Collector) is executed by the execution 
daemon. The PDC is responsible for enforcing the resource limits s_cpu, h_cpu, s_vmem and h_vmem (see
xxqs_name_sxx_queue_conf(5)) and job usage collection. The parameter can be set to a time_specifier (see 
xxqs_name_sxx_types(5)) , to *PER_LOAD_REPORT* or to *NEVER*. If this parameter is set to *PER_LOAD_REPORT* the PDC is
triggered in the same interval as *load_report_time* (see above). If this parameter is set to *NEVER* the PDC run is 
never triggered. The default is 1 second.  
Note: A PDC run is quite compute extensive may degrade the performance of the running jobs. But if the PDC runs less 
often or never the online usage can be incomplete or totally missing (for example online usage of very short running 
jobs might be missing) and the resource limit enforcement is less accurate or would not happen if PDC is turned of 
completely.

***ENABLE_SYSTEMD***

If this parameter is set,
and an execution hosts supports systemd, then jobs will be started in a systemd scope. This allows the execution daemon to
manage the job's processes as a group, which is useful for resource management and job control.

This parameter is set to true by default, meaning that on hosts that support systemd, jobs will be started in a systemd scope. If a host does not support systemd, then this parameter will be ignored.

Some features of the systemd integration depend on the systemd version and the cgroup version of the host:

| Feature | Prerequisite | Without the prerequisite |
|--------------------------|------------------------|------------------------------------------|
| *OOMPolicy=kill* on the job scope, see *h_rss* in xxqs_name_sxx_queue_conf(5) | systemd 252, cgroup v2 | The memory cgroup OOM killer kills single processes of a job instead of the whole job, and an OOM kill is not reported in the accounting record. |
| *MemoryHigh* of the job scope from *s_rss* and *s_vmem* | cgroup v2 | *s_rss* and *s_vmem* are not applied as a limit of the job scope. |
| *AllowedCPUs* of the job scope from the core binding | cgroup v2 | xxqs_name_sxx_shepherd(8) binds the processes of the job to their cores itself. |
| Freezing the job scope to suspend a job | systemd 250, cgroup v2 | A job is suspended by sending SIGSTOP to its processes. |

At startup, xxqs_name_sxx_execd(8) logs one message in its messages file for each of these features that
is not available on its host, e.g.

    cgroup v1 does not support MemoryHigh on job scopes, it needs cgroup v2 - s_rss and s_vmem are not applied as a limit of the job scope

When *ENABLE_SYSTEMD* is switched on again, the messages are logged again.

***SYSTEMD_TIMEOUT***

This parameter limits the time a single call from the execution daemon to systemd may take.
SYSTEMD_TIMEOUT is a time value (see xxqs_name_sxx_queue_conf(5) for a definition of the syntax of
time values). The default value is 2 seconds.

These calls are made from the main loop of the execution daemon, which waits for each of them to
return. A systemd that has stopped answering, for example because the system bus is saturated,
delays the daemon by at most this value per call; the call then fails and the online usage of that
interval is not collected. A larger value makes the daemon wait longer for a slow systemd, a
smaller one makes it give up sooner.

The value applies to hosts that support systemd and is ignored on other hosts.

***MEMORY_MAX_FACTOR***

On a host where the jobs run under systemd control, xxqs_name_sxx_shepherd(8) sets *MemoryMax* of
the job's scope to the lower of *h_rss* and *h_vmem*, and *MemoryHigh* to the lower of *s_rss* and
*s_vmem* (see xxqs_name_sxx_queue_conf(5)). The kernel then enforces the memory limit itself: when
the job reaches it, the memory cgroup OOM killer kills the job, and xxqs_name_sxx_execd(8) does not
see the job exceed its limit.

MEMORY_MAX_FACTOR is a number which *MemoryMax* and *MemoryHigh* are multiplied by:

- *1* : This is the default. *MemoryMax* and *MemoryHigh* are the limits of the job.
- A value greater than 1, e.g. *1.5* : *MemoryMax* and *MemoryHigh* are the limits multiplied by the
  factor. xxqs_name_sxx_execd(8) kills a job which exceeds *h_rss* or *h_vmem*, and the job ends as
  a limit violation, as on a host without systemd. The kernel limit only stops a job which grows
  faster than xxqs_name_sxx_execd(8) can see it.
- *0* : Neither *MemoryMax* nor *MemoryHigh* is set, the memory limits are enforced only by
  xxqs_name_sxx_execd(8).

Other values are invalid, and the default is used instead.

With a factor other than 1, consider:

- xxqs_name_sxx_execd(8) compares the usage with the limits in the interval of *PDC_INTERVAL*. A
  peak between two checks is detected where the kernel records the peak usage of the job's scope
  (see *h_rss* in xxqs_name_sxx_queue_conf(5)), but the job is killed only at the next check. Until
  then it can use much more memory than its limit; without a kernel limit it can exhaust the memory
  of the host and trigger the global OOM killer, which might kill other processes.
- When the usage is collected via systemd (see *USAGE_COLLECTION*), the rss of a job is the memory
  charged to its scope, which includes the page cache of the files the job has read or written.
  Without a kernel limit the page cache is reclaimed only when the host runs short of memory, so a
  job doing a lot of I/O can exceed *h_rss* although its processes use much less memory. Set
  *USAGE_COLLECTION* to *PDC* on such hosts, then rss is the sum of the resident memory of the job's
  processes.

The value applies to hosts that support systemd and is ignored on other hosts. A changed value
applies to jobs started afterwards.

***SCRIPT_TIMEOUT***

This parameter allows to configure the allowed runtime of execution side scripts like prolog, epilog, and the PE 
start and stop procedure. SCRIPT_TIMEOUT is a time value (see xxqs_name_sxx_queue_conf(5) for a
definition of the syntax of time values). The default value is 120 seconds.

Changing *execd_params* will take effect after it was propagated to the execution daemons. The propagation is done 
in one load report interval. The default for *execd_params* is none.

The global configuration entry for this value may be overwritten by the execution host local configuration.

***USAGE_COLLECTION***

This parameter controls how xxqs_name_sxx_execd collects the online usage information of jobs. The following values are recognized:

- *FALSE* : No online usage information is collected. Use with care, this also disables limit enforcement for *s_cpu*, *h_cpu*, *s_rss*, *h_rss*, *s_vmem*, and *h_vmem*.
- *PDC* : Online usage information is collected by the PDC (Portable Data Collector) mode, even if Systemd is available.
- *HYBRID* : Hybrid mode, where online usage information is both gathered via Systemd (if available) and the PDC. Use this mode, when your jobs are controlled by systemd, but you also want to collect usage information for jobs that is not available via Systemd, e.g., vmem, maxvmem, io, ioops, and iow.
- *TRUE* : This is the default mode. Online usage information is collected via Systemd if the host supports Systemd and *ENABLE_SYSTEMD* is set to *TRUE* (which is the default). It is collected by the PDC (Portable Data Collector) if the host does not support Systemd or if *ENABLE_SYSTEMD* is set to *FALSE*. Where Systemd is used, the values it does not deliver - *vmem*, *maxvmem*, *io*, *ioops* and *iow* - stay empty; use *HYBRID* if they are needed. Without *vmem* the execution daemon cannot compare the combined virtual memory of a job against *s_vmem* and *h_vmem*; on a systemd host those two limits then act as a per process limit and as the *MemoryHigh* and *MemoryMax* of the job's scope, which bound resident memory rather than address space (see xxqs_name_sxx_queue_conf(5)).

*USAGE_COLLECTION* given without a value, or with a value not listed above, counts as *FALSE*.

***ENABLE_MEM_DETAILS***

When this parameter is set to *TRUE*, then additional memory usage information is collected for each job:

* pss (proportional set size) and maxpss (maximum proportional set size)
* pmem (private memory size)
* smem (shared memory size)

These memory values are reported in the online usage information (`qstat -j jobid`),
and maxpss is added to the accounting records (and reported by `qacct -j jobid`).

The *ENABLE_MEM_DETAILS* reporting can add a significant load on the sge_execd(8), as the values are retrieved from
the /proc/pid/smaps files of the job processes. The smaps files can be quite large, and reading them can be slow,
especially for jobs with many processes and consuming a lot of memory.

The default value is *FALSE*.
In order for memory details to be reported, *USAGE_COLLECTION* must be set to *HYBRID* or *PDC*.

This setting is available in Gridware Cluster Scheduler only.

## reporting_params

Used to define the behavior of reporting modules in the xxQS_NAMExx qmaster. Changes to the *reporting_params* 
takes immediate effect. The following values are recognized:

***accounting***

If this parameter is set to true, the accounting file is written. The accounting file is prerequisite for using 
the *qacct* command.

***reporting***  

If this parameter is set to true, the reporting file is written. The reporting file contains data that can be used 
for monitoring and analysis, like job accounting, job log, host load and consumables, queue status and consumables 
and sharetree configuration and usage. Attention: Depending on the size and load of the cluster, the reporting 
file can become quite large. Only activate the reporting file if you have a process running that will consume the 
reporting file! See  xxqs_name_sxx_reporting(5) for further information about format and contents of the
reporting file.

***monitoring***

If this parameter is set to true, the monitoring file is written. The monitoring file contains metrics about the xxQS_NAMExx qmaster's threads. 

See xxqs_name_sxx_monitoring(5) for further information about format and contents of the monitoring file.

***flush_time***  

Contents of the reporting file are buffered in the xxQS_NAMExx qmaster and flushed at a fixed interval. This 
interval can be configured with the *flush_time* parameter. It is specified as a time value in the format HH:MM:SS. 
Sensible values range from a few seconds to one minute. Setting it too low may slow down the qmaster. Setting it 
too high will make the qmaster consume large amounts of memory for buffering data.

***accounting_flush_time***  

Contents of the accounting file are buffered in the xxQS_NAMExx qmaster and flushed at a fixed interval. This 
interval can be configured with the *accounting_flush_time* parameter. It is specified as a time value
in the format HH:MM:SS. Sensible values range from a few seconds to one minute. Setting it too low may slow 
down the qmaster. Setting it too high will make the qmaster consume large amounts of memory for buffering
data. Setting it to 00:00:00 will disable accounting data buffering; as soon as data is generated, it will be 
written to the accounting file. If this parameter is not set, the accounting data flush interval will
default to the value of the *flush_time* parameter.

***sync_write***

If set to *true*, contents of the accounting, reporting and monitoring files are flushed to stable storage
(via *fsync*(2)) before the file is closed at the end of each flush cycle. This can prevent NFSv3 "Stale
file handle" errors during file close on clusters where the accounting/reporting file is written on an NFSv3
mount and is rotated or archived by an external process on a different host. The default is *false*.
Enabling *sync_write* has a performance impact; combining it with *accounting_flush_time=00:00:00* is not
recommended, as it will trigger a fsync per accounting record.

***joblog***  

If this parameter is set to true, the reporting file will contain job logging information. See  
xxqs_name_sxx_reporting(5) for more information about job logging.

***sharelog***  

The xxQS_NAMExx qmaster can dump information about sharetree configuration and use to the reporting file. The 
parameter *sharelog* sets an interval in which sharetree information will be dumped. It is set in the format 
HH:MM:SS. A value of 00:00:00 configures qmaster not to dump sharetree information. Intervals of several minutes 
up to hours are sensible values for this parameter. See xxqs_name_sxx__reporting(5) for further information 
about sharelog.

***log_consumables***  

This parameter controls writing of consumable resources to the reporting file. When set to *log_consumables=true* 
information about all consumable resources (their current usage and their capacity) will be written to the 
reporting file, whenever a consumable resource changes either in definition, or in capacity, or when the usage 
of an arbitrary consumable resource changes. When *log_consumables* is set to false (default), only those 
variables will be written to the reporting file, that are configured in the *report_variables* in the exec host
configuration and whose definition or value actually changed. This parameter is deprecated and will get removed 
in the next major release. See  xxqs_name_sxx_host_conf(5) for further information about *report_variables*.

***old_accounting*** 

This parameter controls the output format of the accounting file. If not specified or set to default (*false*) 
then the new one-line JSON file format is used formatting each accounting record as JSON structure
in one line. If it is set to *true* then the old file format is used having one line per accounting record 
with attributes separated by colon. The old file format is kept for compatibility reasons. Please note that
extensions to the accounting attributes are only made in the new format and that the old format is considered 
deprecated and will eventually be removed in a future version.

***old_reporting***

This parameter controls the output format of the reporting file. If not specified or set to default (*false*) then 
the new one-line JSON file format is used formatting each reporting record as JSON structure in one line. If it is 
set to *true* then the old file format is used having one line per reporting record with attributes separated by colon.
The old file format is kept for compatibility reasons. Please note that extensions to the accounting and reporting 
attributes are only made in the new format and that the old format is considered deprecated and will eventually be 
removed in a future version.

***usage_patterns***

This parameter allows to add arbitrary usage values to the accounting file and to accounting
records in the reporting file.  The format is:

    <name>:<expression>[;<name>:<expression> [;...]]  

*name* is an arbitrary name characterizing the usage values defined by *expression*. For the semantics of 
expression (see xxqs_name_sxx_types(1) ).  

*name* becomes the name of a usage container in the accounting record, next to the built-in containers
*rusage* and *eusage* (see xxqs_name_sxx_accounting(5)). The names *rusage*, *eusage* and *usage* are
therefore reserved, and every *name* may be given only once. Both rules ignore the case of letters.
A configuration violating them is rejected. If such a configuration was stored by an earlier version,
the affected groups are ignored and an error is written to the messages file.

Custom usage values, e.g. written to the file *$SGE_JOB_SPOOL_DIR/usage* by a prolog or epilog as
*name=value* lines, have to be numbers. *true* and *false* (in any case) are accounted as 1 and 0.
A value which is not a number is left out of the usage of the job, and xxqs_name_sxx_execd(8) writes
a warning naming the job, the variable and the value to its messages file.

Examples:

    usage_patterns=gpu:nvidia.*
    usage_patterns=gpu:nvidia.*|amd.*  
    usage_patterns=gpu:nvidia.*;power:power-*

***online_usage***

When set to a non-empty value, xxQS_NAMExx writes a continuous stream of *online_usage* records to the
JSONL reporting file. One record is generated for every job report received by xxqs_name_sxx_qmaster(8)
from xxqs_name_sxx_execd(8) for a running job. The value of this parameter selects which usage variables
shall be included in each record. The format is:

    <var>[|<var>[|...]]

Variables are separated by `|`. There is no closed list of accepted names: any token that is a valid
xxQS_NAMExx *complex_name* (see xxqs_name_sxx_types(1)) is accepted by the configuration parser.
A record will carry only those configured variables that the execution daemon actually reports for
the job — names the execd does not report are silently skipped. The set of variables reported by
xxqs_name_sxx_execd(8) today includes *cpu*, *mem*, *io*, *iow*, *ioops*, *vmem*, *maxvmem*, *rss*,
*maxrss*, *pss*, *maxpss*, *smem*, *pmem*, *wallclock*.

Examples:

    online_usage=cpu|mem|maxvmem|wallclock
    online_usage=cpu|mem|io|iow|ioops|vmem|rss|maxrss

If the parameter is absent or set to an empty value, no *online_usage* records will be written. This
is the default — the feature must be opted into explicitly.

For tightly-integrated parallel jobs the granularity of *online_usage* records follows the same
convention as the accounting record: if the parallel environment has *accounting_summary* set to
*TRUE*, one record per ja_task is written and pe_task usage is aggregated into it; otherwise one
record is written per pe_task (and one for the master task).

*online_usage* records are written only to the new JSONL reporting file. The deprecated colon-separated
reporting file (see *old_reporting*) does not carry *online_usage* records.

See xxqs_name_sxx_reporting(5) for the *online_usage* record schema.

## binding_params

Used to define default binding behavior of jobs in the xxQS_NAMExx qmaster. Changes to the *binding_params* takes immediate effect. The following values are recognized:

***default_unit*** 

default is *C*. Defines the default binding unit for implicit binding requests if they are enabled via *implicit* 
parameter.

***filter***

default is *NONE*. Can be set to *first_core* to disallow binding to the first core of the first socket. This reserves
that core for other activities on compute nodes (other processes, interrupt handling, IO, ...)

***implicit***

default is *false*.  Allows enabling implicit binding requests for jobs that do not have explicit binding requests.  
For jobs with implicit request the binding amount will correspond to the amount of slots. Implicit binding unit is
defined by default_unit.

***mode*** 
default is *DEFAULT*. Influences the topology reporting of the execution hosts. Possible values are: 
*DEFAULT*, *OCS* and *GCS*. In Open Cluster Scheduler (OCS) the value for *DEFAULT* correspond with *OCS* mode. In Gridware
Cluster Scheduler (GCS) the value for *DEFAULT* corresponds to *GCS* mode. 
The Gridware Cluster Scheduler product allows to change the mode to *OCS* so that the products topology reporting
remains compatible to OCS installations. In *OCS* mode memory units (NUMA nodes or CPU caches) are not reported.
*GCS* mode is not available in Open Cluster Scheduler installations. Attempts to set the mode to *GCS* in OCS installations
will be ignored.
Changing this parameter requires a restart of the sge_qmaster(8) process to take effect.

***on_any_host***

default is *true*. Enables scheduling of jobs with binding request to hosts that do not report topology information 
or that do not support binding.

## gdi_request_limits

This parameter is a global configuration setting used to protect the xxqs_name_sxx_qmaster(8) daemon against denial-of-service attacks caused by excessive GDI requests.

It allows the administrator to limit incoming GDI requests from users without manager privileges, based on request attributes.

The syntax of this parameter is as follows:

    gdi_request_limits := limit_rule [ ',' limit_rule ]* | 'NONE' .

Multiple *limit_rule*'s can be specified separated by commas. They will be evaluated from left to right. The first matching rule for an incoming request is used by xxqs_name_sxx_qmaster(8) to decide whether or not to accept the request. Each *limit_rule* has the following syntax:

    limit_rule := source ':' type ':' object ':' user ':' host '=' limit .

Each section of the limit rule that is separated by a colon allows you to filter for requests with the corresponding request attributes. Each limit rule ends with an equal sign followed by the limit value (a positive integer). That integer specifies the requests per second that are accepted.

The following request characteristics can be used:

- *source* : The source of the request. Possible values are names of command line tools names such as *qsub*, *qstat*, *qalter*. *qconf*, *qhost*, ... that send GDI requests.
- *type* : The type of the request can be either *ADD*, *MOD*, *DEL* or *GET* for object specific CRUD operations. Requests that do not map onto one of these four directly are interpreted as the one that describes what they do to the data: trigger requests that are intended to trigger a specific action in the qmaster (such as startup/shutdown actions) are interpreted as *MOD* requests, requests that copy an existing object (qresub(1)) as *ADD* requests, and requests that replace a whole list of objects (qconf(1) *-mrqs* without a name) as *MOD* requests.
- *object* : The object of the request. Possible values are
  - *JOB* : Job
  - *CQUEUE* : Cluster Queue
  - *AHOST*, *EHOST*, *SHOST* : Admin, Execution, Submission Host
  - *SHARETREE* : Share Tree
  - *ECLIENT* : Event Clients
  - *CPLX* : Complex
  - *CONF* : Configuration
  - *MANAGER*, *OPERATOR* : Manager, Operator
  - *PE* : Parallel Environment
  - *SCHED_CONF* : Scheduler Configuration
  - *USER* : User
  - *USER_SET* : User Sets
  - *PRJ* : Projects
  - *STREE* : Share Tree
  - *CKPT* : Checkpointing Environment
  - *CAL* : Calendar
  - *HGROUP* : Host Group
  - *RQS* : Resource Quota Set
  - *AR* : Advance Reservation
- *host* : The name of the host (or host group) from which the request is being sent.
- *user* : The username of the user sending the request or the name of a user list.

For all filter sections, fmatch(1) patterns are allowed as long as they do not contain a colon character or an equal sign.

If *host* and/or *user* specifies a host or user group, the limit applies to all hosts or users in the group combined. Also in case of patterns, the limit applies to all matching objects combined.
Only the first matching rule is used to decide whether to accept the request. Therefore, more specific rules should be placed before more general rules.

Note that command line clients may send multiple GDI requests to the xxqs_name_sxx_qmaster(8) process for a single command call. Reducing a limit below a certain threshold (e.g. 15 for qstat) may lead to scenarios where the command line tool is no longer able to trigger GDI requests anymore for regular users without manager privileges.

To enforce the limits, time is divided into 1-second intervals. The algorithm tracks the number of requests in the current second and the previous second. Each time a request arrives, the number of requests within a sliding 1-second window is calculated. This window includes the requests from the current second and a proportionate number of requests from the previous second. The difference between the number of requests in this window and the limit determines whether a new request can be accepted or rejected. The algorithm assumes that requests were evenly distributed in the previous second to prevent spikes at the start of a new interval.

For example:

    gdi_request_limits=*:add:job:john:*=500,
                       *:add:job:*:*=50,
                       qstat:get:*:*:*=60000

The first rule allows user *john* to submit 500 jobs per second. The second rule allows all (remaining) users to post 50 jobs per second. Both rules are submit client independent. This means that users can use any submit client (qsub, qrsh, DRMAA client or GUI) to submit jobs. Any attempt to submit more jobs will be rejected and the user will see the limit rule that has been violated.

The third rule allows the *qstat* commands to query the status via *qstat* for 60000 requests per second. Please note that one *qstat* command can trigger multiple GDI requests at once. For example, *qstat -f* will query up to 15 different objects (job, queue, ehost, cplx etc.) in one command. Therefore, the limit should be set to a value that is high enough to allow users to get all the information they need in one command, or in other words, the
limit of 60000 get requests will allow about 4000 *qstat -f* commands per second or 60000 *qstat -j* commands per second.

## jsv_url

This setting defines a server JSV instance which will be started and triggered by the sge_qmaster(8) process. 
This JSV instance will be used to verify job specifications of jobs before they are accepted and stored in the 
internal master database. The global configuration entry for this value cannot be overwritten by execution host local
configurations.

Find more details concerning JSV in xxqs_name_sxx_jsv(1) and xxqs_name_sxx_request(1).

The syntax of the *jsv_url* is specified in xxqs_name_sxx_types(1).

## jsv_allowed_mod

If there is a server JSV script defined with *jsv_url* parameter, then all qalter(1) modification requests for jobs are
rejected by qmaster. With the *jsv_allowed_mod* parameter an administrator has the possibility to allow a set of 
switches which can then be used with clients to modify certain job attributes. 

The value for this parameter has to be a comma separated list of JSV job parameter names as they are documented in 
qsub(1) or the value *none* to indicate that no modification should be allowed. Please note that even if *none* is 
specified the switches `-w` and `-t` are allowed for qalter.

Please note that for certain switches or switch combinations there are exceptions where the name that has to be 
specified here does not correspond to the name of the switch as documented in qsub(1). Exceptions are also mentioned
in the qsub(1) documentation.

## gid_range

The *gid_range* is a comma separated list of range expressions of the form n-m (n as well as m are integer numbers 
greater than 99), where m is an abbreviation for m-m. These numbers are used in xxqs_name_sxx_execd(8) to identify 
processes belonging to the same job.

Each xxqs_name_sxx_execd(8) may use a separate set up group ids for this purpose. All number in the group id range 
have to be unused supplementary group ids on the system, where the xxqs_name_sxx_execd(8) is started.

Changing *gid_range* will take immediate effect. There is no default for *gid_range*. The administrator will have to
assign a value for *gid_range* during installation of xxQS_NAMExx.

The global configuration entry for this value may be overwritten by the execution host local configuration.

Because these group ids are unused, they have no name. Commands that resolve group ids to names see that
and report it: `groups` exits with an error and the message *cannot find name for group ID*, and `id`
does the same on distributions that ship the Rust rewrite of the coreutils (uutils) instead of GNU
coreutils - GNU `id` prints the id numerically and succeeds. Commands that stay with numeric ids, such as
`id -u`, `id -G` or `ls -l`, are not affected. In job, prolog and epilog scripts that evaluate an exit
status, prefer `id -un` over `id` and `id -G` over `groups`.

The ids can be given names, by creating a group for each of them on every execution host, but note that
the range has to hold one id per job running on a host at the same time, that the names must be identical
on all hosts, and that the ids are then no longer unused in the sense described above.

## finished_jobs

Note: Deprecated, may be removed in future release. xxQS_NAMExx stores a certain number of *just finished* jobs to
provide post-mortem status information. The *finished_jobs* parameter defines the number of finished jobs stored. 
If this maximum number is reached, the eldest finished job will be discarded for every new job added to the finished 
job list.

Changing *finished_jobs* will take immediate effect. The default for *finished_jobs* is 100.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## qlogin_daemon

Together with *qlogin_command*, *rlogin_daemon*, *rlogin_command*, *rsh_daemon*, and *rsh_command*, this
parameter configures how xxqs_name_sxx establishes the terminal session for interactive jobs. Each use case
has a server-side daemon and a client-side command:

- qlogin(1) — interactive login session: *qlogin_daemon* / *qlogin_command*
- qrsh(1) without a command — interactive shell: *rlogin_daemon* / *rlogin_command*
- qrsh(1) with a command — remote execution: *rsh_daemon* / *rsh_command*

All six parameters default to `builtin`, which uses the xxqs_name_sxx built-in interactive job support (IJS)
mechanism. All changes take immediate effect. The global configuration entries may be overwritten by the
execution host local configuration.

**Server-side daemons (qlogin_daemon, rlogin_daemon, rsh_daemon)**

The daemon executable is invoked with a single connection on stdin/stdout. `/usr/sbin/sshd -i` satisfies this
requirement and is the recommended external daemon when SSH-based transport is desired.

When using `sshd -i`, the OpenSSH server does not propagate the daemon process environment to the remote login
shell. The shepherd sets multiple variables (e.g `QRSH_PORT`) in the daemon's environment before exec'ing it. 
To make those variables visible in the remote shell, use a wrapper script with sshd's `SetEnv` directive 
(requires OpenSSH 8.0 or later):

    #!/bin/sh
    exec /usr/sbin/sshd -i -o "SetEnv QRSH_PORT=$QRSH_PORT"

*rlogin_daemon* and *rsh_daemon* additionally accept `none`.

**Client-side commands (qlogin_command, rlogin_command, rsh_command)**

The calling convention differs between qlogin and qrsh:

*rlogin_command* and *rsh_command* are invoked as `command -p port host [remote-command...]`, which matches the
ssh(1) calling convention. `/usr/bin/ssh` can therefore be specified directly.

*qlogin_command* is invoked as `command host port` (telnet(1) positional convention). SSH cannot be used
directly because it expects the port via `-p` rather than as a positional argument. Use a wrapper script to
reorder the arguments:

    #!/bin/sh
    HOST=$1; PORT=$2
    exec /usr/bin/ssh -p "$PORT" "$HOST"

*rlogin_command* and *rsh_command* additionally accept `none`.

The TCP port that the qrsh(1) client binds to can be restricted to a specific range using the *port_range*
parameter; see *port_range* below.

## qlogin_command

Client-side command for qlogin(1) sessions. Default: `builtin`. See *qlogin_daemon* above for details.

## rlogin_daemon

Server-side mechanism for qrsh(1) without a command argument. Default: `builtin`. See *qlogin_daemon* above for details.

## rlogin_command

Client-side command for qrsh(1) without a command argument. Default: `builtin`. See *qlogin_daemon* above for details.

## rsh_daemon

Server-side mechanism for qrsh(1) with a command argument. Default: `builtin`. See *qlogin_daemon* above for details.

## rsh_command

Client-side command for qrsh(1) with a command argument. Default: `builtin`. See *qlogin_daemon* above for details.

## port_range

*port_range* restricts the TCP port numbers that the qrsh(1) client may bind to when
waiting for the shepherd to connect back. It is a comma-separated list of range
expressions of the form `n-m` or `n-m:s`, where `n`, `m`, and `s` are positive integers.
`n` alone is equivalent to `n-n`. The optional step `s` causes only every s-th port in
the range to be tried (e.g. `50100-50200:2` tries only even ports).

When *port_range* is set, the qrsh client tries each port in the specified ranges
sequentially and binds to the first free one. If no port in the range is available,
qrsh exits with an error. When *port_range* is `NONE` or not configured, the operating
system assigns a free ephemeral port automatically (equivalent to binding to port 0).

This parameter applies to both the builtin IJS mode and the legacy ssh/rsh mode.

Changing *port_range* takes immediate effect.

Examples:

    port_range  50100-50200
    port_range  50100-50200:2,51000-51100

## max_aj_instances

This parameter defines the maximum amount of array task to be scheduled to run simultaneously per array job. An 
instance of an array task will be created within the master daemon when it gets a start order from the scheduler. 
The instance will be destroyed when the array task finishes. Thus the parameter provides control mainly over the 
memory consumption of array jobs in the master and scheduler daemon. It is most useful for very large clusters and 
very large array jobs. The default for this parameter is 2000. The value 0 will deactivate this limit and will allow
the scheduler to start as many array job tasks as suitable resources are available in the cluster.

Changing *max_aj_instances* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## max_aj_tasks

This parameter defines the maximum number of array job tasks within an array job. xxqs_name_sxx_qmaster(8) will reject 
all array job submissions which request more than *max_aj_tasks* array job tasks. The default for this parameter is 
75000. The value 0 will deactivate this limit.

Changing *max_aj_tasks* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## max_u_jobs

The number of active (not finished) jobs which each xxQS_NAMExx user can have in the system simultaneously is 
controlled by this parameter. A value greater than 0 defines the limit. The default value 0 means "unlimited". 
If the *max_u_jobs* limit is exceeded by a job submission then the submission command exits with exit status 25 and an
appropriate error message.

Changing *max_u_jobs* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## max_jobs

The number of active (not finished) jobs simultaneously allowed in xxQS_NAMExx is controlled by this parameter. 
A value greater than 0 defines the limit. The default value 0 means "unlimited". If the *max_jobs* limit is exceeded 
by a job submission then the submission command exits with exit status 25 and an appropriate error message.

Changing *max_jobs* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## max_advance_reservations

The number of active (not finished) Advance Reservations simultaneously allowed in xxQS_NAMExx is controlled by 
this parameter. A value greater than 0 defines the limit. The default value 0 means "unlimited". If the
*max_advance_reservations* limit is exceeded by an Advance Reservation request then the submission command exits 
with exit status 25 and an appropriate error message.

Changing *max_advance_reservations* will take immediate effect.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## auto_user_oticket

The number of override tickets to assign to automatically created xxqs_name_sxx_user(5) objects. User objects are 
created automatically if the *enforce_user* attribute is set to *auto*.

Changing *auto_user_oticket* will affect any newly created user objects, but will not change user objects created 
in the past.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local 
configuration.

## auto_user_fshare

The number of functional shares to assign to automatically created xxqs_name_sxx_user(5) objects. User objects are 
created automatically if the *enforce_user* attribute is set to *auto*.

Changing *auto_user_fshare* will affect any newly created user objects, but will not change user objects created in 
the past.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## auto_user_default_project

The default project to assign to automatically created xxqs_name_sxx_user(5) objects. User objects are created 
automatically if the *enforce_user* attribute is set to *auto*.

Changing *auto_user_default_project* will affect any newly created user objects, but will not change user objects 
created in the past.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## auto_user_delete_time

The number of seconds of inactivity after which automatically created xxqs_name_sxx_user(5) objects will be deleted. 
User objects are created automatically if the *enforce_user* attribute is set to *auto*. If the user has no active 
or pending** jobs for the specified amount of time, the object will automatically be deleted. A value of 0 can be used
to indicate that the automatically created user object is permanent and should not be automatically deleted.

Changing *auto_user_delete_time* will affect the deletion time for all users with active jobs.

This value is a global configuration parameter only. It cannot be overwritten by the execution host local configuration.

## delegated_file_staging

This flag must be set to "true" when the prolog and epilog are ready for delegated file staging, so that the 
DRMAA attribute 'drmaa_transfer_files' is supported. To establish delegated file staging, use the variables 
beginning with "$fs\_..." in prolog and epilog to move the input, output and error files from one host to the
other. When this flag is set to "false", no file staging is available for the DRMAA interface. File staging is 
currently implemented only via the DRMAA interface. When an error occurs while moving the input, output and 
error files, return error code 100 so that the error handling mechanism can handle the error correctly. (See 
also *FORBID_APPERROR*).

## libjvm_path

*libjvm_path* is usually set during qmaster installation and points to the absolute path of *libjvm.so.* 
(or the corresponding library depending on your architecture - e.g.
/usr/java/jre/lib/i386/server/libjvm.so) The referenced libjvm version must be at least 1.5. It is needed by the 
JVM qmaster thread only. If the Java VM needs additional starting parameters they can be set in *additional_jvm_args*. 
If the JVM thread is started at all can be defined in the xxqs_name_sxx_bootstrap(5) file. If *libjvm_path* is empty 
or an incorrect path the JVM thread fails to start.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## additional_jvm_args

*additional_jvm_args* is usually set during qmaster installation. Details about possible values *additional_jvm_args* 
can be found in the help output of the accompanying Java command. This setting is normally not needed.

The global configuration entry for this value may be overwritten by the execution host local configuration.

## topology_file

Do *NOT* use this parameter in productive clusters. It should be used for test setups only.

This parameter is intended for debugging and testing purposes only and should not be used during normal operation. The default value is `NONE`.

*topology_file* can be set to the name of a file that describes the topology of a compute node. The file format is version-dependent and may vary based on the product version.

When set globally, the specified topology information will be applied to all compute nodes in the cluster, overriding their actual hardware topology. Alternatively, this setting can be configured per execution node to apply the topology information only to that specific node.

Note: While this setting is being changed, no jobs are permitted to run. It is recommended to restart the qmaster after modifying this parameter.

# SEE ALSO

xxqs_name_sxx_intro(1), csh(1), qconf(1), qsub(1), xxqs_name_sxx_jsv(1), rsh(1), sh(1), getpwnam(3), drmaa_attributes(3),
xxqs_name_sxx_queue_conf(5), xxqs_name_sxx_sched_conf(5), sge_types(1), xxqs_name_sxx_execd*(8), xxqs_name_sxx_qmaster(8),
xxqs_name_sxx_shepherd*(8), cron(8), 

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.

