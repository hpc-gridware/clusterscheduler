---
title: sge_bootstrap
section: 5
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

xxqs_name_sxx_bootstrap - xxQS_NAMExx bootstrap file

# DESCRIPTION

*bootstrap* contains parameters that are needed for the startup of xxQS_NAMExx components. It is created during the 
xxqs_name_sxx_qmaster installation. Modifying *bootstrap* in a running system is not supported.

# FORMAT

The paragraphs that follow provide brief descriptions of the individual parameters that compose the bootstrap 
configuration for a xxQS_NAMExx cluster:

## *admin_user*

Administrative user account used by xxQS_NAMExx for all internal file handling (status spooling, message logging, 
etc.). Can be used in cases where the root account does not have the corresponding file access permissions 
(e.g. on a shared file system without global root read/write access).

Being a parameter set at installation time changing *admin_user* in a running system is not supported. Changing it 
manually on a shut-down cluster is possible, but if access to the xxQS_NAMExx spooling area is
interrupted, this will result in unpredictable behavior.

The *admin_user* parameter has no default value, but instead it is defined during the master installation procedure.

## *default_domain*

Only needed if your xxQS_NAMExx cluster covers hosts belonging to more than a single DNS domain. In this case it can 
be used if your hostname resolving yields both qualified and unqualified hostnames for the hosts in one of the DNS 
domains. The value of *default_domain* is appended to the unqualified hostname to define a fully qualified hostname. 
The *default_domain* parameter will have no effect if *ignore_fqdn* is set to *true*.

Being a parameter set at installation time changing *default_domain* in a running system is not supported. The default 
for *default_domain* is *none*, in which case it will not be used.

## *ignore_fqdn*

Ignore fully qualified domain name component of hostnames. Should be set if all hosts belonging to a xxQS_NAMExx 
cluster are part of a single DNS domain. It is switched on if set to either *true* or *1*. Switching it on may solve 
problems with load reports due to different hostname resolutions across the cluster.

Being a parameter set at installation time changing *ignore_fqdn* in a running system is not supported. The default 
for *ignore_fqdn* is *true*.

## *spooling_method*

Defines how xxqs_name_sxx_qmaster(8) writes its configuration and the status information of a running cluster.

The available spooling methods are *berkeleydb*, *classic*, and *postgres*. The *postgres* method is only available 
in Gridware Cluster Scheduler.

## *spooling_lib*

The name of a shared library containing the *spooling_method* to be loaded at xxqs_name_sxx_qmaster(8) initialization 
time. The extension characterizing a shared library (.so, .sl, .dylib etc.) is not contained in *spooling_lib*.

If *spooling_method* was set to *berkeleydb* during installation, *spooling_lib* is set to *libspoolb*. If *classic* 
was chosen, *spooling_lib* is set to *libspoolc*. If *postgres* was chosen, *spooling_lib* is set to *libspoolp* 
(Gridware Cluster Scheduler only).

Not all operating systems allow the dynamic loading of libraries. On these platforms a certain spooling method 
(default: berkeleydb) is compiled into the binaries and the parameter *spooling_lib* will be ignored.

## *spooling_params*

Defines parameters to the chosen spooling method.

Parameters that are needed to initialize the spooling framework, e.g. to open database files or to connect to a 
certain database server.

The spooling parameters value for spooling method *berkeleydb* is the database directory, e.g.
/sge_local/default/spool/qmaster/spooldb. The directory has to be on a local filesystem or on NFSv4.

For spooling method *classic* the spooling parameter is the absolute path of the qmaster spool directory, e.g.
/sge/default/spool/qmaster

The configuration objects (the global configuration, the per-host local configurations and the scheduler
configuration) are spooled in this directory together with all other objects. The obsolete two-argument form
\<common_dir>;\<qmaster spool dir> used before version 9.2 is no longer supported and is rejected; the upgrade
procedure migrates an existing *bootstrap* file automatically.

For spooling method *postgres* the spooling parameters take the form of a libpq keyword/value conninfo string, e.g.
host=pgdb.example.com port=5432 dbname=gcs_spool user=gcs sslmode=require passfile=/sge/default/common/.pgpass

Supported libpq keywords include *host*, *port*, *dbname*, *user*, *sslmode*, *sslrootcert*, *sslcert*, *sslkey*, 
*passfile*, *connect_timeout*, and the *keepalives_** family. Embedding a cleartext *password=* keyword is forbidden 
because the *bootstrap* file is world-readable; use *passfile=* pointing at a 0600 .pgpass file owned by the qmaster 
user instead. See the *PostgreSQL Spooling* chapter of the installation guide for the full provisioning workflow.

## *binary_path*

The directory path where the xxQS_NAMExx binaries reside. It is used within xxQS_NAMExx components to locate and 
startup other xxQS_NAMExx programs.

The path name given here is searched for binaries as well as any directory below with a directory name equal to 
the current operating system architecture. Therefore, /usr/xxQS_NAME_Sxx/bin will work for all architectures, if the 
corresponding binaries are located in subdirectories named lx-amd64, lx-arm64, sol-amd64 etc.

The default location for the binary path is \<xxqs_name_sxx_root>/bin

## *qmaster_spool_dir*

The location where the master spool directory resides. Only the xxqs_name_sxx_qmaster(8) and xxqs_name_sxx_shadowd(8) 
need to have access to this directory. The master spool directory - in particular the job_scripts directory and the 
messages log file - may become quite large depending on the size of the cluster and the number of jobs. Be sure to
allocate enough disk space and regularly clean off the log files, e.g. via a cron(8) job.

Being a parameter set at installation time changing *qmaster_spool_dir* in a running system is not supported.

The default location for the master spool directory is \<xxqs_name_sxx_root>/\<cell>/spool/qmaster.

## *security_mode*

The security mode defines the set of security features the installed cluster is using.

Possible security mode settings are

* `none` (default, no additional security)
* `munge` (Munge authentication of all communication requests)
* `tls` (TLS encryption of all daemon and client communication)

Munge authentication can be enabled at installation time or later by editing the bootstrap file. This requires a re-start of all xxQS_NAMExx components.
See also the chapter about Munge in the installation guide.

TLS security can be enabled at installation time or later by editing the bootstrap file. This requires a re-start of all xxQS_NAMExx components. Certificates and keys will be created and also renewed on demand by xxQS_NAMExx components themselves. See also the chapter about TLS encryption in the installation guide.

The modes differ in what they protect, and they can be combined. `munge` **authenticates the requesting user** (it cross-checks the uid, gid, user and group of every request against the Munge-authenticated identity). `tls` provides **transport encryption** and authenticates the **daemon (server) towards the connecting client** using automatically generated certificates; it does **not** authenticate the connecting client, host or the requesting user, because no client or per-user certificates are involved. A cluster that needs both encrypted communication and verified user identity should therefore enable `tls` **and** `munge` together (`security_mode tls,munge`).

One further mode exists: `afs`. It makes the execution side renew the AFS token of a running job and requires the AFS commands to be configured in the cluster configuration, see *pag_cmd*, *set_token_cmd* and *token_extend_time* in xxqs_name_sxx_conf(5). It cannot be combined with the modes above.

## *security_params*

This optional setting allows to pass additional parameters to the security subsystem. The format of this parameter depends on the chosen security mode.

For TLS security mode the following parameter can be set:

* `certificate_lifetime=<n>`: Defines the lifetime of automatically created certificates in seconds. The default is one year (31536000 seconds), which is also the maximum lifetime for certificates created by xxQS_NAMExx components. Setting this parameter to a lower value will cause more frequent certificate renewals, which may be desired in high-security environments. The minimum lifetime is 120 seconds, which is mostly meant for testing purposes. If a value lower than 120 seconds is set, 120 seconds will be used instead. If a value higher than 31536000 seconds is set, 31536000 seconds will be used instead.

* `certificate_start_offset=<n>`: Defines the offset in seconds for the certificate's notBefore validity timestamp. A negative value (e.g., -10) causes certificates to become valid before the current time, which can prevent certificate validation failures due to clock skew between systems. The default is -10 seconds. Values are valid in a range from -300 (5 minutes) to 0 (exact current time).

## *communication_params*

This optional setting allows to pass additional parameters to the communication library. Multiple parameters are
separated by commas. Changing it requires a re-start of all xxQS_NAMExx components. The installation writes *none*,
which is also what an absent setting means; all parameters below then have their defaults.

*address_from_hostname* and *trust_client_hostname* each relax a check the communication library performs on incoming
connections. They exist for clients a name service cannot describe, and enabling one is a statement that the network the
daemons can be reached from is trusted to that extent.

* `address_from_hostname=<format>`: Takes the IPv4 address of a host out of its name instead of resolving the name, and builds a name back from an address in the same way. It is unset by default. It is meant for clients whose host name carries their address and which no name service knows, for example containers on a private network. The format holds exactly four `%d`, one for each octet of the address, for example `ip-%d-%d-%d-%d`. They are filled from the address left to right and are not numbered. A doubled percent stands for a literal one. A format holding any other number of placeholders, or any conversion other than `%d`, is refused and reported when the file is read, and host names are then resolved as usual.

    A host name which does not fit the format is resolved as usual, so the setting reaches only the names it was written for. For a name it does reach, the address comes from the name itself and no name service is consulted, which means such a name is accepted without being confirmed anywhere else.

    The same conversion can be applied to a single client with the SGE_ADDRESS_FROM_HOSTNAME environment variable, which takes precedence over this parameter. See gethostbyname(1).

* `trust_client_hostname=true|false`: Accepts the host name a client announces when it connects, without holding it against the host name the address of the incoming connection resolves to. The default is `false`. It is meant for clients which reach a daemon through address translation, for example from a container network: their traffic carries the address of the host which forwards it, so the announced name and the address it arrives from never agree, and the connection is refused.

    With this parameter set, a client can announce any host name it likes. Everything which is decided by host name then rests on that claim, including whether a host is a submit host or an administrative host. Only enable it on a network where every host which can reach the daemons is trusted, or where the request is authenticated by other means, see *security_mode* above.

The communication library keeps the results of host name and address lookups in a cache. The following parameters set
how long an entry is used. All three are given in seconds. The lifetime has to be longer than the update time, and the
update time longer than the reresolve time; if the configured times do not fit together, the components report it and
keep the times they have.

* `host_cache_life_time=<seconds>`: Time after which an entry is removed from the cache. The default is 600 seconds, the
  maximum one day (86400 seconds).

* `host_cache_update_time=<seconds>`: Time after which the name or address of an entry is looked up again. A changed
  name service entry is seen by the components at the latest after this time. The default is 120 seconds, the maximum
  1800 seconds.

* `host_cache_reresolve_time=<seconds>`: Time after which an entry whose lookup failed is looked up again. The default
  is 60 seconds, the maximum 600 seconds.

    The environment variables SGE_COMMLIB_HOST_LIST_LIFE_TIME, SGE_COMMLIB_HOST_LIST_UPDATE_TIME and
    SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME set the same times for a single component, which is started with them. They
    take precedence over these parameters.

    xxqs_name_sxx_qmaster removes an execution host from its cache when the host is deleted, with `qconf -de` or by the
    AUTO_REMOVE_HOSTS_AFTER parameter of *qmaster_params*, see xxqs_name_sxx_conf(5). A new host which takes over the
    address of the deleted one is then looked up again at its first connection, and is not refused because the address
    still resolves to the old name in the cache. Lookups which a name service caches itself, for example by nscd or
    systemd-resolved, are not affected by these parameters.

## *listener_threads*

The number of listener threads (allowed: 1-32, default of 4 set by installation).

## *worker_threads*

The number of worker threads (allowed: 1-32, default of 4 set by installation).

## *reader_threads*

The number of reader threads, or *auto* (allowed: 1-32 or *auto*, default set by installation: *auto*). An absent or zero setting means 4.

The reader threads answer the requests which only read, such as those of qstat(1), qhost(1) and qquota(1). Requests evaluated in the server context take most of their CPU time there, so with too few reader threads such requests queue while CPUs of the master host stay idle.

With *auto*, xxqs_name_sxx_qmaster(8) derives the number when it starts: half the CPUs it may use, at least 4 and at most 32. The CPUs it may use are those of its CPU affinity, bounded by a CPU quota of its cgroup (cgroup v2 *cpu.max*), so a master host shared through a container or a systemd slice counts only its share. A shadow master which takes over on other hardware derives its own number. The derived number is written to the messages file at start-up, but only if *loglevel* is *log_info* in the global configuration, see xxqs_name_sxx_conf(5). With the default *log_warning* it is not. Measured on a host with 16 CPUs, more reader threads than half of them lowered the throughput.

Each request a reader thread works on holds its own copy of the data it needs, so the peak memory of xxqs_name_sxx_qmaster(8) grows with the number of reader threads that work at the same time.

## *scheduler_threads*

The number of scheduler threads (allowed: 0-1, default set by installation: 1, off: 0). (see `qconf -kt/-at` option)

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
