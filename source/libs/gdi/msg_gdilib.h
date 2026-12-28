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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Localisable message catalogue of the GDI library
 *
 * Do not write the message macro's name followed by an opening parenthesis
 * anywhere in this file's comments: the testsuite parses these headers line by
 * line looking for exactly that string, and a prose line carrying it fails
 * `update_macro_messages_list` during test setup.
 */

#include "uti/sge_string.h"

// clang-format off

#define MSG_REQUEST_DENIED_FOR_USER_S _MESSAGE(43023, _("request denied for user " SFN))
#define MSG_ADMIN_REQUEST_DENIED_FOR_USER_S _MESSAGE(43024, _("admin request denied for user " SFN))

#define MSG_GDI_NO_VALID_PROGRAMM_NAME                _MESSAGE(43047, _("got no valid program name"))
#define MSG_GDI_RHOSTISNULLFORSENDREQUEST             _MESSAGE(43050, _("parameter rhost = nullptr for sge_send_any_request()"))
#define MSG_GDI_SENDMESSAGETOCOMMPROCFAILED_SSISS     _MESSAGE(43051, _("can't send " SFN "synchronous message to commproc (" SFN ":%d) on host " SFQ ": " SFN4))
#define MSG_GDI_RHOSTISNULLFORGETANYREQUEST           _MESSAGE(43052, _("parameter rhost = nullptr for sge_get_any_request()"))
#define MSG_GDI_RECEIVEMESSAGEFROMCOMMPROCFAILED_SISS _MESSAGE(43053, _("can't receive message from commproc (" SFN ":%d) on host " SFQ ": " SFN4))
#define MSG_GDI_NOCOMMHANDLE                          _MESSAGE(43054, _("can't get communication handle"))

#define MSG_GDI_INVALIDPARAMETER_SS                      _MESSAGE(43066, _("invalid parameter to " SFQ ": " SFQ))
#define MSG_GDI_RESOLVINGUIDTOUSERNAMEFAILED_IS          _MESSAGE(43067, _("failed resolving uid %d to username: " SFN))
#define MSG_GDI_MISSINGINENVIRONMENT_S                   _MESSAGE(43068, _("missing " SFQ " in environment"))
#define MSG_GDI_STRINGISINVALID_SS                       _MESSAGE(43069, _("string " SFQ " in env var " SFQ " is not a valid job/taskid"))
#define MSG_GDI_SENDTASKTOEXECDFAILED_SS                 _MESSAGE(43073, _("failed sending task to execd@" SFN ": " SFN4))
#define MSG_GDI_TASKNOTEXIST_S                           _MESSAGE(43074, _("task " SFQ " does not exist"))
#define MSG_GDI_MESSAGERECEIVEFAILED_SI                  _MESSAGE(43076, _("failed receiving message from execd: " SFN4 " %d"))
#define MSG_GDI_TASKNOTFOUND_S                           _MESSAGE(43077, _("cannot find task with taskid " SFQ))
#define MSG_GDI_TASKNOTFOUNDNOIDGIVEN_S                  _MESSAGE(43078, _("cannot find task without taskid - should become task " SFQ))
#define MSG_GDI_EXECDONHOSTDIDNTACCEPTTASK_S             _MESSAGE(43079, _("execution daemon on host " SFQ " didn't accept task"))

#define MSG_GDI_REPORTNOMEMORY_I                         _MESSAGE(43080, _("not enough memory for packing report: %d bytes"))
#define MSG_GDI_REPORTFORMATERROR                        _MESSAGE(43081, _("format error while packing report"))
#define MSG_GDI_REPORTUNKNOWERROR                        _MESSAGE(43082, _("unexpected error while packing report"))

#define MSG_GDI_NULLPOINTERPASSED                        _MESSAGE(43099, _("nullptr pointer passed to \"master_host\" or \"master_file\""))
#define MSG_GDI_OPENMASTERFILEFAILED_S                   _MESSAGE(43100, _("can't open " SFQ " for reading qmaster hostname"))
#define MSG_GDI_READMASTERHOSTNAMEFAILED_S               _MESSAGE(43101, _("can't read qmaster hostname in " SFQ))
#define MSG_GDI_MASTERHOSTNAMEHASZEROLENGTH_S            _MESSAGE(43102, _("qmaster hostname in " SFQ " has zero length"))
#define MSG_GDI_MASTERHOSTNAMEEXCEEDSCHARS_SI            _MESSAGE(43103, _("qmaster hostname in " SFQ " exceeds %d characters"))
#define MSG_GDI_OPENWRITEMASTERHOSTNAMEFAILED_SS         _MESSAGE(43104, _("can't open " SFQ " for writing qmaster hostname: " SFN))
#define MSG_GDI_WRITEMASTERHOSTNAMEFAILED_S              _MESSAGE(43105, _("can't write qmaster hostname into " SFQ))
#define MSG_GDI_FOPEN_FAILED                             _MESSAGE(43106, _("fopen(" SFQ ") failed: " SFN))

#define MSG_GDI_CANT_SEND_MSG_TO_PORT_ON_HOST_SUSS       _MESSAGE(43118, _("unable to send message to " SFN " using port " sge_u32 " on host " SFQ ": " SFN4))
#define MSG_GDI_UNABLE_TO_CONNECT_SUS                    _MESSAGE(43119, _("unable to contact " SFN " using port " sge_u32 " on host " SFQ))
#define MSG_GDI_GETGRGIDXFAILEDERRORX_U                  _MESSAGE(43120, _("unable to resolve group name for group ID, " sge_u32))
#define MSG_GDI_SENDINGGDIREQUESTFAILED                  _MESSAGE(43121, _("failed sending gdi request"))
#define MSG_GDI_RECEIVEGDIREQUESTFAILED_US               _MESSAGE(43122, _("failed receiving gdi request response for mid=" sge_u32 " (" SFN4 ")."))
// CS-3710: an answer whose Munge credential does not identify the qmaster on the master host
#define MSG_GDI_RECEIVEDANSWERFROMNONMASTER_SSS          _MESSAGE(43123, _("discarding a gdi answer whose credential (component " SFQ ", host " SFQ ") is not the qmaster credential of the master host " SFQ))
#define MSG_GDI_REQUESTFORMATERROR                       _MESSAGE(43124, _("format error while packing gdi request"))
#define MSG_GDI_UNEXPECTEDERRORWHILEPACKINGGDIREQUEST    _MESSAGE(43125, _("unexpected error while packing gdi request"))
#define MSG_GDI_ERRORUNPACKINGGDIREQUEST_SSUS            _MESSAGE(43126, _("error unpacking gdi request from %s/%s/" sge_u32 ": " SFN))
#define MSG_GDI_ERROR_INVALIDVALUEXFORARTOOP_D           _MESSAGE(43127, _("invalid value (" sge_u32 ") for ar->op"))
#define MSG_GDI_GDI_ALREADY_SETUP                        _MESSAGE(43128, _("GDI already setup"))
#define MSG_GDI_SGEGDIFAILED_S                           _MESSAGE(43129, _("sge_gdi on list " SFQ " failed"))
#define MSG_GDI_GDI_VERIFY_REQUEST_FAILED                _MESSAGE(43130, _("verification of request failed"))
#define MSG_GDI_MISMATCH_SEND_RECEIVE                    _MESSAGE(43131, _("GDI mismatch"))
#define MSG_GDI_MEMORY_NOTENOUGHMEMORYFORPACKINGGDIREQUEST        _MESSAGE(43132, _("not enough memory for packing gdi request"))

#define MSG_GDI_USAGE_SILENT          _MESSAGE(43293, _("startup silently"))

#define MSG_GDI_GENERAL_COM_ERROR_SS   _MESSAGE(43294, _("commlib error: " SFN4 " (" SFN2")"))
#define MSG_GDI_GENERAL_COM_ERROR_S    _MESSAGE(43292, _("commlib error: " SFN4 ))

#define MSG_GDI_MULTI_THREADED_STARTUP       _MESSAGE(43295, _("starting up multi thread communication"))
#define MSG_GDI_SINGLE_THREADED_STARTUP      _MESSAGE(43296, _("starting up communication without threads"))
#define MSG_GDI_CANT_GET_COM_HANDLE_SSUUS    _MESSAGE(43297, _("communication error for \"" SFN "/" SFN "/" sge_u32 "\" running on port " sge_u32 ": " SFN4))
#define MSG_GDI_CANT_CONNECT_HANDLE_SSUUS    _MESSAGE(43298, _("communication error for \"" SFN "/" SFN "/" sge_u32 "\" using connect port " sge_u32 ": " SFN4))
#define MSG_GDI_QMASTER_STILL_RUNNING        _MESSAGE(43302, _("qmaster is still running"))
#define MSG_GDI_ENDPOINT_UPTIME_UU           _MESSAGE(43303, _("endpoint is up since " sge_u32 " seconds and has status " sge_u32))
#define MSG_GDI_CANT_CREATE_HANDLE_TOEXECD_S _MESSAGE(43306, _("can't create handle to execd \"%s\""))


#define MSG_GDI_MASTER_ON_HOST_X_RUNINNG_TERMINATE_S _MESSAGE(55013, _("qmaster on host " SFQ " is still running - terminating"))

#define MSG_GDI_CONTEXT_NULL             _MESSAGE(55015, _("context is nullptr"))

#define MSG_GDI_MUNGE_INIT_FAILED_S          _MESSAGE(55016, _("Munge initialization failed: " SFNMAX))
#define MSG_GDI_PARSING_AUTHINFO_FAILED_SSIS _MESSAGE(55017, _("parsing auth info failed for " SFN "/" SFN "/%uh: " SFN))
#define MSG_GDI_TLS_CERT_NOT_FOUND_SSS       _MESSAGE(55025, _("the certificate file " PFQMAX " of " SFN " on host " SFQ " does not exist"))
#define MSG_GDI_TLS_CLIENT_CERT_DEFERRED_S   _MESSAGE(55018, _("qmaster client certificate file " PFQMAX " is not yet available; deferring client TLS setup until act_qmaster points to a host with a valid certificate"))

// the check of the sender information of a request received (moved from the list library)
#define MSG_GDI_AUTHINFO_UIDGIDMISMATCH_UUUU    _MESSAGE(55019, _("uid and gid information from message ( " uid_t_fmt ":" gid_t_fmt ") does not match local user and group information ( " uid_t_fmt ":" gid_t_fmt ")"))
#define MSG_GDI_AUTHINFO_COULDNOTRESOLVEUSER_U  _MESSAGE(55020, _("could not resolve user name for uid " uid_t_fmt))
#define MSG_GDI_AUTHINFO_COULDNOTRESOLVEGROUP_U _MESSAGE(55021, _("could not resolve group name for gid " gid_t_fmt))
#define MSG_GDI_AUTHINFO_CORRECTINGUSERNAME_SS  _MESSAGE(55022, _("correcting user name from authinfo: " SFQ " to re-resolved name " SFQ))
#define MSG_GDI_AUTHINFO_CORRECTINGGROUPNAME_SS _MESSAGE(55023, _("correcting group name from authinfo: " SFQ " to re-resolved name " SFQ))
#define MSG_GDI_SENDERNAMETOOLONG_UUUU          _MESSAGE(55024, _("refusing a message from component id " sge_u32 ": its sender host name has " sge_u32 " and its component name " sge_u32 " characters, at most " sge_u32 " are allowed"))


// CS-3522: qmaster refused the request for now while it was still reading its spooled data, until the timeout
#define MSG_GDI_QMASTER_NOT_READY_SUSUS         _MESSAGE(55026, _(SFN " using port " sge_u32 " on host " SFQ " did not accept the request within " sge_u32 " seconds: " SFNMAX))
// CS-3522: the answer was lost and qmaster is starting up again; the request may have been executed, not resent
#define MSG_GDI_QMASTER_RESTARTING_SUSS         _MESSAGE(55027, _(SFN " using port " sge_u32 " on host " SFQ " is starting up again and the answer to the request was lost, it may have been executed already and is not sent again: " SFNMAX))
// CS-3623: sge_shadowd found the startup of the running qmaster stalled, and it still stands at the same counter
// CS-3623: the qmaster sge_shadowd found stalled went on, or cannot be asked: when in doubt, no takeover
#define MSG_GDI_TAKEOVER_STALLED_REFUSED_SU     _MESSAGE(55029, _("qmaster on host " SFQ " does not report its startup progress standing at " sge_u64 " any more, or cannot be asked: not taking over - terminating"))
#define MSG_GDI_TAKEOVER_STALLED_MASTER_SU      _MESSAGE(55028, _("qmaster on host " SFQ " is still starting up, but its startup progress stands at " sge_u64 " as sge_shadowd found it: taking over"))

// clang-format on
