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
 * @brief Localisable message catalogue of the event client library
 *
 * Message ids in the range [65000;65099] are reserved for the event client
 * library. Each entry pairs an id with its text; the id is what the message
 * catalogue is keyed on and must never be reused for different text.
 *
 * Do not write the message macro's name followed by an opening parenthesis
 * anywhere in this file's comments: the testsuite parses these headers line by
 * line looking for exactly that string, and a prose line carrying it fails
 * `update_macro_messages_list` during test setup.
 *
 * @see @ref evc
 */

#include "uti/sge_string.h"

// clang-format off

#define MSG_COMMD_FAILEDTOSENDACKEVENTDELIVERY        _MESSAGE(65000, _("failed to send ACK_EVENT_DELIVERY"))
#define MSG_EVENT_HIGHESTEVENTISXWHILEWAITINGFORY_UU  _MESSAGE(65001, _("highest event number is " sge_u32 " while waiting for " sge_u32))
#define MSG_EVENT_SMALLESTEVENTXISGRTHYWAITFOR_UU     _MESSAGE(65002, _("smallest event number " sge_u32 " is greater than number " sge_u32 " i'm waiting for"))
#define MSG_EVENT_EVENTSWITHNOINCREASINGNUMBERS       _MESSAGE(65003, _("got events with not increasing numbers"))
#define MSG_EVC_UNPACKREPORTFAILED                    _MESSAGE(65004, _("unpacking the report failed"))
#define MSG_EVENT_ILLEGAL_ID_OR_NAME_US               _MESSAGE(65005, _("Illegal id " sge_u32 " or name " SFQ " in event client registration"))
#define MSG_EVENT_UNINITIALIZED_EC                    _MESSAGE(65006, _("event client not properly initialized"))
#define MSG_EVENT_ILLEGALEVENTID_I                    _MESSAGE(65007, _("illegal event id %d"))
#define MSG_EVENT_ILLEGALFLUSHTIME_I                  _MESSAGE(65008, _("illegal flush time %d - must be in the range [0:63]"))
#define MSG_EVENT_NOTREGISTERED                       _MESSAGE(65009, _("event client not registered"))
#define MSG_EVENT_HAVETOHANDLEEVENTS                  _MESSAGE(65010, _("you have to handle the events sgeE_QMASTER_GOES_DOWN, sgeE_SHUTDOWN and sgeE_ACK_TIMEOUT"))
#define MSG_EVENT_NOTSUBSCRIBED_I                     _MESSAGE(65011, _("event %d is not subscribed, its flush setting is ignored"))
#define MSG_EVENT_NOFILTER_I                          _MESSAGE(65012, _("the filter or field selection of event %d is missing or cannot be copied, the event is unsubscribed unless every client has to handle it"))
// CS-3710: an event package whose Munge credential does not identify the qmaster on the master host
#define MSG_EVC_EVENTSFROMNONMASTER_SSS               _MESSAGE(65013, _("discarding an event package whose credential (component " SFQ ", host " SFQ ") is not the qmaster credential of the master host " SFQ))

// clang-format on
