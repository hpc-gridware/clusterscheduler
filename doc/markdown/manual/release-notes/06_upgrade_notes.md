# Upgrade Notes

## v9.0.16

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

## v9.0.14

### Limits of Parallel Jobs

The resource limits of a queue, e.g. *h_cpu*, *h_vmem* or *h_rss*, are limits per slot. For a
parallel job, xxqs_name_sxx_execd(8) and xxqs_name_sxx_shepherd(8) computed the limit of a task in
different ways ([CS-3017](https://hpc-gridware.atlassian.net/browse/CS-3017)):

- The shepherd multiplied *s_cpu*, *h_cpu*, *s_vmem*, *h_vmem*, *s_data*, *h_data*, *s_stack* and
  *h_stack* by the number of slots of the job on the host, for every task. With
  *master_forks_slaves* or *daemon_forks_slaves* the execution daemon had already multiplied them,
  so these tasks got the limit multiplied twice.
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

[//]: # (Eeach file has to end with two emty lines)

