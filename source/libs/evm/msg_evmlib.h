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
 * @brief Localisable message catalogue of the event master library
 *
 * Each entry pairs an id with its text; the id is what the message catalogue is
 * keyed on and must never be reused for different text.
 *
 * Do not write the message macro's name followed by an opening parenthesis
 * anywhere in this file's comments: the testsuite parses these headers line by
 * line looking for exactly that string, and a prose line carrying it fails
 * `update_macro_messages_list` during test setup.
 */

#include <cinttypes>

// clang-format off

#define MSG_EVE_REINITEVENTCLIENT_S   _MESSAGE(66000, _("reinitialization of " SFQ))
#define MSG_EVE_UNKNOWNEVCLIENT_US    _MESSAGE(66001, _("no event client known with id " sge_u32 " to %s"))
#define MSG_EVE_CLIENTREREGISTERED_SSSU _MESSAGE(66002, _("event client " SFQ " (%s/%s/" sge_u32 ") reregistered - it will need a total update"))
#define MSG_EVE_REG_SUU               _MESSAGE(66003, _(SFQ " registers as event client with id " sge_u32 " event delivery interval " sge_u32))
#define MSG_EVE_UNREG_SU              _MESSAGE(66004, _("event client " SFQ " with id " sge_u32 " deregistered"))
#define MSG_EVE_EVENTCLIENT           _MESSAGE(66005, _("event client"))
#define MSG_EVE_ILLEGALIDREGISTERED_U _MESSAGE(66007, _("illegal event client id " sge_u32 " for registration"))

#define MSG_EVE_INVALIDSUBSCRIPTION   _MESSAGE(66008, _("invalid subscription information"))
#define MSG_EVE_INVALIDINTERVAL_U     _MESSAGE(66009, _("invalid event interval " sge_u32))

#define MSG_EVE_TOTALUPDATENOTHANDLINGEVENT_I _MESSAGE(66010, _("event number %d is not handled by sge_total_update_event"))

#define MSG_COM_ACKTIMEOUT4EV_ISUSIS      _MESSAGE(66011, _("acknowledge timeout after %d seconds for event client " SFN " with id " sge_u32 " (" SFN ":%d) on host " SFQ))
#define MSG_COM_NOSHUTDOWNPERMS           _MESSAGE(66012, _("shutdown requires manager privileges"))
#define MSG_COM_SHUTDOWNNOTIFICATION_SUS  _MESSAGE(66013, _("sent shutdown notification to event client " SFN " with id " sge_u32 " on host " SFN))
#define MSG_EVE_QMASTERISGOINGDOWN        _MESSAGE(66014, _("do not accept new event clients. Qmaster is going down"))
#define MSG_COM_KILLED_SCHEDULER          _MESSAGE(66015, _("sent shutdown notification to scheduler"))
#define MSG_WRONG_USER_FORFIXEDID         _MESSAGE(66016, _("only a manager can register event clients with a fixed id"))
#define MSG_TO_MANY_DYNAMIC_EC_U          _MESSAGE(66017, _("cannot register event client. Only " sge_u32 " event clients are allowed in the system"))
#define MSG_SET_MAXDYNEVENTCLIENT_U       _MESSAGE(66018, _("max dynamic event clients is set to " sge_u32))
#define MSG_EVE_INCOMPLETEEVENTCLIENT     _MESSAGE(66020, _("wrong event client version"))
#define MSG_COM_ACKTIMEOUT4EV_SUSIS         _MESSAGE(66021, _("removing event client " SFN " with id " sge_u32 " (" SFN ":%d) on host " SFQ " after acknowledge timeout from event client list"))
#define MSG_EVE_NOTOWNER_SUU                _MESSAGE(66022, _("rejected %s of event client " sge_u32 " by user " uid_t_fmt ": the event client belongs to another user"))
#define MSG_EVE_ALREADYSHUTTINGDOWN_SUS     _MESSAGE(66023, _("event client " SFN " with id " sge_u32 " on host " SFN " is already shutting down"))
#define MSG_EVE_SHUTDOWNNOCONNECTION_SUSIS  _MESSAGE(66024, _("removing event client " SFN " with id " sge_u32 " (" SFN ":%d) on host " SFQ " from event client list: it is shutting down and has no connection anymore"))
#define MSG_EVE_WRONGEXITSENDER_USSUSSU     _MESSAGE(66025, _("rejected exit of event client " sge_u32 " from " SFN "/" SFN "/" sge_u32 ": the event client was registered from " SFN "/" SFN "/" sge_u32))
#define MSG_EVE_OWNERCHANGED_UUU            _MESSAGE(66026, _("rejected modify of event client " sge_u32 ": it was permitted for the event client of user " sge_u32 ", the event client now belongs to user " sge_u32))

// clang-format on
