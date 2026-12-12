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

## *load_formula* and Dynamic Limits: Numbers Start With a Digit or a Point (9.1.9)

The scheduler evaluates the *load_formula* of the scheduler configuration for every host, and the dynamic limits of
resource quota sets, e.g. `slots=$num_proc*2`, the same way. It tried to read every operand as a C floating point
number first, so a complex whose name starts like a number word, e.g. `infiniband` or `nanoseconds`, was read as the
number infinity or not-a-number, and the formula failed on the rest of the name: every host got the error load value
9999 and was sorted to the end, and a dynamic limit was 9999. A weight `nan` or `inf` was accepted by `qconf
-msconf` and made the load of every host not-a-number or infinite. Text after a weight, as in `np_load_avg*2abc`,
was ignored.

An operand is now a number only when it starts with a digit or a point, and the number has to be finite. A complex
named `infiniband` can be used in the formula. `qconf -msconf` and `qconf -mrqs` reject a weight or a term that is
`nan`, `inf` or `infinity`, with the error "uses ... as weighting factor (only numbers are allowed)" or "references
not existing complex attribute", and the scheduler evaluates a formula with such a weight, or with text after a
weight, to the error load value. A scheduler configuration that an earlier version stored with such a weight is
still read at startup.

**If you relied on it**, write the weights as decimal numbers, e.g. `np_load_avg*0.5`.

[//]: # (Each file has to end with two empty lines)

