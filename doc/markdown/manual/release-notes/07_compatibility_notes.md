# Compatibility Notes

## Binding

With the introduction of the new advanced binding framework in version 9.1.0, there are important 
compatibility considerations to be aware of:

- **Legacy Binding Syntax**: The previous `-binding` option has been deprecated and replaced with the new `-b...` 
  option family. Scripts and job submission commands using the old syntax will need to be updated to ensure 
  compatibility with the new framework. Please read the "Notes and Caveats" section in the sge_binding(5) manual page
  we will add examples there that illustrate the transition from legacy to new syntax.
- **Binding with Processor Sets**: The processor set binding implementation has been removed. The new scheduler based 
  binding framework is not available for those architectures (like Solaris). If you need this then please contact our
  support.
- **Configuration Changes**: OCS and GCS are topology aware which eliminates possible hooks and custom scripts that 
  might have been used in the past to make the feature work. Any custom configurations that relied on the legacy binding
  mechanisms should be reviewed and modified to align with the new resource model.
- **Job Scheduling Behavior**: The new binding framework integrates binding requests directly into the scheduling 
  process. This may affect job start times and resource allocation strategies. Administrators should monitor job 
  scheduling behavior after upgrading to ensure that it meets the cluster's performance requirements.
- **Documentation and Training**: Users and administrators should familiarize themselves with the new binding options
  and their implications. Updated documentation and training materials should be provided to facilitate a smooth
  transition.
- **Testing and Validation**: It is recommended to thoroughly test the new binding configurations in a staging 
  environment before deploying them in production. This will help identify any potential issues and ensure that 
  workloads run as expected.
- **Support and Assistance**: For any challenges encountered during the transition, users are encouraged to reach out 
  to the support team for guidance and assistance.
- **XML Output Changes**: The XML output format for binding information has been updated to reflect the new resource model. 
  Scripts that parse XML output for binding details may need to be adjusted to accommodate these changes.

## Resource Request Scope

With the new resource request scope introduced in version 9.0.0 and further refined in 9.1.0, there are several 
compatibility considerations to keep in mind:

- **Output of Resource Requests**: The output format for resource requests has been updated to reflect the new scope. 
  Scripts and tools that parse resource request outputs may need to be modified to accommodate the new format. Also the 
  XML output format for resource request information has been updated to reflect the new resource model. 
  Scripts that parse XML output for resource request details may need to be adjusted to accommodate these changes.

## JSV: Environment Values Are Escaped in Both Directions (9.1.9)

In the JSV protocol, the values of environment variables (*env_commands*) were escaped only partly: control
characters were sent as `\n`, `\t`, ..., but a backslash was sent as it is, so a literal `\n` could not be told
from a newline, and the values a JSV sent back were not decoded. Now a backslash is sent as `\\` as well, and
*ENV ADD* and *ENV MOD* values sent by a JSV are decoded with the same rules (see xxqs_name_sxx_jsv(1)). Blanks in
the value part of a JSV answer are kept; they were collapsed into one before.

**Impact:** a JSV built on one of the JSV libraries delivered with xxQS_NAMExx (shell, Perl, Python, Tcl, Go) needs
no change: the libraries decode and encode the values, and the JSV sees the real values. A JSV that implemented
the protocol itself sees a backslash in an environment value as `\\` and has to send a backslash in an
*ENV ADD*/*ENV MOD* value as `\\`.

The shell JSV library now returns all values exactly as they are. Its getters used `echo`, which, depending on the
shell, interpreted backslash sequences and expanded wildcards in a value.

[//]: # (Each file has to end with two empty lines)

