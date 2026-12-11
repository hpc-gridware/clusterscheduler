#pragma once
/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 * 
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 * 
 *  Sun Microsystems Inc., March, 2001
 * 
 * 
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 * 
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 * 
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 * 
 *   Copyright: 2001 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The shepherd's three report files: trace, error and exit_status
 *
 * A shepherd runs as the job's user, in the job's spool directory, with no way
 * to talk back to the execution daemon once it has forked. What it leaves
 * behind in those three files is the only account of what happened, and the
 * daemon reads them after the shepherd is gone.
 *
 * The files are opened before the shepherd drops to the job owner and then
 * kept open, because the directory may live on an NFS mount the job owner
 * cannot write to. `shepherd_trace_chown()` hands them over afterwards.
 */

/** @brief The trace callback the process data collector is given
 *
 * Lets code that must not depend on the shepherd still write into its trace
 * file when it is running inside one.
 */
typedef int (*tShepherd_trace)(const char *format, ...) __attribute__((format(printf, 1, 2)));

extern bool foreground; ///< make shepherd_trace() write to both trace file and stdout for debugging

void shepherd_trace_init();
void shepherd_trace_exit();
void shepherd_trace_chown(const char* job_owner);

void shepherd_error_init();
void shepherd_error_exit();
void shepherd_error_chown(const char* job_owner);

int  shepherd_trace(const char *format, ...) __attribute__((format(printf, 1, 2)));
void shepherd_error(int do_exit, const char *format, ...) __attribute__((format(printf, 2, 3)));
void shepherd_error_ptr(const char *text);
void shepherd_error_user_lookup(const char *user, int lookup_error);
void shepherd_write_exit_status( const char *exit_status );

int get_shepherd_trace_fp();
int get_shepherd_trace_fds(int *fds);
int count_exit_status();
