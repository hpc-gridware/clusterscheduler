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

In the JSV protocol a backslash in an environment value is now sent as `\\`, the values of *ENV ADD* and
*ENV MOD* answers are decoded, and blanks in answer values are kept. JSVs built on the delivered JSV libraries need
no change; JSVs that implement the protocol themselves have to be adapted, see
[Upgrade Notes](06_upgrade_notes.md).

[//]: # (Each file has to end with two empty lines)

