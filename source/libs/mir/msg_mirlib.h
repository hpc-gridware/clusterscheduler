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
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Localisable message catalogue of the event mirror library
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

#define MSG_MIRROR_INVALID_OBJECT_TYPE_SI          _MESSAGE(67000, _("%s: invalid object type %d"))
#define MSG_MIRROR_QMASTERALIVETIMEOUTEXPIRED      _MESSAGE(67001, _("qmaster alive timeout expired"))
#define MSG_MIRROR_CALLBACKFAILED_S                _MESSAGE(67002, _("callback function for event " SFQ " failed"))

#define MSG_MIRROR_NOTINITIALIZED                  _MESSAGE(67003, _("event client not yet initialized"))
#define MSG_MIRROR_BADARG                          _MESSAGE(67004, _("bad argument"))
#define MSG_MIRROR_TIMEOUT                         _MESSAGE(67005, _("timeout"))
#define MSG_MIRROR_DUPLICATEKEY                    _MESSAGE(67006, _("duplicate key"))
#define MSG_MIRROR_KEYNOTFOUND                     _MESSAGE(67007, _("key not found"))
#define MSG_MIRROR_CALLBACKFAILED                  _MESSAGE(67008, _("callback failed"))
#define MSG_MIRROR_PROCESSERRORS                   _MESSAGE(67009, _("errors processing events"))
#define MSG_MIRROR_OK                              _MESSAGE(67010, _("ok"))
#define MSG_MIRROR_RESYNC_UUU                      _MESSAGE(67019, _("the mirrored lists of event client " sge_u32 " disagree with the qmaster: " sge_u32 " callbacks failed within " sge_u32 " seconds. Requesting a new registration, which answers with a total update of all subscribed lists"))
#define MSG_MIRROR_CANNOTPACKFILTER_S              _MESSAGE(67020, _("cannot set the filter or field selection of the events of object type " SFQ ", the object type is not subscribed"))
#define MSG_MIRROR_SUBSCRIBEFAILED_SS              _MESSAGE(67021, _(SFN " cannot subscribe the events it needs: " SFN ", it is not started"))
#define MSG_MIRROR_INITIALEVENTSFAILED_S           _MESSAGE(67022, _(SFN " could not apply its initial lists, it registers again to get a total update of all subscribed lists"))
#define MSG_MIRROR_INITIALEVENTSTIMEOUT_SU         _MESSAGE(67023, _(SFN " did not get its initial lists within " sge_u32 " seconds, qmaster is not started"))
#define MSG_MIRROR_INITIALEVENTSWAITING_SU         _MESSAGE(67024, _("still waiting for the initial lists of " SFN " after " sge_u32 " seconds"))
#define MSG_MIRROR_INITIALEVENTSUNAPPLIED_SU       _MESSAGE(67025, _(SFN " could not apply its initial lists after " sge_u32 " registrations, qmaster is not started"))

#define MSG_JOB_RECEIVEDINVALIDUSAGEEVENTFORJOB_S  _MESSAGE(67012, _("received invalid job usage event for job " SFN))
#define MSG_JOB_CANTFINDJOBFORUPDATEIN_SS          _MESSAGE(67014, _("can't find job " SFN " for update in function " SFN))
#define MSG_JOB_CANTFINDJATASKFORUPDATEIN_SS       _MESSAGE(67015, _("can't find array task " SFN " for update in function " SFN))
#define MSG_JOB_CANTFINDPETASKFORUPDATEIN_SS       _MESSAGE(67016, _("can't find parallel task " SFN " for update in function " SFN))
#define MSG_CQUEUE_CANTFINDFORUPDATEIN_SS          _MESSAGE(67017, _("can't find cluster queue " SFN " for update in function " SFN))
#define MSG_QINSTANCE_CANTFINDFORUPDATEIN_SS       _MESSAGE(67018, _("can't find queue instance " SFN " for update in function " SFN))

// clang-format on
