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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2011 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Localisable message catalogue of qmaster
 */


#include "uti/sge_string.h"

// clang-format off

#define MSG_OBJ_CKPT                   _MESSAGE(33005, _("checkpointing environment"))

#define MSG_JOB_IGNORE_DELETED_TASK_UU _MESSAGE(33013, _("ignoring obtained start order for deleted task: " sge_u32 "." sge_u32))
#define MSG_JOB_NOJOBID                _MESSAGE(33014, _("can't get job id"))
#define MSG_JOB_NOORDERTASK_US         _MESSAGE(33015, _("invalid task number 0 for job " sge_u32 " in " SFQ " order"))
#define MSG_JOB_FINDJOB_U              _MESSAGE(33016, _("unable to find job " sge_u32 " from the scheduler order package"))
#define MSG_JOB_FINDJOBTASK_UU         _MESSAGE(33017, _("unable to find task " sge_u32 " of job " sge_u32))

#define MSG_ORD_OLDVERSION_UUU         _MESSAGE(33018, _("scheduler sent a order for a modified job " sge_u32 "." sge_u32 " (Version: " sge_u32))
#define MSG_ORD_TWICE_UU               _MESSAGE(33019, _("scheduler tries to schedule job " sge_u32 "." sge_u32 " twice"))

#define MSG_OBJ_UNABLE2FINDPE_S        _MESSAGE(33021, _("unable to find pe " SFQ))
#define MSG_OBJ_NOQNAME                _MESSAGE(33022, _("can't get q_name"))
#define MSG_ORD_QVERSION_SUU           _MESSAGE(33023, _("scheduler sent an order for a changed queue " SFQ " (version: old " sge_u32 " new " sge_u32))
#define MSG_ORD_USRPRJVERSION_SUU      _MESSAGE(33024, _("scheduler sent an order for a changed user/project " SFQ " (version: old " sge_u32 ") new " sge_u32))
#define MSG_JOB_JOBACCESSQ_US          _MESSAGE(33025, _("job " sge_u32 " has no access to queue " SFQ))
#define MSG_JOB_FREESLOTS_USUU         _MESSAGE(33026, _("not enough (" sge_u32 ") free slots in queue " SFQ " for job " sge_u32 "." sge_u32))
#define MSG_JOB_QMARKEDERROR_S         _MESSAGE(33027, _("queue " SFQ " is marked QERROR"))
#define MSG_JOB_QSUSPCAL_S             _MESSAGE(33028, _("while scheduling queue " SFQ " was suspended on calendar"))
#define MSG_JOB_QDISABLECAL_S          _MESSAGE(33029, _("while scheduling queue " SFQ " was disabled on calendar"))
#define MSG_JOB_UNABLE2FINDHOST_S      _MESSAGE(33030, _("unable to locate host in exechost list " SFQ))
#define MSG_JOB_UNABLE2STARTJOB_US     _MESSAGE(33031, _("unable to start job " sge_u32 " before cleanup on host " SFN " has finished"))
#define MSG_JOB_HOSTNAMERESOLVE_US     _MESSAGE(33032, _("failed starting job " sge_u32 " - probably hostname resolving problem with " SFQ))
#define MSG_JOB_JOBDELIVER_UU          _MESSAGE(33033, _("failed delivering job " sge_u32 "." sge_u32))
#define MSG_JOB_UNABLE2FINDJOBORD_U    _MESSAGE(33034, _("unable to find job \"" sge_u32 "\" from the ticket order"))
#define MSG_JOB_CHANGETICKETS_UUU      _MESSAGE(33035, _("scheduler tries to change tickets of a non running job " sge_u32 " task " sge_u32 "(state " sge_u32 ")"))
#define MSG_JOB_CHANGEPTICKETS_UU      _MESSAGE(33036, _("scheduler tries to change pending tickets of a non pending job " sge_u32 " task " sge_u32))
#define MSG_JOB_REMOVENOTFINISHED_U    _MESSAGE(33037, _("scheduler tried to remove job " sge_u32 " which is not in state JFINISHED"))
#define MSG_JOB_REMOVENONINTERACT_U    _MESSAGE(33038, _("scheduler tried to remove non interactive job " sge_u32 " by use of a ORT_remove_immediate_job order"))
#define MSG_JOB_REMOVENONIMMEDIATE_U   _MESSAGE(33039, _("scheduler tried to remove non immediate job " sge_u32 " by use of a ORT_remove_immediate_job order"))
#define MSG_JOB_REMOVENOTIDLEIA_U      _MESSAGE(33040, _("scheduler tried to remove interactive job " sge_u32 " but it is not in JIDLE state"))
#define MSG_JOB_NOFREERESOURCEIA_UU    _MESSAGE(33041, _("no free resource for interactive job " sge_u32 "." sge_u32 " for user " SFQ))
#define MSG_JOB_ORDERDELINCOMPLETEJOB_UU  _MESSAGE(33042, _("scheduler tried to remove a incomplete job " sge_u32 "." sge_u32))
#define MSG_JOB_SUSPOTNOTRUN_UU        _MESSAGE(33043, _("got ORT_suspend_on_threshold order for non running task " sge_u32 "." sge_u32))
#define MSG_JOB_UNSUSPOTNOTRUN_UU      _MESSAGE(33044, _("got ORT_unsuspend_on_threshold order for non running task " sge_u32 "." sge_u32))
#define MSG_JOB_UNSUSPOT_UUS           _MESSAGE(33045, _("unsuspending job " sge_u32 "." sge_u32 " according to suspend threshold of queue " SFQ))
#define MSG_JOB_UNABLE2FINDMQ_SU       _MESSAGE(33046, _("unable to find master queue " SFN " of job " sge_u32))
#define MSG_JOB_SUSPTQ_UUS             _MESSAGE(33047, _("suspending job " sge_u32 "." sge_u32 " according to suspend threshold of queue " SFQ))

#define MSG_TOKEN_UNRECOGNIZEDSTRING_S                  _MESSAGE(33050, _("unrecognized string " SFQ))
#define MSG_ANSWER_ERRORINDISABLYEAROFCALENDARXY_SS     _MESSAGE(33051, _("error in disabled_year of calendar " SFQ ": " SFN))
#define MSG_ANSWER_GOTEQUALWITHOUTDAYTIMERANGEORSTATE   _MESSAGE(33052, _("got \"=\" without daytime_range/state"))
#define MSG_ANSWER_FIRSTYESTERDAYINRANGEMUSTBEBEFORESECONDYESTERDAY _MESSAGE(33053, _("first yearday in range must be before second yearday"))
#define MSG_PARSE_MISSINGPOINTAFTERDAY      _MESSAGE(33054, _("missing \".\" after day"))
#define MSG_PARSE_MISSINGPOINTAFTERMONTH    _MESSAGE(33055, _("missing \".\" after month"))
#define MSG_PARSE_WOUTSIDEOFRANGEXYZ_SIIS   _MESSAGE(33056, _(SFQ " outside of range %d-%d of " SFN))
#define MSG_PARSE_XISNOTAY_SS               _MESSAGE(33057, _(SFQ " is not a " SFN))
#define MSG_PARSE_MISSINGDASHINDAYTIMERANGE _MESSAGE(33058, _("missing '-' in daytime range"))
#define MSG_PARSE_RANGEBEGISEQUALTOEND      _MESSAGE(33059, _("range begin is equal to end - use 0-24 instead"))
#define MSG_PARSE_DAYTIMESBEYOND24HNOTALLOWED  _MESSAGE(33060, _("daytimes may not be beyond 24:00"))
#define MSG_PARSE_HOURSPEC                  _MESSAGE(33061, _("hour specification"))
#define MSG_PARSE_MINUTESPEC                _MESSAGE(33062, _("minute specification"))
#define MSG_PARSE_SECONDSSPEC               _MESSAGE(33063, _("seconds specification"))
#define MSG_PARSE_XISNOTASTATESPECIFIER_S   _MESSAGE(33064, _(SFQ " is not a state specifier"))
#define MSG_PARSE_UNRECOGNIZEDTOKENATEND    _MESSAGE(33065, _("unrecognized token at end"))
#define MSG_PARSE_ERRORINDISABLEDWEEKOFCALENDAR_SS _MESSAGE(33066, _("error in disabled_week of calendar " SFQ ": " SFN ""))
#define MSG_PARSE_FOUNDUSELESSWEEKDAYRANGE  _MESSAGE(33067, _("found useless weekday range"))
#define MSG_PARSE_EXPECTEDSTRINGFORWEEKDAY  _MESSAGE(33068, _("expected string for weekday"))
#define MSG_PARSE_XISNOTAWEEKDAY_S          _MESSAGE(33069, _(SFQ " is not a weekday"))
#define MSG_PARSE_OVERFLOWERRORWHILEPARSING _MESSAGE(33070, _("overflow error while parsing"))

#define MSG_GDI_SIG_DIGIT_SS           _MESSAGE(33071, _("denied: attribute " SFQ " contains invalid value " SFQ))
#define MSG_GDI_APATH_S                _MESSAGE(33073, _("denied: path given for " SFQ " must start with an \"/\""))
#define MSG_GDI_VARS_SS                _MESSAGE(33074, _("parameter " SFQ ": " SFN))
#define MSG_GDI_VALUE_S                _MESSAGE(33075, _("denied: attribute " SFQ " contains invalid value (null)"))
#define MSG_GDI_TYPE_MEM_SS            _MESSAGE(33076, _("value for attribute " SFN " " SFQ " is not a memory value"))
#define MSG_GDI_TYPE_TIME_SS           _MESSAGE(33077, _("value for attribute " SFN " " SFQ " is not a time value"))
#define MSG_GDI_KEYSTR_NULL_S          _MESSAGE(33078, _("nullptr pointer passed as object name for " SFQ))
#define MSG_GDI_MULTIPLE_OCCUR_SSSS    _MESSAGE(33079, _("denied: multiple occurances of " SFN " " SFQ " in " SFN " " SFQ))
#define MSG_GDI_KEYSTR_PATTERNCHAR_SS  _MESSAGE(33080, _("wildcard expression characters (*?[]&|!()) are not allowed in the name of a " SFN ": " SFQ))
#define MSG_GDI_KEYSTR_FIRSTCHAR_SC    _MESSAGE(33081, _(SFN " (\'%c\') not allowed as first character of objectname"))
#define MSG_GDI_KEYSTR_FIRSTCHAR_S     _MESSAGE(33082, _(SFN " not allowed as first character of objectname"))
#define MSG_GDI_KEYSTR_MIDCHAR_SC      _MESSAGE(33083, _(SFN " (\'%c\') not allowed in objectname"))
#define MSG_GDI_KEYSTR_MIDCHAR_S       _MESSAGE(33084, _(SFN " not allowed in objectname"))
#define MSG_GDI_KEYSTR_KEYWORD_SS      _MESSAGE(33085, _(SFN " (" SFQ ") not allowed as objectname"))
#define MSG_GDI_KEYSTR_KEYWORD         _MESSAGE(33086, _("Keyword"))
#define MSG_GDI_KEYSTR_DOT             _MESSAGE(33087, _("Dot"))
#define MSG_GDI_KEYSTR_HASH            _MESSAGE(33088, _("Hash"))
#define MSG_GDI_KEYSTR_RETURN          _MESSAGE(33089, _("Return"))
#define MSG_GDI_KEYSTR_TABULATOR       _MESSAGE(33090, _("Tabulator"))
#define MSG_GDI_KEYSTR_CARRIAGERET     _MESSAGE(33091, _("Carriage return"))
#define MSG_GDI_KEYSTR_SPACE           _MESSAGE(33092, _("Space"))
#define MSG_GDI_KEYSTR_SLASH           _MESSAGE(33093, _("Slash"))
#define MSG_GDI_KEYSTR_COLON           _MESSAGE(33094, _("Colon"))
#define MSG_GDI_KEYSTR_QUOTE           _MESSAGE(33095, _("Quote"))
#define MSG_GDI_KEYSTR_DBLQUOTE        _MESSAGE(33096, _("Double quote"))
#define MSG_GDI_KEYSTR_BACKSLASH       _MESSAGE(33097, _("Backslash"))
#define MSG_GDI_KEYSTR_BRACKETS        _MESSAGE(33098, _("Brackets"))
#define MSG_GDI_KEYSTR_BRACES          _MESSAGE(33099, _("Braces"))
#define MSG_GDI_KEYSTR_PARENTHESIS     _MESSAGE(33100, _("Parenthesis"))
#define MSG_GDI_KEYSTR_AT              _MESSAGE(33101, _("At"))
#define MSG_GDI_KEYSTR_PIPE            _MESSAGE(33102, _("Pipe"))
#define MSG_GDI_KEYSTR_PERCENT         _MESSAGE(33103, _("Percent"))
#define MSG_GDI_KEYSTR_ASTERISK        _MESSAGE(33104, _("Asterisk"))
#define MSG_COM_ACK_S                  _MESSAGE(33105, _("ack event from " SFN))
#define MSG_COM_ACKEVENTFORUNKNOWNJOB_SU _MESSAGE(33106, _("ack event from host " SFN " for unknown job " sge_u32))
#define MSG_COM_ACKEVENTFORUNKNOWNTASKOFJOB_SUU _MESSAGE(33107, _("ack event from host " SFN " for unknown task " sge_u32 " of job " sge_u32))
#define MSG_COM_UNKNOWN_TAG            _MESSAGE(33108, _("received unknown ack tag " sge_u32))

#define MSG_COM_ACK_QUEUE_SS           _MESSAGE(33112, _("ack event from host " SFN " for unknown queue " SFQ))
#define MSG_COM_ACK_UNKNOWN_S          _MESSAGE(33113, _("unknown ack event from host " SFN))

#define MSG_GDI_WRONG_GDI_SSISS  _MESSAGE(33115, _("denied: client (" SFN "/" SFN "/%d) uses GDI version " SFN " while qmaster uses version " SFN))
#define MSG_GDI_WRONG_GDI_SSIUS  _MESSAGE(33116, _("denied: client (" SFN "/" SFN "/%d) uses GDI version 0x" sge_x32 " while qmaster uses version " SFN))
#define MSG_GDI_NULL_IN_GDI_SSS  _MESSAGE(33117, _("denied: got nullptr in " SFN "/" SFN " of gdi request from host " SFQ))
#define MSG_GDI_OKNL             _MESSAGE(33118, _("ok"))
#define MSG_GDI_WRONG_EDITION_SSISSS _MESSAGE(33119, _("denied: client (" SFN "/" SFN "/%d) belongs to " SFN ", qmaster to " SFN " - one installation must use one edition, release " SFN " on both sides"))
#define MSG_MEM_MALLOC           _MESSAGE(33121, _("malloc failure"))
#define MSG_SGETEXT_UNKNOWNOP    _MESSAGE(33122, _("unknown operation"))

#define MSG_SGETEXT_OPNOIMPFORTARGET_S           _MESSAGE(33125, _("operation not implemented for target in " SFN))

#define MSG_SGETEXT_NOSUBMITORADMINHOST_S        _MESSAGE(33128, _("denied: host " SFQ " is neither submit nor admin host"))
#define MSG_SGETEXT_ALREADYEXISTS_SS             _MESSAGE(33129, _("" SFN " " SFQ " already exists"))
#define MSG_SGETEXT_JOBINFOMESSAGESOUTDATED      _MESSAGE(33130, _("Can not get job info messages, scheduler is not available"))
#define MSG_GDI_EVENTCLIENTIDFORMAT_S     _MESSAGE(33131, _("invalid event client id format " SFQ))
#define MSG_OBJ_CALENDAR                  _MESSAGE(33132, _("calendar"))
#define MSG_EVE_TE4CAL_S                  _MESSAGE(33133, _("got timer event for unknown calendar " SFQ))
#define MSG_EVE_TE4AR_U                   _MESSAGE(33134, _("got timer event for unknown AR " sge_u32))
#define MSG_SGETEXT_REMOVEDFROMLIST_SSSS  _MESSAGE(33135, _("" SFN "@" SFN " removed " SFQ " from " SFN " list"))
#define MSG_INVALID_CENTRY_DEL_S          _MESSAGE(33136, _("The built-in complex " SFQ " cannot be deleted"))
#define MSG_COM_CANT_DELIVER_UNHEARD_SSU  _MESSAGE(33137, _("got max. unheard timeout for target " SFQ " on host " SFQ ", can't deliver job \"" sge_u32 "\""))
#define MSG_OBJ_UNABLE2FINDCKPT_S     _MESSAGE(33138, _("can't find checkpointing object " SFQ))
#define MSG_OBJ_UNABLE2CREATECKPT_SU  _MESSAGE(33139, _("can't create checkpointing object " SFQ " for job " sge_u32))
#define MSG_COM_SENDJOBTOHOST_US      _MESSAGE(33142, _("can't send job \"" sge_u32"\" to host " SFQ))
#define MSG_COM_RESENDUNKNOWNJOB_UU   _MESSAGE(33143, _("cannot resend unknown job " sge_u32 "." sge_u32))
#define MSG_JOB_UNKNOWNGDIL4TJ_UU     _MESSAGE(33144, _("transfering job " sge_u32 "." sge_u32 " has an invalid gdi list --- deleting"))
#define MSG_JOB_NOQUEUE4TJ_SUU        _MESSAGE(33145, _("queue " SFQ " in transiting job " sge_u32 "." sge_u32 " doesn't exist. deleting task"))
#define MSG_JOB_NOHOST4TJ_SUU         _MESSAGE(33146, _("execution host " SFQ " for transfering job " sge_u32 "." sge_u32 " doesn't exist. deleting task"))
#define MSG_JOB_NOPE4TJ_SUU           _MESSAGE(33147, _("parallel environment " SFQ " for transfering job " sge_u32 "." sge_u32 " doesn't exist. deleting job"))
#define MSG_JOB_DELIVER2Q_UUS         _MESSAGE(33148, _("failed to deliver job " sge_u32 "." sge_u32 " to queue " SFQ))
#define MSG_JOB_RESCHEDULE_UU         _MESSAGE(33159, _("rescheduling job " sge_u32 "." sge_u32))
#define MSG_RU_CANCELED_S             _MESSAGE(33160, _("Due to a modification of the reschedule_unknown timeout rescheduling for host " SFN " was canceled."))

/* CR: don't localize mail subject, until we send it in Mime format!
 *  The message definition is not l10n'ed (no _() macro used)!!!
 */
#define MSG_RU_MAILSUB_SS             "Pushed rescheduling of " SFN " " SFN

#define MSG_RU_REAPING_NOT_RESTARTABLE_SS _MESSAGE(33162, _("Reaping not restartable " SFN " " SFN))
#define MSG_RU_MAILBODY_SSSS          _MESSAGE(33163, _("Your " SFN " " SFN " is was running on host " SFN ". " SFN " manually/automatic rescheduling for this " SFN "."))
#define MSG_RU_MAILTYPE               _MESSAGE(33164, _("job rescheduling"))
#define MSG_RU_PUSHEDR                _MESSAGE(33165, _("Pushed"))
#define MSG_RU_FORCEDR                _MESSAGE(33166, _("Forced"))
#define MSG_RU_MSGFILEINFO            _MESSAGE(33167, _(SFN " rescheduling of " SFN " " SFN " on host " SFN))
#define MSG_RU_TYPEJOBARRAY           _MESSAGE(33168, _("job-array task"))
#define MSG_RU_TYPEJOB                _MESSAGE(33169, _("job"))
#define MSG_RU_JR_ERRSTR              _MESSAGE(33170, _("manual/auto rescheduling"))
#define MSG_RU_NOT_RESTARTABLE_SS     _MESSAGE(33171, _("The " SFN " " SFN " is not restartable"))
#define MSG_RU_INTERACTIVEJOB_SSS     _MESSAGE(33172, _(SFN " is a qsh, qlogin, qrsh or a qrlogin " SFN ". These types of " SFN " are not restartable"))
#define MSG_RU_CKPTNOTVALID_SSS       _MESSAGE(33173, _(SFN " requests ckpt object " SFN ". Therefore this " SFN " is not restartable."))
#define MSG_RU_CKPTEXIST_SS           _MESSAGE(33174, _(SFN " requests ckpt object " SFN ". This ckpt object does not exist."))
#define MSG_RU_INDELETEDSTATE_SS      _MESSAGE(33175, _("The " SFN " " SFN " is already in deleted state. No rescheduling!"))
#define MSG_RU_NORERUNQUEUE_SSS       _MESSAGE(33176, _("The " SFN " " SFN " is running in queue " SFN " where jobs are not rerunable."))

#define MSG_OBJ_DELGLOBALHOST         _MESSAGE(33177, _("denied: pseudo host \"global\" may not be deleted"))
#define MSG_OBJ_LOADREPORTIVAL_SS     _MESSAGE(33178, _("host " SFQ ": " SFQ " is not a valid time value for \"load_report_time\" - assuming 120 seconds"))
#define MSG_OBJ_RESCHEDULEUNKN_SS     _MESSAGE(33179, _("host " SFQ ": " SFQ " is not a valid time value for \"reschedule_unknown\" - assuming 0 => no auto rescheduling"))
#define MSG_OBJ_SHUTDOWNPERMS         _MESSAGE(33180, _("shutting down execd requires manager privileges"))
#define MSG_OBJ_NOEXECDONHOST_S       _MESSAGE(33181, _("no execd known on host " SFN))
#define MSG_COM_NONOTIFICATION_SSS    _MESSAGE(33182, _("failed sending " SFN " notification to " SFN " execd host " SFN))
#define MSG_COM_NOTIFICATION_SSS      _MESSAGE(33184, _("sent " SFN " notification to " SFN " execd host " SFN))
#define MSG_MAIL_AROKBODY_USSS        _MESSAGE(33185, _("Advance Reservation " sge_u32 " (" SFN ") Error resolved\n User       = " SFN "\n Error resolved Time = " SFN))
#define MSG_OBJ_UNKNOWN               _MESSAGE(33186, _("unknown"))
#define MSG_NOTIFY_SHUTDOWNANDKILL    _MESSAGE(33187, _("shutdown and kill"))
#define MSG_NOTIFY_SHUTDOWN           _MESSAGE(33188, _("shutdown"))

/* CR: don't localize mail subject, until we send it in Mime format!
 *  The message definition is not l10n'ed (no _() macro used)!!!
 */
#define MSG_MAIL_JOBKILLEDSUBJ_US     "Job " sge_u32 " (" SFN ") Killed"
#define MSG_MAIL_ARSTARTEDSUBJ_US     "Advance Reservation " sge_u32 " (" SFN ") Started"
#define MSG_MAIL_AREXITEDSUBJ_US      "Advance Reservation " sge_u32 " (" SFN ") Finished"
#define MSG_MAIL_ARDELETEDSUBJ_US     "Advance Reservation " sge_u32 " (" SFN ") Deleted"
#define MSG_MAIL_ARERRORSUBJ_US       "Advance Reservation " sge_u32 " (" SFN ") Error"
#define MSG_MAIL_AROKSUBJ_US          "Advance Reservation " sge_u32 " (" SFN ") Error resolved"

#define MSG_MAIL_JOBKILLEDBODY_USS    _MESSAGE(33189, _("Job " sge_u32 " (" SFN ") was killed due to a kill execd on host " SFN))
#define MSG_OBJ_INVALIDHOST_S         _MESSAGE(33190, _("invalid hostname " SFQ))
#define MSG_OBJ_NOADDHOST_S           _MESSAGE(33191, _("adding host " SFQ " failed"))
#define MSG_LOG_REGISTER_SS           _MESSAGE(33192, _(SFN " on " SFN " registered"))
#define MSG_OBJ_NOSCALING4HOST_SS     _MESSAGE(33193, _("denied: scaling attribute " SFQ " is not configured for host " SFQ))
#define MSG_SGETEXT_ISNOEXECHOST_S    _MESSAGE(33194, _(SFQ " is not an execution host"))
#define MSG_SGETEXT_NOEXECHOSTS       _MESSAGE(33195, _("there are no execution hosts to kill"))
#define MSG_SGETEXT_CANTDELADMINQMASTER_S _MESSAGE(33196, _("denied: can't delete master host " SFQ " from admin host list"))
#define MSG_MAIL_ARSTARTBODY_USSS     _MESSAGE(33197, _("Advance Reservation " sge_u32 " (" SFN ") Started\n User       = " SFN "\n Start Time = " SFN))
#define MSG_MAIL_AREXITBODY_USSS      _MESSAGE(33198, _("Advance Reservation " sge_u32 " (" SFN ") Finished\n User       = " SFN "\n End Time = " SFN))
#define MSG_MAIL_ARDELETETBODY_USSS   _MESSAGE(33199, _("Advance Reservation " sge_u32 " (" SFN ") Deleted\n User       = " SFN "\n Delete Time = " SFN))
#define MSG_MAIL_ARERRORBODY_USSS     _MESSAGE(33200, _("Advance Reservation " sge_u32 " (" SFN ") Error\n User       = " SFN "\n Error Time = " SFN))
#define MSG_CANT_ASSOCIATE_LOAD_SS    _MESSAGE(33201, _("got load report from host " SFQ " - reports load value for host " SFQ))

#define MSG_JOB_NORESUBPERMS_SSS      _MESSAGE(33202, _("job rejected: " SFN "@" SFN " is not allowed to resubmit jobs of user " SFN))
#define MSG_JOB_NOPERMS_SS            _MESSAGE(33203, _("job rejected: " SFN "@" SFN " is not allowed to submit jobs"))
#define MSG_JOB_MORETASKSTHAN_U       _MESSAGE(33204, _("job rejected: You try to submit a job with more than " sge_u32 " tasks"))
#define MSG_JOB_UID2LOW_II            _MESSAGE(33205, _("job rejected: your user id %d is lower than minimum user id %d of cluster configuration"))
#define MSG_JOB_GID2LOW_II            _MESSAGE(33206, _("job rejected: your group id %d is lower than minimum group id %d of cluster configuration"))
#define MSG_JOB_ALLOWEDJOBSPERUSER_UU  _MESSAGE(33207, _("job rejected: Only " sge_u32 " jobs are allowed per user (current job count: " sge_u32 ")"))
#define MSG_JOB_ALLOWEDJOBSPERCLUSTER _MESSAGE(33208, _("job rejected: Only " sge_u32 " jobs are allowed per cluster"))
#define MSG_JOB_MASTERSLAVENONPE      _MESSAGE(33209, _("job rejected: specification of master or slave specific requests is not allowed for non-parallel jobs"))
#define MSG_JOB_NOSCRIPT              _MESSAGE(33211, _("job rejected: no script in your request"))
#define MSG_JOB_PEUNKNOWN_S           _MESSAGE(33212, _("job rejected: the requested parallel environment " SFQ " does not exist"))
#define MSG_JOB_CKPTUNKNOWN_S         _MESSAGE(33213, _("job rejected: the requested checkpointing environment " SFQ " does not exist"))
#define MSG_JOB_SLAVEPERJOBREQUEST_S  _MESSAGE(33214, _("job rejected: requesting per job consumable " SFQ " for slave tasks does not make sense"))
#define MSG_JOB_PERHOSTINBOTHMASTERSLAVE_S _MESSAGE(33215, _("job rejected: per host consumable " SFQ " both as master and slave request is not allowed"))
#define MSG_JOB_CKPTMINUSC            _MESSAGE(33216, _("job rejected: checkpointing with \"-c n\" requested"))
#define MSG_JOB_CKPTDENIED            _MESSAGE(33217, _("checkpointing denied"))
#define MSG_JOB_NOTINANYQ_S           _MESSAGE(33218, _("warning: " SFN " your job is not allowed to run in any queue"))
#define MSG_JOB_PRJUNKNOWN_S          _MESSAGE(33219, _("job rejected: the requested project " SFQ " does not exist"))
#define MSG_JOB_USRUNKNOWN_S          _MESSAGE(33220, _("job rejected: the user " SFQ " does not exist"))
#define MSG_JOB_PRJNOSUBMITPERMS_S    _MESSAGE(33222, _("job rejected: project " SFQ " is not allowed to submit jobs"))
#define MSG_JOB_PRJREQUIRED           _MESSAGE(33223, _("job rejected: no project was supplied and only certain projects are allowed to submit jobs"))
#define MSG_JOB_NODEADLINEUSER_S      _MESSAGE(33224, _("job rejected: the user " SFQ " is no deadline initiation user"))
#define MSG_JOB_NONADMINPRIO          _MESSAGE(33225, _("job rejected: positive submission priority requires operator privileges"))
#define MSG_JOB_NOWRITE_US            _MESSAGE(33227, _("job " sge_u32 " was rejected cause it can't be written: " SFN))
#define MSG_JOB_NOWRITE_U             _MESSAGE(33228, _("job " sge_u32 " was rejected cause it couldn't be written"))
#define MSG_JOB_DEPENDENCY_CYCLE_UU   _MESSAGE(33229, _("job " sge_u32 " dependency change would generate a dependency cycle with job " sge_u32))
#define MSG_JOB_MASTERSLAVESOFTQUEUE  _MESSAGE(33230, _("job rejected: specification of master or slave specific soft queue requests is not allowed"))
#define MSG_JOB_MASTERSLAVESOFTREQ    _MESSAGE(33231, _("job rejected: specification of master or slave specific soft resource requests is not allowed"))
#define MSG_JOB_GLOBALMASTERSLAVE_SSS _MESSAGE(33232, _("job rejected: overwriting global %s request %s in %s resource requests is not allowed"))
#define MSG_JOB_GLOBALMASTERSLAVEQ_S  _MESSAGE(33233, _("job rejected: overwriting global hard queue requests in %s scope is not allowed"))
#define MSG_JOB_SUBMITJOB_US          _MESSAGE(33234, _("Your job " sge_u32 " (" SFQ ") has been submitted"))
#define MSG_JOB_SUBMITJOBARRAY_UUUUS  _MESSAGE(33235, _("Your job-array " sge_u32 "." sge_u32 "-" sge_u32 ":" sge_u32 " (" SFQ ") has been submitted"))
#define MSG_LOG_NEWJOB                _MESSAGE(33236, _("new job"))
#define MSG_JOB_GLOBALMASTERSLAVEA_S  _MESSAGE(33237, _("job rejected: overwriting global allocation_rule in %s requests is not allowed"))
#define MSG_JOB_MASTERSLAVE_A_SS      _MESSAGE(33238, _("job rejected: overwriting allocation_rule to " SFQ " is not allowed in scope " SFN))
#define MSG_JOB_JOB                   _MESSAGE(33239, _("Job"))
#define MSG_JOB_FORCEDDELETEPERMS_S   _MESSAGE(33240, _(SFQ " - forcing a job deletion requires manager privileges"))
#define MSG_DELETEPERMS_SSU           _MESSAGE(33241, _(SFN " - you do not have the necessary privileges to delete the " SFN " \"" sge_u32 "\""))
#define MSG_JOB_DELETETASK_SUU        _MESSAGE(33242, _(SFN " has deleted job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_DELETETASKS_SSU       _MESSAGE(33243, _(SFN " has deleted job-array tasks " SFN " of job " sge_u32))
#define MSG_JOB_DELETEX_SSU           _MESSAGE(33244, _(SFN " has deleted " SFN " " sge_u32))
#define MSG_JOB_DISCONTINUEDTRANS_SU  _MESSAGE(33245, _("Discontinued delete transaction of user " SFQ " after job " sge_u32))
#define MSG_JOB_UNABLE2FINDQOFJOB_S   _MESSAGE(33246, _("can't locate the queue " SFQ " associated with this job"))

/* CR: don't localize mail subject, until we send it in Mime format!
 *  The message definition is not l10n'ed (no _() macro used)!!!
 */
#define MSG_MAIL_TASKKILLEDSUBJ_UUS   "Job-array task " sge_u32 "." sge_u32 " (" SFN ") Killed"


#define MSG_MAIL_TASKKILLEDBODY_UUSSS _MESSAGE(33247, _("Job-array task " sge_u32 "." sge_u32 " (" SFN ") was killed by " SFN "@" SFN))
#define MSG_MAIL_JOBKILLEDBODY_USSS   _MESSAGE(33248, _("Job " sge_u32 " (" SFN ")  was killed by " SFN "@" SFN))
#define MSG_MAIL_BECAUSE              _MESSAGE(33249, _("because "))
#define MSG_JOB_FORCEDDELTASK_SUU     _MESSAGE(33250, _("warning: " SFN " forced the deletion of job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_FORCEDDELJOB_SU       _MESSAGE(33251, _("warning: " SFN " forced the deletion of job " sge_u32))
#define MSG_COM_NOSYNCEXECD_SU        _MESSAGE(33252, _(SFN " unable to sync state with remote execd for the deletion of job \"" sge_u32 "\""))
#define MSG_JOB_REGDELTASK_SUU        _MESSAGE(33253, _(SFN " has registered the job-array task " sge_u32 "." sge_u32 " for deletion"))
#define MSG_JOB_REGDELX_SSU           _MESSAGE(33254, _(SFN " has registered the " SFN " " sge_u32 " for deletion"))
#define MSG_JOB_CHANGEATTR            _MESSAGE(33255, _("change job attributes"))
#define MSG_JOB_NOALTERNOWRITE_U      _MESSAGE(33256, _("alternation of job " sge_u32 " was rejected cause it couldn't be written"))
#define MSG_JOB_CHANGESHAREFUNC       _MESSAGE(33257, _("change share of job functional tickets"))
#define MSG_JOB_SETSHAREFUNC_SSUUU    _MESSAGE(33258, _(SFN "@" SFN " sets job functional ticket share of job " sge_u32 "." sge_u32 " to " sge_u32))
#define MSG_JOB_RMHOLDMNG             _MESSAGE(33259, _("remove manager hold"))
#define MSG_JOB_SETHOLDMNG            _MESSAGE(33260, _("set manager hold"))
#define MSG_JOB_RMHOLDOP              _MESSAGE(33261, _("remove operator hold"))
#define MSG_JOB_SETHOLDOP             _MESSAGE(33262, _("set operator hold"))
#define MSG_JOB_RMHOLDUSER            _MESSAGE(33263, _("remove user hold"))
#define MSG_JOB_SETHOLDUSER           _MESSAGE(33264, _("set user hold"))
#define MSG_JOB_HOLD                  _MESSAGE(33265, _("hold"))
#define MSG_JOB_NOJOBARRAY_U          _MESSAGE(33266, _(sge_u32" is no job array"))
#define MSG_JOB_CHANGEOVERRIDETICKS   _MESSAGE(33267, _("change amount of override tickets"))
#define MSG_JOB_SETOVERRIDETICKS_SSUU _MESSAGE(33268, _(SFN "@" SFN " sets override tickets of job " sge_u32 " to " sge_u32))
#define MSG_JOB_PRIOINC               _MESSAGE(33269, _("increase job priority"))
#define MSG_JOB_JOBSHARESET_SSUU      _MESSAGE(33270, _(SFN "@" SFN " sets job share of job " sge_u32 " to " sge_u32))
#define MSG_JOB_ACCOUNT               _MESSAGE(33271, _("account"))
#define MSG_JOB_WD                    _MESSAGE(33272, _("working directory"))
#define MSG_JOB_STARTTIME             _MESSAGE(33273, _("start time"))
#define MSG_JOB_STDERRPATHLIST        _MESSAGE(33274, _("stderr path list"))
#define MSG_JOB_STDOUTPATHLIST        _MESSAGE(33275, _("stdout path list"))
#define MSG_JOB_HOLDLISTMOD_USS       _MESSAGE(33276, _("modified job id hold list of job " sge_u32 "\n   blocking jobs: " SFN "\n   exited jobs:   " SFN))
#define MSG_JOB_MERGEOUTPUT           _MESSAGE(33277, _("output merge behaviour"))
#define MSG_JOB_RESERVE               _MESSAGE(33699, _("reservation behaviour"))
#define MSG_JOB_HARDRESOURCELIST      _MESSAGE(33278, _("hard resource list"))
#define MSG_JOB_SOFTRESOURCELIST      _MESSAGE(33279, _("soft resource list"))
#define MSG_JOB_MAILOPTIONS           _MESSAGE(33280, _("mail options"))
#define MSG_JOB_MAILLIST              _MESSAGE(33281, _("mail list"))
#define MSG_JOB_JOBNAME               _MESSAGE(33282, _("job name"))
#define MSG_JOB_NOTIFYBEHAVIOUR       _MESSAGE(33283, _("notify behaviour"))
#define MSG_JOB_SLOTRANGE             _MESSAGE(33284, _("slot range"))
#define MSG_JOB_HOLDARRAYLISTMOD_USS  _MESSAGE(33285, _("modified job id hold array list of job " sge_u32 "\n   blocking jobs: " SFN "\n   exited jobs:   " SFN))
#define MSG_JOB_HARDQLIST             _MESSAGE(33286, _("hard queue list"))
#define MSG_JOB_SOFTQLIST             _MESSAGE(33287, _("soft queue list"))
#define MSG_JOB_MASTERHARDQLIST       _MESSAGE(33288, _("master hard queue list"))
#define MSG_JOB_RESTARTBEHAVIOR       _MESSAGE(33289, _("restart behaviour"))
#define MSG_JOB_SHELLLIST             _MESSAGE(33290, _("shell list"))
#define MSG_JOB_ENVLIST               _MESSAGE(33291, _("environment"))
#define MSG_JOB_QSARGS                _MESSAGE(33292, _("qs args"))
#define MSG_JOB_SCRIPTARGS            _MESSAGE(33293, _("script arguments"))
#define MSG_JOB_CONTEXT               _MESSAGE(33294, _("context"))
#define MSG_JOB_TASK_CONCURRENCY      _MESSAGE(33295, _("task concurrency"))

#define MSG_NOSEQNRREAD_SSS           _MESSAGE(33296, _("can't read " SFN " sequence number in file " PFQMAX ": " SFN))
#define MSG_NOSEQFILEOPEN_SSS         _MESSAGE(33297, _("can't open " SFN " sequence number file " PFQMAX ": for reading: " SFN " -- guessing next number"))
#define MSG_NOSEQFILECREATE_SSS       _MESSAGE(33298, _("can't create " SFN " sequence number file " PFQMAX ": " SFN " - delaying until next job"))
#define MSG_JOB_NOSUITABLEQ_S         _MESSAGE(33299, _(SFN ": no suitable queues"))
#define MSG_JOB_VERIFYERROR           _MESSAGE(33300, _("error"))
#define MSG_JOB_VERIFYWARN            _MESSAGE(33301, _("warning"))
#define MSG_JOB_VERIFYVERIFY          _MESSAGE(33302, _("verification"))
#define MSG_JOB_VERIFYFOUNDQ          _MESSAGE(33303, _("verification: found suitable queue(s)"))
#define MSG_JOB_VERIFYFOUNDSLOTS_I    _MESSAGE(33304, _("verification: found possible assignment with %d slots"))
#define MSG_JOB_VERIFYRUNNING         _MESSAGE(33305, _("verification: job is already running"))
#define MSG_NOSEQFILECLOSE_SSS         _MESSAGE(33306, _("can't close " SFN " sequence number file " PFQMAX ": for reading: " SFN))
#define MSG_JOB_MOD_SOFTREQCONSUMABLE_S               _MESSAGE(33307, _("denied: soft requests on consumables like " SFQ " are not supported"))
#define MSG_JOB_MOD_MISSINGRUNNINGJOBCONSUMABLE_S     _MESSAGE(33308, _("denied: former resource request on consumable " SFQ " of running job lacks in new resource request"))
#define MSG_JOB_MOD_ADDEDRUNNINGJOBCONSUMABLE_S       _MESSAGE(33309, _("denied: resource request on consumable " SFQ " of running job was not contained former resource request"))
#define MSG_JOB_MOD_CHANGEDRUNNINGJOBCONSUMABLE_S     _MESSAGE(33310, _("denied: can't change consumable resource request " SFQ " of running job"))
#define MSG_JOB_MOD_ONLYDECRUNNINGJOBCONSUMABLE_S     _MESSAGE(33311, _("denied: can only decrease consumable resource request " SFQ " of running job with -when now"))
#define MSG_JOB_MOD_GOTOWNJOBIDINHOLDJIDOPTION_U      _MESSAGE(33312, _("denied: job \"" sge_u32 "\" may not be it's own jobnet predecessor"))
#define MSG_JOB_MOD_UNKNOWNJOBTOWAITFOR_S             _MESSAGE(33313, _("denied: job " SFQ " not found"))
#define MSG_JOB_MOD_CANONLYSPECIFYHOLDJIDADWITHADOPT  _MESSAGE(33315, _("Can only specify \"-hold_jid_ad\" option with an array job (using \"-t\" option)"))
#define MSG_JOB_MOD_ARRAYJOBMUSTHAVESAMERANGEWITHADOPT _MESSAGE(33316, _("This array job must have the same range of sub-tasks as the dependent array job specified with -hold_jid_ad"))
#define MSG_SGETEXT_NEEDONEELEMENT_SS                 _MESSAGE(33317, _("denied: request format error: need at least one element in sublist " SFQ " in " SFN "()"))
#define MSG_SGETEXT_CANT_MOD_RUNNING_JOBS_U           _MESSAGE(33318, _("job " sge_u32 " can't modify running jobs"))
#define MSG_SGETEXT_MUST_BE_OPR_TO_SS                 _MESSAGE(33319, _("denied: " SFQ " must be operator to " SFN))
#define MSG_SGETEXT_MOD_JOBS_SU                       _MESSAGE(33320, _("modified " SFN " of job " sge_u32))
#define MSG_SGETEXT_DOESNOTEXIST_SU                   _MESSAGE(33321, _("" SFN " \"" sge_u32 "\" does not exist"))
#define MSG_SGETEXT_DOESNOTEXISTTASK_SUS              _MESSAGE(33322, _("job \"" SFN "\" task \"" sge_u32 "\" does not exist for user(s) " SFN))
#define MSG_SGETEXT_DOESNOTEXISTTASKRANGE_SUUUS       _MESSAGE(33323, _("job \"" SFN "\" task id range \"" sge_u32 "-" sge_u32 ":" sge_u32 "\" comprises no tasks under user(s) " SFN))
#define MSG_SGETEXT_NO_PROJECT                        _MESSAGE(33324, _("job rejected: no project assigned to job"))
#define MSG_SGETEXT_MOD_JATASK_SUU                    _MESSAGE(33325, _("modified " SFN " of job-array task " sge_u32 "." sge_u32))
#define MSG_SGETEXT_MUST_BE_MGR_TO_SS                 _MESSAGE(33326, _("denied: " SFQ " must be manager to " SFN))
#define MSG_SGETEXT_MUST_BE_JOB_OWN_TO_SUS            _MESSAGE(33327, _("denied: " SFQ " must be at least owner of job " sge_u32 " to " SFN))
#define MSG_SGETEXT_NOJOBSDELETED                     _MESSAGE(33328, _("No jobs deleted"))
#define MSG_SGETEXT_NOJOBSMODIFIED                    _MESSAGE(33329, _("No jobs modified"))
#define MSG_SGETEXT_THEREARENOJOBS                    _MESSAGE(33330, _("There are no jobs registered"))
#define MSG_SGETEXT_THEREARENOXFORUSERS_SS            _MESSAGE(33331, _("There is no " SFN " registered for the following users: " SFN))
#define MSG_SGETEXT_SPECIFYUSERORID_S                 _MESSAGE(33332, _("You have to specify a username or " SFN " ids"))
#define MSG_SGETEXT_NO_ACCESS2PRJ4USER_SS             _MESSAGE(33334, _("job rejected: no access to project " SFQ " for user " SFQ))
#define MSG_SGETEXT_NOTALLOWEDTOSPECUSERANDJID        _MESSAGE(33335, _("it is not allowed to select users and job ids together"))
#define MSG_SGETEXT_MODIFIEDINLIST_SSUS               _MESSAGE(33336, _("" SFN "@" SFN " modified \"" sge_u32 "\" in " SFN " list"))
#define MSG_JOB_MOD_JOBDEPENDENCY_MEMORY              _MESSAGE(33337, _("could not create job dependency list"))

#define MSG_SGETEXT_SPECIFYONEORALLUSER               _MESSAGE(33338, _("The switch for \"all users\" and a specified \"user list\" are not allowed together"))
#define MSG_SGETEXT_OPTIONONLEONJOBS_U                _MESSAGE(33339, _("The specified option works only on jobs (" sge_u32 ")"))
#define MSG_SGETEXT_DEL_JOB_SS                        _MESSAGE(33340, _("The job " SFN " of user(s) " SFN " does not exist"))
#define MSG_SGETEXT_DOESNOTEXISTTASK_SU               _MESSAGE(33341, _("job \"" SFN "\" task \"" sge_u32 "\" does not exist"))
#define MSG_SGETEXT_DOESNOTEXISTTASKRANGE_SUUU        _MESSAGE(33342, _("job \"" SFN "\" task id range \"" sge_u32 "-" sge_u32 ":" sge_u32 "\" comprises no tasks"))
#define MSG_JSV_THRESHOLD_UU                          _MESSAGE(33343, _("JSV for job " sge_u32 " took " sge_u32 " ms"))

#define MSG_JSV_BINDING_REJECTED_SS                   _MESSAGE(33345, _("job rejected: binding parameter not consistent with strategy (" SFN " is " SFN ")"))

#define MSG_JOB_ALLOCATION_RULE                       _MESSAGE(33346, _("allocation rule"))

#define MSG_OBJ_MANAGER               _MESSAGE(33359, _("manager"))
#define MSG_OBJ_OPERATOR              _MESSAGE(33360, _("operator"))
#define MSG_SGETEXT_MAY_NOT_REMOVE_USER_FROM_LIST_SS  _MESSAGE(33361, _("may not remove user " SFQ " from " SFN " list"))

#define MSG_PE_USEDSLOTSTOOBIG_S      _MESSAGE(33369, _("PE_used_slots of pe " SFN " is greater than PE_slots!"))

#define MSG_CKPT_INVALIDWHENATTRIBUTE_S _MESSAGE(33372, _("Invalid \"when\" attribute for ckpt " SFQ))

#define MSG_LOG_JOBUNKNOWNQMODCMD_U   _MESSAGE(33373, _("unknown job command type " sge_u32))
#define MSG_QUEUE_INVALIDQ_S          _MESSAGE(33374, _("invalid queue " SFQ))
#define MSG_QUEUE_INVALIDQORJOB_S     _MESSAGE(33375, _("invalid queue or job " SFQ))
#define MSG_QUEUE_NOCHANGEQPERMS_SS   _MESSAGE(33376, _(SFN " - you have no permission to modify queue " SFQ))
#define MSG_LOG_QUNKNOWNQMODCMD_U      _MESSAGE(33377, _("unknown queue command type " sge_u32))
#define MSG_JOB_NOMODJOBPERMS_SU      _MESSAGE(33378, _(SFN " - you have no permission to modify job \"" sge_u32 "\""))
#define MSG_JOB_CLEARERRORTASK_SSUU   _MESSAGE(33379, _(SFN "@" SFN " cleared error state of job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_CLEARERRORJOB_SSU     _MESSAGE(33380, _(SFN "@" SFN " cleared error state of job " sge_u32))
#define MSG_JOB_NOERRORSTATETASK_UU   _MESSAGE(33381, _("Job-array task " sge_u32 "." sge_u32 " is not in error state"))
#define MSG_JOB_NOERRORSTATEJOB_UU    _MESSAGE(33382, _("Job " sge_u32 " is not in error state"))
#define MSG_QUEUE_NORESCHEDULEQPERMS_SS  _MESSAGE(33391, _(SFN " - you have no permission to reschedule jobs of queue instance " SFQ))
#define MSG_QUEUE_NOCLEANQPERMS       _MESSAGE(33407, _("cleaning a queue requires operator privileges"))
#define MSG_QUEUE_PURGEQ_SSS          _MESSAGE(33408, _(SFN "@" SFN " purged queue " SFQ))
#define MSG_JOB_NOFORCESUSPENDTASK_SUU _MESSAGE(33409, _(SFN " - can't force suspension job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_NOFORCESUSPENDJOB_SU  _MESSAGE(33410, _(SFN " - can't force suspension job " sge_u32))
#define MSG_JOB_FORCESUSPENDTASK_SUU  _MESSAGE(33411, _(SFN " - forced suspension of job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_FORCESUSPENDJOB_SU    _MESSAGE(33412, _(SFN " - forced suspension of job " sge_u32))
#define MSG_JOB_ALREADYSUSPENDED_SUU  _MESSAGE(33413, _(SFN " - job-array task " sge_u32 "." sge_u32 " is already suspended"))
#define MSG_JOB_ALREADYSUSPENDED_SU   _MESSAGE(33414, _(SFN " - job " sge_u32 " is already suspended"))
#define MSG_JOB_ALREADYUNSUSPENDED_SUU  _MESSAGE(33415, _(SFN " - job-array task " sge_u32 "." sge_u32 " is already unsuspended"))
#define MSG_JOB_ALREADYUNSUSPENDED_SU _MESSAGE(33416, _(SFN " - job " sge_u32 " is already unsuspended"))
#define MSG_JOB_NOSUSPENDTASK_SUU     _MESSAGE(33417, _(SFN " - can't suspend job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_NOSUSPENDJOB_SU       _MESSAGE(33418, _(SFN " - can't suspend job " sge_u32))
#define MSG_JOB_NOUNSUSPENDTASK_SUU   _MESSAGE(33419, _(SFN " - can't unsuspend job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_NOUNSUSPENDJOB_SU     _MESSAGE(33420, _(SFN " - can't unsuspend job " sge_u32))
#define MSG_JOB_SUSPENDTASK_SUU       _MESSAGE(33421, _(SFN " - suspended job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_SUSPENDJOB_SU         _MESSAGE(33422, _(SFN " - suspended job " sge_u32))
#define MSG_JOB_UNSUSPENDTASK_SUU     _MESSAGE(33424, _(SFN " - unsuspended job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_UNSUSPENDJOB_SU       _MESSAGE(33425, _(SFN " - unsuspended job " sge_u32))
#define MSG_JOB_RMADMSUSPENDTASK_SSUU _MESSAGE(33426, _(SFN "@" SFN " removed administrator suspension of job-array task " sge_u32 "." sge_u32 " (suspend threshold is still active)"))
#define MSG_JOB_RMADMSUSPENDJOB_SSU   _MESSAGE(33427, _(SFN "@" SFN " removed administrator suspension of job " sge_u32 " (suspend threshold is still active)"))
#define MSG_JOB_NOADMSUSPENDTASK_SUU  _MESSAGE(33428, _(SFN " - job-array task " sge_u32 "." sge_u32 " is not suspended by administrator - modify suspend threshold list of queue to remove suspend state"))
#define MSG_JOB_NOADMSUSPENDJOB_SU    _MESSAGE(33429, _(SFN " - job " sge_u32 " is not suspended by administrator - modify suspend threshold list of queue to remove suspend state"))
#define MSG_JOB_NOFORCEENABLETASK_SUU _MESSAGE(33430, _(SFN " - can't force enabling of job-array task " sge_u32 "." sge_u32 "\""))
#define MSG_JOB_NOFORCEENABLEJOB_SU   _MESSAGE(33431, _(SFN " - can't force enabling of job " sge_u32))
#define MSG_JOB_FORCEENABLETASK_SUU   _MESSAGE(33432, _(SFN " - forced enabling of job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_FORCEENABLEJOB_SU     _MESSAGE(33433, _(SFN " - forced enabling of job " sge_u32))
#define MSG_JOB_FORCEUNSUSPTASK_SSUU  _MESSAGE(33434, _(SFN "@" SFN " forced unsuspension of job-array task " sge_u32 "." sge_u32))
#define MSG_JOB_FORCEUNSUSPJOB_SSU    _MESSAGE(33435, _(SFN "@" SFN " forced unsuspension of job " sge_u32))
#define MSG_EVE_RESENTSIGNALTASK_UU   _MESSAGE(33436, _("got resend signal timer event for unknown array task " sge_u32 "." sge_u32))
#define MSG_EVE_RESENTSIGNALQ_S       _MESSAGE(33437, _("got resend signal timer event for unknown queue " SFN))
#define MSG_COM_NOUPDATEQSTATE_IS     _MESSAGE(33438, _("can't update remote queue state (%d) on queue " SFQ))

#define MSG_OBJ_QUEUE                                 _MESSAGE(33457, _("queue"))

#define MSG_STREE_ADDSTREE_SSII                       _MESSAGE(33474, _(SFN "@" SFN " has added sharetree with %d nodes and %d leafs"))
#define MSG_STREE_MODSTREE_SSII                       _MESSAGE(33475, _(SFN "@" SFN " has modified sharetree with %d nodes and %d leafs"))
#define MSG_STREE_PRJINPTJSUBTREE_SS                  _MESSAGE(33476, _("found project " SFQ " in project " SFQ " sub-tree of share tree"))
#define MSG_STREE_PRJTWICE_S                          _MESSAGE(33477, _("found project " SFQ " twice in share tree"))
#define MSG_STREE_USERNONLEAF_S                       _MESSAGE(33478, _("found user " SFQ " in share tree as a non-leaf node"))
#define MSG_STREE_USERTWICEINPRJSUBTREE_SS            _MESSAGE(33479, _("found user " SFQ " twice in project " SFQ " sub-tree of share tree"))
#define MSG_STREE_USERTNOACCESS2PRJ_SS                _MESSAGE(33480, _("found user " SFQ " with no access to project " SFQ " sub-tree of share tree"))
#define MSG_STREE_USERPRJTWICE_SS                     _MESSAGE(33481, _("found " SFN " " SFQ " twice in share tree"))
#define MSG_STREE_QMASTERSORCETREE_SS                 _MESSAGE(33482, _("tree of qmaster has " SFN "node while source tree has " SFN "node"))
#define MSG_STREE_NOPLUSSPACE                         _MESSAGE(33483, _("no "))
#define MSG_STREE_VERSIONMISMATCH_II                  _MESSAGE(33484, _("trees have different versions: qmaster=%d src=%d"))
#define MSG_STREE_MISSINGNODE_S                       _MESSAGE(33485, _("missing node " SFQ " in dst trees"))
#define MSG_SGETEXT_DOESNOTEXIST_S                    _MESSAGE(33486, _("" SFN " does not exist"))
#define MSG_SGETEXT_REMOVEDLIST_SSS                   _MESSAGE(33487, _("" SFN "@" SFN " removed " SFN " list"))
#define MSG_SGETEXT_FOUND_UP_TWICE_SS                 _MESSAGE(33488, _("denied: found node " SFQ " twice under node " SFQ))
#define MSG_SGETEXT_UNKNOWN_SHARE_TREE_REF_TO_SS      _MESSAGE(33489, _("denied: share tree contains reference to unknown " SFN " " SFQ))

#define MSG_USERPRJ_PRJXSTILLREFERENCEDINENTRYX_SS    _MESSAGE(33490, _("project " SFQ " is still referenced by user " SFQ))
#define MSG_UP_NOADDDEFAULT_S                         _MESSAGE(33491, _("denied: not allowed add a " SFN " with name \"default\""))
#define MSG_UP_ALREADYEXISTS_SS                       _MESSAGE(33492, _("denied: shared namespace between project and user: there is already a " SFN " which is named " SFQ))
#define MSG_OBJ_PRJ                                   _MESSAGE(33509, _("project"))
#define MSG_OBJ_PRJS                                  _MESSAGE(33510, _("projects"))
#define MSG_OBJ_XPRJS                                 _MESSAGE(33511, _("xprojects"))
#define MSG_OBJ_EH                                    _MESSAGE(33512, _("exechost"))
#define MSG_OBJ_CONF                                  _MESSAGE(33513, _("configuration"))
#define MSG_OBJ_GLOBAL                                _MESSAGE(33514, _("global"))
#define MSG_SGETEXT_CANT_DELETE_UP_IN_SHARE_TREE_SS   _MESSAGE(33518, _("denied: may not remove " SFN " " SFQ " still referenced in share tree"))
#define MSG_SGETEXT_PROJECTSTILLREFERENCED_SSSS       _MESSAGE(33519, _("denied: project " SFQ " is still referenced in " SFN " of " SFN " " SFQ))
#define MSG_SGETEXT_UNKNOWNPROJECT_SSSS               _MESSAGE(33520, _("denied: project " SFQ " referenced in " SFN " of " SFN " " SFQ " does not exist"))

#define MSG_SGETEXT_USERSETSTILLREFERENCED_SSSS       _MESSAGE(33524, _("denied: userset " SFQ " is still referenced in " SFN " of " SFN " " SFQ))

#define MSG_OBJ_CPLX                                  _MESSAGE(33534, _("complex"))

#define MSG_SGETEXT_CANT_DEL_CONFIG_S                 _MESSAGE(33541, _("can't delete configuration " SFQ " from list"))
#define MSG_SGETEXT_CANT_DEL_CONFIG2_S                _MESSAGE(33542, _("can't delete configuration " SFQ " from list: configuration does not exist"))
#define MSG_CONF_CANTMERGECONFIGURATIONFORHOST_S      _MESSAGE(33546, _("can't merge configuration for host " SFQ))
#define MSG_CONF_NAMEISNULLINCONFIGURATIONLISTOFX_S   _MESSAGE(33548, _("name == nullptr in configuration list of " SFQ))
#define MSG_CONF_VALUEISNULLFORATTRXINCONFIGURATIONLISTOFY_SS _MESSAGE(33549, _("value == nullptr for attribute " SFQ " in configuration list of " SFQ))
#define MSG_CONF_GOTINVALIDVALUEXFORLOGLEVEL_S        _MESSAGE(33550, _("denied: got invalid value " SFQ " for loglevel"))
#define MSG_CONF_GOTINVALIDVALUEXFORSHELLSTARTMODE_S  _MESSAGE(33551, _("denied: got invalid value " SFQ " for shell_start_mode"))
#define MSG_CONF_GOTINVALIDVALUEXASADMINUSER_S        _MESSAGE(33552, _("denied: got invalid value " SFQ " as admin_user"))
#define MSG_CONF_CANTVERIFYADMINUSER_SS               _MESSAGE(34028, _("denied: can't verify admin_user " SFQ ": " SFN))
#define MSG_HOST_FORGOTTENINHOSTCACHE_IS             _MESSAGE(34029, _("removed %d entries of host " SFQ " from the host name cache"))
#define MSG_QMASTER_TASKEXCEPTION_SSSSS            _MESSAGE(34030, _("request " SFN " " SFN " of " SFN "@" SFN " failed with an internal error: " SFNMAX))
#define MSG_QMASTER_REQUESTSELECTION_SSSS         _MESSAGE(34031, _("refused request of " SFN "@" SFN ": the condition or the field selection of " SFN " " SFN " does not fit the object type"))
#define MSG_CONF_PARAMETERXINCONFIGURATION_SS         _MESSAGE(33553, _("denied: parameter " SFQ " in configuration: " SFQ))
#define MSG_CONF_INFNOTALLOWEDFORATTRXINCONFLISTOFY_SS _MESSAGE(33554, _("infinity not allowed for attribute " SFQ " in configuration list of " SFQ))
#define MSG_CONF_FORMATERRORFORXINYCONFIG_SS          _MESSAGE(33555, _("format error for " SFQ " in " SFQ " configuration"))
#define MSG_CONF_GOTINVALIDVALUEXFORSHELL_S           _MESSAGE(33556, _("denied: got invalid value " SFQ " for shell"))

#define MSG_OBJ_UNKNOWNQ              _MESSAGE(33557, _("<unknown queue>"))
#define MSG_OBJ_UNKNOWNHOST           _MESSAGE(33558, _("<unknown host>"))
#define MSG_JOB_WRITEJFINISH_S        _MESSAGE(33559, _("writing job finish information: can't locate queue " SFQ))
#define MSG_JOB_JFINISH_UUS           _MESSAGE(33560, _("job " sge_u32 "." sge_u32 " finished on host " SFN))
#define MSG_JOB_FAILEDONHOST_UUSSSS   _MESSAGE(33561, _("job " sge_u32 "." sge_u32 " failed on host " SFN " " SFN " " SFN " because: %-.512s"))
#define MSG_GENERAL                   _MESSAGE(33562, _("general "))
#define MSG_JOB_JEXITNOTRUN_UU        _MESSAGE(33563, _("received JOB_EXIT for job " sge_u32 "." sge_u32 " which ist NOT running"))
#define MSG_LOG_JREMOVED              _MESSAGE(33564, _("job removed "))
#define MSG_LOG_JERRORSET             _MESSAGE(33565, _("job set in error state "))
#define MSG_LOG_JNOSTARTRESCHEDULE    _MESSAGE(33566, _("job never ran -> schedule it again"))
#define MSG_LOG_JRERUNRESCHEDULE      _MESSAGE(33567, _("job rerun/checkpoint specified -> schedule it again"))
#define MSG_LOG_JCKPTRESCHEDULE       _MESSAGE(33568, _("job was checkpointed -> schedule it again"))
#define MSG_LOG_JNORESRESCHEDULE      _MESSAGE(33569, _("job didn't get resources -> schedule it again"))
#define MSG_LOG_QERRORBYJOBHOST_SUS   _MESSAGE(33571, _("queue " SFN " marked QERROR as result of job " sge_u32 "'s failure at host " SFN))

#define MSG_JOB_REPORTRUNOLDRUN_SUUSS   _MESSAGE(33572, _("execd@" SFN " reports running job " sge_u32 "." sge_u32 " in queue " SFQ " from an earlier run, the current run is on host " SFQ " - killing the earlier run"))
#define MSG_JOB_REPORTEXITOLDRUN_SUUSS  _MESSAGE(33573, _("execd@" SFN " reports exiting job " sge_u32 "." sge_u32 " in queue " SFQ " from an earlier run, the current run is on host " SFQ " - ignoring the report"))
#define MSG_JOB_REPORTEXITQ_SUUSSSSS   _MESSAGE(33574, _("execd " SFN " reports exiting job (" sge_u32 "." sge_u32 "/" SFN " in queue " SFQ " that was supposed to be in queue " SFQ " at " SFQ " (state = " SFN ")"))
#define MSG_JOB_REPORTRUNQ_SUUSSU      _MESSAGE(33575, _("execd " SFN " reports running state for job (" sge_u32 "." sge_u32 "/" SFN ") in queue " SFQ " while job is in state " sge_u32 " "))
#define MSG_JOB_REPORTRUNFALSE_SUUSS   _MESSAGE(33576, _("execd@" SFN " reports running job (" sge_u32 "." sge_u32 "/" SFN ") in queue " SFQ " that was not supposed to be there - killing"))
#define MSG_JOB_REPORTEXITJ_UUU        _MESSAGE(33577, _("JEXITING report for job " sge_u32 "." sge_u32 ": which is in status " sge_u32))
#define MSG_JOB_FILESIZEEXCEED_SSUU    _MESSAGE(33578, _("file size resource limit exceeded by task " SFN " at " SFN " of job " sge_u32 "." sge_u32))
#define MSG_JOB_CPULIMEXCEED_SSUU      _MESSAGE(33579, _("cpu time resource limit exceeded by task " SFN " at " SFN " of job " sge_u32 "." sge_u32))
#define MSG_JOB_DIEDTHROUGHSIG_SSUUS   _MESSAGE(33580, _("task " SFN " at " SFN " of job " sge_u32 "." sge_u32 " died through signal " SFN))
#define MSG_JOB_TASKFAILED_SSUUU       _MESSAGE(33581, _("task " SFN " at " SFN " of job " sge_u32 "." sge_u32 " failed " sge_u32))
#define MSG_JOB_TASKFINISHED_SSUU      _MESSAGE(33582, _("task " SFN " at " SFN " of job " sge_u32 "." sge_u32 " finished"))
#define MSG_JOB_JOBTASKFAILED_S        _MESSAGE(33583, _("tightly integrated parallel task " SFN " failed - killing job"))
#define MSG_OBJ_NOTRUNNING             _MESSAGE(33584, _("<not running>"))
#define MSG_EXECD_UNKNOWNJ_SUUSUS      _MESSAGE(33585, _("execd " SFN " reports unknown job (" sge_u32 "." sge_u32 "/" SFN ") with unknown state " sge_u32 " in queue " SFQ))
#define MSG_JOB_NOTALLSLAVEEND_S       _MESSAGE(33586, _("not all slave execds belonging to tightly integrated parallel job " SFN " reported job end"))

#define MSG_STARTUP_BEGINWITHSTARTUP                  _MESSAGE(33590, _("begin with start up"))
#define MSG_STARTUP_SETUPFAILED                       _MESSAGE(33591, _("setup failed"))
#define MSG_QMASTER_UNPACKREPORTFAILED                _MESSAGE(33595, _("unpacking the report list failed"))
#define MSG_SHUTDOWN_SHUTTINGDOWNQMASTERREQUIRESMANAGERPRIVILEGES    _MESSAGE(33596, _("shutting down qmaster requires manager privileges"))
#define MSG_GOTSTATUSREPORTOFUNKNOWNCOMMPROC_S        _MESSAGE(33597, _("got load report of unknown commproc " SFQ))
#define MSG_GOTSTATUSREPORTOFUNKNOWNEXECHOST_S        _MESSAGE(33598, _("got load report of unknown exec host " SFQ))
#define MSG_CONF_CANTNOTIFYEXECHOSTXOFNEWCONF_S       _MESSAGE(33599, _("can't notify exec host " SFQ " of new conf"))
#define MSG_LICENCE_ERRORXUPDATINGLICENSEDATA_I       _MESSAGE(33600, _("error %d updating license data"))
#define MSG_QMASTER_LOCKFILE_ALREADY_EXISTS           _MESSAGE(33602, _("Unable to create lock file. Found existing one."))

#define MSG_NOXKNOWNONHOSTYTOSENDCONFNOTIFICATION_SS  _MESSAGE(33603, _("no " SFN " known on host " SFN " to send conf notification"))

#define MSG_SETUP_SETUPMAYBECALLEDONLYATSTARTUP       _MESSAGE(33615, _("setup may be called only at startup"))
#define MSG_CONFIG_ERRORXMERGINGCONFIGURATIONY_IS     _MESSAGE(33618, _("Error %d merging configuration " SFQ))
#define MSG_CONFIG_NOLOCAL_S                          _MESSAGE(33623, _("local configuration " SFN " not defined - using global configuration"))
#define MSG_CONFIG_NOGLOBAL                           _MESSAGE(33624, _("global configuration not defined"))

#define MSG_CONFIG_CANTFINDARXREFERENCEDINJOBY_UU     _MESSAGE(33647, _("can't find advance reservation " sge_u32 " referenced in job " sge_u32))
#define MSG_CONFIG_CANTFINDQUEUEXREFERENCEDINJOBY_SU  _MESSAGE(33648, _("can't find queue " SFQ " referenced in job " sge_u32))
#define MSG_AR_HAS_NO_PEOBJECT_US                     _MESSAGE(33649, _("advance reservation " sge_u32 " does not have PE " SFQ " in AR_pe_object"))

#define MSG_SYSTEM_SYSTEMHASBEENMODIFIEDXSECONDS_I _MESSAGE(33663, _("system clock has been put back (%d seconds)"))
#define MSG_SYSTEM_RECEIVEDUNKNOWNEVENT_I          _MESSAGE(33664, _("received unknown event: %d"))

#define MSG_SEC_CRED_SSSI                          _MESSAGE(33673, _("denied: request for user " SFQ " does not match credentials for connection <" SFN "," SFN ",%d>"))
#define MSG_JOB_STDINPATHLIST                      _MESSAGE(33676, _("stdin path list"))
#define MSG_QMASTER_AUTODEFDEPARTMENT              _MESSAGE(33677, _("all users are assigned to the \"defaultdepartment\" automatically"))
#define MSG_QMASTER_DEPTFORDEFDEPARTMENT           _MESSAGE(33678, _("the \"defaultdepartment\" has to be of type \"DEPT\""))
#define MSG_QMASTER_ACLNOSHARE                     _MESSAGE(33679, _("not allowed to set \"fshare\" for ACL lists"))
#define MSG_QMASTER_ACLNOTICKET                    _MESSAGE(33680, _("not allowed to set \"oticket\" for ACL lists"))
#define MSG_SUSERCNTISALREADYZERO_S                _MESSAGE(33681, _("Job counter of user " SFQ " is already 0"))

#define MSG_HGRP_NONAMECHANGE                      _MESSAGE(33682, _("unable to change hostgroup name"))

#define MSG_QMODJOB_NOTENROLLED_UU                 _MESSAGE(33684, _("Modify operation can not be applied on job-array task " sge_u32 "." sge_u32 " in pending/hold state"))
#define MSG_QMODJOB_NOTENROLLED_U                  _MESSAGE(33685, _("Modify operation can not be applied on job " sge_u32 " in pending/hold state"))

#define MSG_JOB_MASTERTASKFAILED_S                 _MESSAGE(33686, _("master task of job " SFN " failed - killing job"))

#define MSG_CQUEUE_NAMENOTGUILTY_S                 _MESSAGE(33687, _("cluster queue name " SFQ " is not valid"))
#define MSG_CQUEUE_NONAMECHANGE                    _MESSAGE(33688, _("unable to change cluster queue name"))

/* CS-2677: the four refusals around the host group carrying a queue's host list.
 * The first names the cluster queue rather than the group, because the group it
 * is about is one the administrator never wrote. */
#define MSG_CQUEUE_NAMETOOLONG_U                   _MESSAGE(33689, _("the name of a cluster queue may be at most " sge_u32 " characters long, so that the spool file of the host group carrying its host list stays within the file name limit"))
#define MSG_HGRP_QUEUEGROUP_NOADD_S                _MESSAGE(33692, _(SFQ " is maintained by the qmaster and is created with its cluster queue"))
#define MSG_HGRP_QUEUEGROUP_NODEL_S                _MESSAGE(33693, _(SFQ " is maintained by the qmaster and is removed with its cluster queue"))
#define MSG_HGROUP_CYCLEINDEF_SS                   _MESSAGE(33690, _("Hostgroup " SFQ " in specification of " SFQ " would create a cycle"))
#define MSG_HGROUP_REFINHGOUP_SS                   _MESSAGE(33691, _("denied: following hostgroups still reference " SFQ ": " SFNMAX))

#define MSG_QINSTANCE_NOSSOS_S                     _MESSAGE(33694, _("Subordinate suspension prevents unsuspension due to calendar for queue " SFQ))
#define MSG_QINSTANCE_NOSADM_S                     _MESSAGE(33695, _("Administrator suspension prevents unsuspension due to calendar for queue " SFQ))
#define MSG_QINSTANCE_NOUSSOS_S                    _MESSAGE(33696, _("no need to suspend queue " SFQ " it's already suspended on subordinate"))
#define MSG_QINSTANCE_NOUSADM_S                    _MESSAGE(33697, _("no need to suspend queue " SFQ " it's already suspended by administrator"))
#define MSG_QINSTANCE_STATENOTMOD_S                _MESSAGE(33720, _("Queue instance state of " SFQ " not modified: Spooling framework failed"))
#define MSG_QINSTANCE_STATENOTMODPERM_S            _MESSAGE(33721, _("Queue instance state of " SFQ " not modified: No permission"))
#define MSG_QINSTANCE_HASSTATE_SS                  _MESSAGE(33722, _("Queue instance " SFQ " is already in the specified state: " SFN))
#define MSG_QINSTANCE_FORCEDSTATE_SSSS             _MESSAGE(33723, _(SFN "@" SFN " forced state change of " SFQ " (" SFN ")"))
#define MSG_QINSTANCE_CHANGEDST_SSSS               _MESSAGE(33724, _(SFN "@" SFN " changed state of " SFQ " (" SFN ")"))
#define MSG_QINSTANCE_QIALREADYHERE_S              _MESSAGE(33725, _("Should create queue instance " SFQ " which is already here"))
#define MSG_QINSTANCE_NQIFOUND_SS                  _MESSAGE(33726, _("queue instance " SFQ " not found in " SFQ))
#define MSG_QINSTANCE_SLOTSRESERVED_USS            _MESSAGE(33727, _("denied: " sge_u32 " slots are already reserved in " SFN "@" SFN " by an advance reservation"))

#define MSG_ATTR_HASAMBVAL_SSS                     _MESSAGE(33728, _("warning: " SFQ " has ambiguous value (" SFQ ", " SFQ ")"))
#define MSG_CQUEUE_REFINHGOUP_SS                   _MESSAGE(33729, _("denied: following cluster queues still reference " SFQ ": " SFNMAX))
#define MSG_LOG_DELETED                            _MESSAGE(33800, _("job deleted"))
#define MSG_LOG_SENT2EXECD                         _MESSAGE(33801, _("sent to execd"))
#define MSG_LOG_DELIVERED                          _MESSAGE(33802, _("job received by execd"))
#define MSG_LOG_EXITED                             _MESSAGE(33803, _("job exited"))
#define MSG_LOG_WAIT4SGEDEL                        _MESSAGE(33804, _("job waits for schedds deletion"))
#define MSG_LOG_DELSGE                             _MESSAGE(33805, _("job deleted by schedd"))
#define MSG_LOG_DELIMMEDIATE                       _MESSAGE(33806, _("immediate job deleted by schedd"))
#define MSG_LOG_DELFORCED                          _MESSAGE(33807, _("job deleted by forced deletion request"))
#define MSG_QMASTER_UNEXPECTED_SIGNAL_I            _MESSAGE(33810, _("received unexpected signal %d"))
#define MSG_JOB_DEADLINETIME                       _MESSAGE(33811, _("deadline time"))
#define MSG_COM_NOSCHEDMONPERMS                    _MESSAGE(33815, _("starting scheduler monitoring requires manager privileges"))
#define MSG_COM_NOSCHEDDREGMASTER                  _MESSAGE(33816, _("no scheduler registered at qmaster"))
#define MSG_COM_SCHEDMON_SS                        _MESSAGE(33817, _(SFN "@" SFN " triggers scheduler monitoring"))
#define MSG_QINSTANCE_STILLJOBS                    _MESSAGE(33818, _("There are still running jobs in the queue. Deletion denied."))
#define MSG_CQUEUE_DEL_ISREFASSUBORDINATE_SS       _MESSAGE(33819, _("Cluster queue " SFQ " is referenced in cluster queue " SFQ " as a subordinate. Deletion denied"))

#define MSG_PERSISTENCE_WRITE_FAILED_S             _MESSAGE(33820, _("error writing object " SFQ " to spooling database"))
#define MSG_PERSISTENCE_DELETE_FAILED_S            _MESSAGE(33821, _("error deleting object " SFQ " from spooling database"))
#define MSG_PERSISTENCE_OPENTRANSACTION_FAILED     _MESSAGE(33822, _("error starting a transaction in the spooling database"))
#define MSG_PERSISTENCE_CLOSINGTRANSACTION_FAILED  _MESSAGE(33823, _("error closing a transaction in the spooling database"))

#define MSG_JOBLOG_ACTION_UNKNOWN                  _MESSAGE(33850, _("unknown"))
#define MSG_JOBLOG_ACTION_PENDING                  _MESSAGE(33851, _("pending"))
#define MSG_JOBLOG_ACTION_SENT                     _MESSAGE(33852, _("sent"))
#define MSG_JOBLOG_ACTION_RESENT                   _MESSAGE(33853, _("resent"))
#define MSG_JOBLOG_ACTION_DELIVERED                _MESSAGE(33854, _("delivered"))
#define MSG_JOBLOG_ACTION_RUNNING                  _MESSAGE(33855, _("running"))
#define MSG_JOBLOG_ACTION_SUSPENDED                _MESSAGE(33856, _("suspended"))
#define MSG_JOBLOG_ACTION_UNSUSPENDED              _MESSAGE(33857, _("unsuspended"))
#define MSG_JOBLOG_ACTION_HELD                     _MESSAGE(33858, _("held"))
#define MSG_JOBLOG_ACTION_RELEASED                 _MESSAGE(33859, _("released"))
#define MSG_JOBLOG_ACTION_RESTART                  _MESSAGE(33860, _("restart"))
#define MSG_JOBLOG_ACTION_MIGRATE                  _MESSAGE(33861, _("migrate"))
#define MSG_JOBLOG_ACTION_DELETED                  _MESSAGE(33862, _("deleted"))
#define MSG_JOBLOG_ACTION_FINISHED                 _MESSAGE(33863, _("finished"))
#define MSG_JOBLOG_ACTION_ERROR                    _MESSAGE(33864, _("error"))

#define MSG_REPORTING_INTERMEDIATE_SS              _MESSAGE(33865, _("write intermediate accounting record for job " SFQ " at " SFN ""))

#define MSG_THREAD_XTERMINATED_S                   _MESSAGE(33870, _(SFN " thread terminated"))
#define MSG_THREADPOOL_XTERMINATED_S               _MESSAGE(33871, _(SFN " thread pool terminated"))
#define MSG_THREAD_XNOTRUNNING_S                   _MESSAGE(33872, _(SFN " thread is not running"))
#define MSG_THREAD_XHASSTARTED_S                   _MESSAGE(33873, _(SFN " has been started"))
#define MSG_THREAD_XSTARTDISABLED_S                _MESSAGE(33874, _("start of " SFN " thread is disabled in bootstrap file"))
#define MSG_THREAD_XISRUNNING_S                    _MESSAGE(33875, _(SFN " thread is already running"))

#define MSG_JOB_CHANGEJOBSHARE                     _MESSAGE(33900, _("change job share"))
#define MSG_JOB_PRIOSET_SSUI                       _MESSAGE(33901, _(SFN "@" SFN " sets scheduling priority of job " sge_u32 " to %d"))
#define MSG_JOB_PERANGE_ONLY_FOR_PARALLEL          _MESSAGE(33902, _("rejected: change request for PE range supported only for parallel jobs"))
#define MSG_QMASTER_MAX_FILE_DESCRIPTORS_LIMIT_L   _MESSAGE(33903, _("qmaster will use max. %ld file descriptors for communication"))

#define MSG_QMASTER_MAX_EVC_LIMIT_I                _MESSAGE(33905, _("qmaster will accept max. %d dynamic event clients"))
#define MSG_QMASTER_COMMUNICATION_ERRORS           _MESSAGE(33906, _("abort qmaster startup due to communication errors"))

#define MSG_QMASTER_RECEIVED_OLD_LOAD_REPORT_UUS   _MESSAGE(33911, _("received old load report (" sge_u32 "< " sge_u32 ") from exec host " SFQ))
#define MSG_QMASTER_RECEIVED_EMPTY_LOAD_REPORT_S   _MESSAGE(33912, _("received empty load from exec host " SFQ))
#define MSG_QMASTER_FD_SETSIZE_LARGER_THAN_LIMIT_U _MESSAGE(33913, _("FD_SETSIZE is limited to " sge_u32 " file descriptors on this system."))
#define MSG_QMASTER_FD_SETSIZE_COMPILE_MESSAGE1_U  _MESSAGE(33914, _("If you want to support more than " sge_u32 " qmaster clients you have to"))
#define MSG_QMASTER_FD_SETSIZE_COMPILE_MESSAGE2    _MESSAGE(33915, _("recompile the source code with a higher FD_SETSIZE setting."))
#define MSG_QMASTER_FD_SOFT_LIMIT_SETTINGS_U       _MESSAGE(33917, _("qmaster soft descriptor limit is set to " sge_u32))
#define MSG_QMASTER_FD_HARD_LIMIT_SETTINGS_U       _MESSAGE(33918, _("qmaster hard descriptor limit is set to " sge_u32))
#define MSG_QMASTER_INVALIDJOBSUBMISSION_SSS       _MESSAGE(33920, _("invalid job object in job submission from user " SFQ ", commproc " SFQ " on host " SFQ))
#define MSG_QMASTER_INVALIDEVENTCLIENT_SSS         _MESSAGE(33921, _("invalid event client request from user " SFQ ", commproc " SFQ " on host " SFQ))

#define MSG_AR_QUEUEDISABLEDINTIMEFRAME            _MESSAGE(33923, _("queue " SFQ " is calendar disabled in selected time frame"))
#define MSG_AR_QUEUEDNOPERMISSIONS                 _MESSAGE(33924, _("queue " SFQ " has no permissions for selected users"))

#define MSG_QMASTER_THREADCOUNT_IS                 _MESSAGE(33930, _("%d " SFN " threads are enabled"))
#define MSG_AR_GRANTED_U                           _MESSAGE(33931, _("Your advance reservation " sge_u32 " has been granted"))
#define MSG_AR_MAXARSPERCLUSTER_U                  _MESSAGE(33932, _("rejected: only " sge_u32 " advance reservations are allowed per cluster"))
#define MSG_JOB_JOBARSET_SSUU                      _MESSAGE(33934, _(SFN "@" SFN " sets job advance reservation of job " sge_u32 " to " sge_u32))
#define MSG_JOB_CHANGEJOBAR                        _MESSAGE(33935, _("changed job advance reservation"))
#define MSG_JOB_NOAREXISTS_U                       _MESSAGE(33936, _("the advance reservation " sge_u32 " does not exist"))
#define MSG_JOB_HRTLIMITTOOLONG_U                  _MESSAGE(33938, _("the job duration is longer than duration of the advance reservation id " sge_u32))
#define MSG_JOB_HRTLIMITOVEREND_U                  _MESSAGE(33939, _("the job duration exceeds the end time of the advance reservation id " sge_u32))
#define MSG_AR_RESERVEDQUEUEHASERROR_SS            _MESSAGE(33940, _("reserved queue " SFN " is " SFN))
#define MSG_OBJECT_VALUEMISSING                    _MESSAGE(33941, _("Value missing"))
#define MSG_OBJECT_ALREADYEXIN_SSS                 _MESSAGE(33942, _("No modification because " SFQ " already exists in " SFQ " of " SFQ))
#define MSG_QUEUE_MODCMPLXDENYDUETOAR_SS           _MESSAGE(33943, _("denied: changing " SFQ " in " SFN " would break advance reservation"))
#define MSG_QUEUE_MODNOCMPLXDENYDUETOAR_SS         _MESSAGE(33944, _("denied: changing " SFQ " in " SFN " would break advance reservations"))
#define MSG_JOB_ARNOLONGERAVAILABE_U               _MESSAGE(33945, _("the advance reservation " sge_u32 " is no longer available"))
#define MSG_TRIGGER_NOTSUPPORTED_S                 _MESSAGE(33946, _("thread with name " SFQ " is not supported"))
#define MSG_GDI_KEYSTR_QUESTIONMARK                _MESSAGE(33947, _("Questionmark"))
#define MSG_GDI_KEYSTR_COMMA                       _MESSAGE(33948, _("Comma"))
#define MSG_GDI_KEYSTR_LENGTH_U                    _MESSAGE(33949, _("string is longer than " sge_u32 ", this is not allowed for objectnames"))
#define MSG_TRIGGER_STATENOTSUPPORTED_DS           _MESSAGE(33950, _("state transition %d not supported for thread " SFQ))
#define MSG_GOTUSAGEREPORTFORUNKNOWNPETASK_S       _MESSAGE(33951, _("got usage report for unknown pe_task " SFQ))
#define MSG_JOB_DISCONTTASKTRANS_SUU               _MESSAGE(33952, _("Discontinued delete transaction of user " SFQ " in job " sge_u32 " at task " sge_u32))
#define MSG_JOB_ALREADYDELETED_U                   _MESSAGE(33953, _("job " sge_u32 " is already in deletion"))
#define MSG_JOB_TERMJOBDUETOLIMIT_UU               _MESSAGE(33954, _("terminating job " sge_u32 "." sge_u32 " because runtime limit is reached"))
#define MSG_JOB_ADDJOBTRIGGER_UUUU                 _MESSAGE(33955, _("added trigger to terminate job " sge_u32 "." sge_u32 " when runtime limit is reached (" sge_u32 " + " sge_u32 ")"))
#define MSG_JOB_DELJOBTRIGGER_UU                   _MESSAGE(33956, _("removing trigger to terminate job " sge_u32 "." sge_u32))
#define MSG_JOB_CHGFORCED_UU                       _MESSAGE(33957, _("changed non-forced request to forced request for job " sge_u32 "." sge_u32 "because host can't be contacted"))
#define MSG_JOB_BINDING                            _MESSAGE(33958, _("binding"))
#define MSG_PARSE_LOOP_IN_SSOS_TREE_SS             _MESSAGE(33959, _("denied: adding " SFQ " to the subordinate_list of " SFQ " would create a loop in the slotwise preemption configuration!"))
#define MSG_JOB_RESOURCESNOLONGERAVAILABLE_UU      _MESSAGE(33960, _("resources no longer available for start of job " sge_u32 "." sge_u32))

#define MSG_JOB_NODEPTFOUND                        _MESSAGE(33961, _("No department found for the job"))
#define MSG_JOB_DEPTNOEXIST_S                      _MESSAGE(33962, _("Department " SFQ " does not exist"))
#define MSG_JOB_USERNOTPARTDEPT_SS                 _MESSAGE(33963, _("User " SFQ " is not part of department " SFQ))

#define MSG_REQLIMIT_EXCEEDED_S                    _MESSAGE(33964, _("request limit \"%s\" exceeded"))
#define MSG_REQLIMIT_SRCPATTERNNOMATCH_S           _MESSAGE(33965, _("source filter " SFQ " of request limit will never match"))
#define MSG_REQLIMIT_SRCFILTERINVALID_S            _MESSAGE(33966, _("source filter " SFQ " of request limit is invalid"))
#define MSG_REQLIMIT_TYPEPATTERNNOMATCH_S          _MESSAGE(33967, _("type filter " SFQ " of request limit will never match"))
#define MSG_REQLIMIT_TYPEFILTERINVALID_S           _MESSAGE(33968, _("type filter " SFQ " of request limit is invalid"))
#define MSG_REQLIMIT_OBJPATTERNNOMATCH_S           _MESSAGE(33969, _("object filter " SFQ " of request limit will never match"))
#define MSG_REQLIMIT_OBJFILTERINVALID_S            _MESSAGE(33970, _("object filter " SFQ " of request limit is invalid"))
#define MSG_REQLIMIT_EMPTYUSRINVALID               _MESSAGE(33971, _("empty user filter of request limit is invalid"))
#define MSG_REQLIMIT_HGRPFILTERNOEXIST_S           _MESSAGE(33972, _("host filter " SFQ " of request limit does not match a hgroup"))
#define MSG_REQLIMIT_HOSTFILTERNOEXIST_S           _MESSAGE(33973, _("host filter " SFQ " of request is not resolvable"))
#define MSG_REQLIMIT_FORMATINVALID                 _MESSAGE(33974, _("format of request limit filter is invalid"))
#define MSG_REQLIMIT_INVALIDCHAR_S                 _MESSAGE(33975, _("request limit contains invalid character" SFQ))
#define MSG_REQLIMIT_INVALIDVALUE_S                _MESSAGE(33976, _("value " SFQ " for request limits are not allowed"))
#define MSG_REQLIMIT_ADDVALUENOT_ALLOWED_S         _MESSAGE(33977, _("additional character " SFQ " after value in request limit is not allowed"))
#define MSG_REQLIMIT_NOTSUPPORTED                  _MESSAGE(33978, _("gdi_request_limits are not supported in Open Cluster Scheduler."))
#define MSG_SGETEXT_BINDING_NOT_AVAILABLE          _MESSAGE(33979, _("-bsort, -bstart and -bstop options are not available in OCS. Request a demo license of GCS to use these options."))
#define MSG_JOB_ALREADYFINISHED_NOMOD_U            _MESSAGE(33980, _("job " sge_u32 " is already finished; modification requests are not applied"))
#define MSG_JOB_CANNOTBOOKRESOURCE_SSUU            _MESSAGE(33981, _("cannot book resource " SFQ " on host " SFQ " for job " sge_u32 "." sge_u32 ", the task is not started"))

// ocs_Matcher.cc -- hostname patterns in host groups (CS-2680).
// Ids 33730-33759 are reserved for this feature; the work packages take them in
// order. A matcher is a host group member that describes a set of hosts instead
// of naming one, so its messages are about the payload behind the prefix.
//
// The three levels are fixed and each has an effect on the return value of the
// client: a note and a warning carry STATUS_OK and leave it alone, only a
// rejection carries an error status. See the display rules of the specification.
#define MSG_MATCHER_NOTSUPPORTED                   _MESSAGE(33730, _("hostname patterns in host groups are not supported in Open Cluster Scheduler."))
#define MSG_MATCHER_EMPTY_PAYLOAD_S                _MESSAGE(33731, _(SFQ " has an empty pattern; a matcher has to describe something."))
#define MSG_MATCHER_RESERVED_PREFIX_SS             _MESSAGE(33732, _("address matchers (" SFQ ") are not yet supported in this version: " SFQ))
#define MSG_MATCHER_TRUNCATED_SSS                  _MESSAGE(33733, _("NOTE: " SFQ " was truncated to " SFQ " (" SFN " is set)."))
#define MSG_MATCHER_DOMAIN_APPENDED_SSS            _MESSAGE(33734, _("NOTE: " SFQ " was extended to " SFQ " (" SFN " is set)."))
#define MSG_MATCHER_INCOMPLETE_S                   _MESSAGE(33735, _(SFQ " becomes a syntactically incomplete pattern when it is truncated."))
#define MSG_MATCHER_CATCHALL_WRITTEN_SS            _MESSAGE(33736, _("WARNING: " SFQ " admits every host. " SFN " thereby confers a standing grant on every host that can reach the qmaster."))
#define MSG_MATCHER_CATCHALL_ARISEN_SSS            _MESSAGE(33737, _(SFQ " is truncated to " SFQ " when " SFN " is set and then admits every host. Write the catch-all itself if that is what you want."))
#define MSG_MATCHER_IN_ADMIN_HOSTS_SSS             _MESSAGE(33738, _("WARNING: " SFN " now contains a matcher. Every host whose name matches " SFQ " is thereby admitted as an administrative host without any further administrative act: " SFN))
#define MSG_MATCHER_IN_SUBMIT_HOSTS_SSS            _MESSAGE(33742, _("WARNING: " SFN " now contains a matcher. Every host whose name matches " SFQ " is thereby allowed to submit jobs without any further administrative act: " SFN))
#define MSG_MATCHER_VIA_ADMIN_HOSTS_SSSS           _MESSAGE(33743, _("WARNING: " SFN " now contains the matcher " SFN " and is reached by " SFN "; every host whose name matches " SFQ " thereby becomes an administrative host without any further administrative act."))
#define MSG_MATCHER_VIA_SUBMIT_HOSTS_SSSS          _MESSAGE(33744, _("WARNING: " SFN " now contains the matcher " SFN " and is reached by " SFN "; every host whose name matches " SFQ " is thereby allowed to submit jobs without any further administrative act."))
#define MSG_MATCHER_IN_QUEUE_GROUP_SSS             _MESSAGE(33739, _("WARNING: " SFN " now contains the matcher " SFQ " and is referenced by cluster queue(s) " SFNMAX "; hosts it captures receive queue instances."))
#define MSG_MATCHER_INEFFECTIVE_SSS                _MESSAGE(33740, _("WARNING: " SFN ": the matcher " SFQ " matches no host while " SFN " is set."))
#define MSG_MATCHER_WHITESPACE_S                   _MESSAGE(33741, _(SFQ " contains white space. A host name cannot, so neither can a pattern for one - check for an unclosed bracket expression swallowing the next entry."))

// ocs_security_qmaster.cc
#define MSG_NO_COMMLIB_HANDLE_FOUND                _MESSAGE(33985, _("no commlib handle found for security operations"))
#define MSG_NO_SSL_CONTEXT_FOUND                   _MESSAGE(33986, _("no SSL context found for security operations"))
#define MSG_NEXT_CERTIFICATE_RENEWAL_AT_S          _MESSAGE(33987, _("next certificate renewal is scheduled at " SFN))

// sge_role_qmaster.cc
#define MSG_ROLE_SELF_REFERENCE_S              _MESSAGE(33988, _("denied: role " SFQ " cannot reference itself in parent_role_list"))
#define MSG_ROLE_PARENT_DOESNOTEXIST_SS        _MESSAGE(33989, _("denied: role " SFQ " referenced in parent_role_list of role " SFQ " does not exist"))
#define MSG_ROLE_STILL_REFERENCED_INPARENT_SS  _MESSAGE(33990, _("denied: role " SFQ " cannot be deleted: still referenced in parent_role_list of role " SFQ))
#define MSG_USERSET_RESERVED_NODELETE_S        _MESSAGE(33992, _("denied: the reserved userset " SFQ " backs the manager/operator list and cannot be deleted; remove its members instead"))
#define MSG_USERSET_RESERVED_MUSTBEACL_S       _MESSAGE(33993, _("denied: the reserved userset " SFQ " backs the manager/operator list, its type must contain ACL"))
#define MSG_ROLE_PARENT_CYCLE_SS               _MESSAGE(33991, _("denied: adding role " SFQ " as parent of role " SFQ " would create a cycle in the role hierarchy"))
// Reserved host groups (CS-2438) -- the counterpart to the reserved-userset
// messages above. @admin_hosts/@submit_hosts back what used to be the admin and
// submit host lists; @exec_hosts is derived from the execution host list.
#define MSG_HGRP_RESERVED_NODELETE_S           _MESSAGE(33994, _("denied: the reserved host group " SFQ " backs the admin/submit host list and cannot be deleted; remove its members instead"))
#define MSG_HGRP_RESERVED_READONLY_S           _MESSAGE(33995, _("denied: the host group " SFQ " is maintained by the system from the execution host list and cannot be modified"))
#define MSG_HGRP_RESERVED_NOQMASTER_SS         _MESSAGE(33996, _("denied: host " SFQ " runs the qmaster and cannot be removed from the reserved host group " SFQ))
#define MSG_HGRP_RESERVED_NOSEED_S             _MESSAGE(33997, _("can't write reserved host group " SFQ " to the spool area"))
#define MSG_HGRP_RESERVED_NESTED_SSS           _MESSAGE(33998, _("denied: host " SFQ " is not a direct member of " SFQ " but is contained in " SFN "; use \"qconf -mhgrp\" to change the nesting"))
#define MSG_HGRP_RESERVED_NOSYNC_S             _MESSAGE(33999, _("could not update the reserved host group " SFQ " from the execution host list; it is left unchanged"))

#define MSG_AR_CANNOTNAMERSMAPIDS_SSU              _MESSAGE(34001, _("cannot name the instances of resource map " SFQ " on host " SFQ " which an advance reservation was granted (" sge_u32 ")"))

// calendar timer diagnostics
#define MSG_CALENDAR_NEXTSTATECHANGE_SUS           _MESSAGE(34002, _("calendar " SFQ ": state " sge_u32 ", next state change scheduled for " SFN))
#define MSG_CALENDAR_NOSTATECHANGE_SU              _MESSAGE(34003, _("calendar " SFQ ": state " sge_u32 ", no further state change scheduled"))
#define MSG_CALENDAR_TIMEREVENT_SSS                _MESSAGE(34004, _("calendar " SFQ ": timer event due at " SFN " delivered at " SFN))
#define MSG_CALENDAR_QINSTANCESTATE_SU             _MESSAGE(34005, _("calendar changes the state of queue " SFQ " to calendar order " sge_u32))
#define MSG_TE_CANNOTADDEVENT_US                   _MESSAGE(34006, _("cannot add timed event of type " sge_u32 " for " SFQ " to the timed event list"))

// qmaster_params AUTO_ADD_HOSTS
#define MSG_AUTOADDHOSTS_HOST_S                    _MESSAGE(34007, _("exec host " SFQ " added itself to the cluster, it matches a rule of the qmaster_params AUTO_ADD_HOSTS"))
#define MSG_AUTOADDHOSTS_HGROUP_SS                 _MESSAGE(34008, _("exec host " SFQ " was added to host group " SFQ))
#define MSG_AUTOADDHOSTS_HGROUPFAILED_SS           _MESSAGE(34009, _("exec host " SFQ " could not be added to host group " SFQ))

// qmaster_params AUTO_REMOVE_HOSTS_AFTER
#define MSG_AUTOREMOVEHOSTS_TIME_SS                _MESSAGE(34010, _("AUTO_REMOVE_HOSTS_AFTER: " SFQ " is not a time: " SFN))
#define MSG_AUTOREMOVEHOSTS_REMOVED_SU             _MESSAGE(34011, _("exec host " SFQ " was removed from the cluster, it added itself and has been unknown for " sge_u32 " seconds"))
#define MSG_AUTOREMOVEHOSTS_BUSY_S                 _MESSAGE(34012, _("exec host " SFQ " added itself and is unknown, but it still has jobs running and is kept"))
#define MSG_AUTOREMOVEHOSTS_FAILED_S               _MESSAGE(34013, _("exec host " SFQ " could not be removed from the cluster, it is no longer treated as a host which added itself"))
#define MSG_QMASTER_READERTHREADS_AUTO_II          _MESSAGE(34014, _("reader_threads auto: %d CPUs available, starting %d reader threads"))
#define MSG_CONF_PATHMUSTSTARTWITHSLASHORSGEROOT_S _MESSAGE(34015, _("denied: the path given for " SFQ " must start with a \"/\" or with \"$sge_root\""))
#define MSG_AR_PRJUNKNOWN_S                        _MESSAGE(34016, _("advance reservation rejected: the requested project " SFQ " does not exist"))
#define MSG_AR_NOACCESS2PRJ4USER_SS                _MESSAGE(34017, _("advance reservation rejected: no access to project " SFQ " for user " SFQ))
#define MSG_AR_PRJNOTALLOWED_S                     _MESSAGE(34018, _("advance reservation rejected: project " SFQ " is not allowed by the projects and xprojects of the global configuration"))

// spool check at start, duplicate keys in unique attributes (N-H-18)
#define MSG_QMASTER_REPAIREDREPEATEDKEYS_SS        _MESSAGE(34019, _(SFN " was spooled by an earlier version with repeated keys, kept once now: " SFNMAX))
#define MSG_QMASTER_DUPLICATEOBJECT_SSSSS          _MESSAGE(34020, _(SFN " with " SFN " " SFQ " is spooled twice, as " SFQ " and " SFQ))
#define MSG_QMASTER_UNIQUEKEYSFAILED_S             _MESSAGE(34021, _("the spool holds duplicate keys in unique attributes; remove one object of each duplicate, or the repeated entry, and start the qmaster again: " SFNMAX))
#define MSG_QMASTER_REQUESTSTRUCTURE_SSSS          _MESSAGE(34022, _("refused request of " SFN "@" SFN ": the data of " SFN " " SFN " are not of the expected type"))

// CS-3149: a job that refers to a category which does not exist
#define MSG_CATEGORY_JOBWITHOUTCATEGORY_UU         _MESSAGE(34023, _("job " sge_u32 " refers to category " sge_u32 " which does not exist, it is not detached from it"))

// CS-999: the number of objects read from the spool at qmaster startup
#define MSG_QMASTER_UNSPOOLED_OBJECTS_FS           _MESSAGE(34024, _("unspooled objects in %.3f s: " SFNMAX))

// CS-2568: jsv_url and jsv_allowed_mod are keys of jsv_params now
#define MSG_CONF_JSV_ATTR_MOVED_SS  _MESSAGE(34025, _("attribute " SFQ " was removed - set " SFQ " in \"jsv_params\" instead"))
#define MSG_CONF_JSV_PARAMS_ENTRY_S _MESSAGE(34026, _("invalid entry " SFQ " in \"jsv_params\" - known are url=, allowed_mod=, timeout= and threshold=, each with a value"))
#define MSG_CONF_JSV_PARAMS_URL_S   _MESSAGE(34027, _("invalid entry " SFQ " in \"jsv_params\" after the url - the url must not contain a blank or a comma"))

// CS-3326: set_token_cmd, pag_cmd and token_extend_time were removed together with the AFS support
#define MSG_CONF_AFS_ATTR_REMOVED_S   _MESSAGE(34032, _("attribute " SFQ " was removed together with the AFS support"))
#define MSG_CONF_AFS_ATTR_IGNORED_SSS _MESSAGE(34033, _("configuration " SFQ ": attribute " SFQ " with value " SFQ " is ignored, the AFS support was removed"))

// CS-3388: job scripts written before the global lock is taken
#define MSG_JOB_PREWRITESCRIPTFAILED_U        _MESSAGE(34034, _("the script of job " sge_u32 " could not be written before the global lock was taken, it is written under the lock"))
#define MSG_JOB_PREWRITTENNUMBERINUSE_U       _MESSAGE(34035, _("job number " sge_u32 " of a script written before the global lock was taken is held by a job, the script was replaced and is not removed"))
#define MSG_JOB_PREWRITTENSCRIPTNOTREMOVED_U  _MESSAGE(34036, _("the script of job " sge_u32 " which was not added could not be removed"))
#define MSG_QMASTER_ORPHANSCRIPTS_U           _MESSAGE(34037, _("removed " sge_u32 " job script(s) which belong to no job"))
#define MSG_QMASTER_ORPHANSCRIPTNOTREMOVED_U  _MESSAGE(34038, _("the script of job " sge_u32 " belongs to no job and could not be removed"))
#define MSG_JOB_PREWRITEEXCEPTION_S           _MESSAGE(34039, _("writing or removing job scripts outside the global lock stopped: " SFNMAX))
#define MSG_AR_IDOUTOFRANGE_S                 _MESSAGE(34040, _("denied: " SFQ " is beyond the range of an advance reservation id"))

// CS-3522: qmaster refuses clients until it has read its spooled data and started its threads
#define MSG_QMASTER_STARTING_UP_REFUSED        _MESSAGE(34041, _("sge_qmaster is still starting up and reading its spooled data, try again later"))
// CS-3623: the startup progress, as ocs_startup_progress_text() writes it, e.g. "phase 8/17 (...) 123456"
#define MSG_QMASTER_STARTING_UP_STATUS_S       _MESSAGE(34042, _("STARTING: " SFN))

// CS-3606: one line per run of the qmaster_params AUTO_REMOVE_HOSTS_AFTER check, only while it is switched on
#define MSG_AUTOREMOVEHOSTS_RUN_UU             _MESSAGE(34043, _("AUTO_REMOVE_HOSTS_AFTER: checked " sge_u32 " exec host(s) which added themselves, removed " sge_u32))

// CS-3584: an unknown month name in a year calendar
#define MSG_PARSE_XISNOTAMONTH_S               _MESSAGE(34044, _(SFQ " is not a month"))

// CS-3623: staged startup, the spool is written only after qmaster has verified that it may start
#define MSG_QMASTER_STARTUP_NOACTQMASTER_S     _MESSAGE(34045, _("cannot read the act_qmaster file before the startup commit: " SFNMAX))
#define MSG_QMASTER_STARTUP_TAKENOVER_SS       _MESSAGE(34046, _("act_qmaster names " SFQ " instead of " SFQ ": another qmaster took over while this one was starting up, exiting without writing to the spool"))
#define MSG_QMASTER_STARTUP_COMMITFAILED       _MESSAGE(34047, _("cannot write the objects repaired at startup to the spool"))
#define MSG_QMASTER_STARTUP_COMMITTED_U        _MESSAGE(34048, _("objects repaired at startup: " sge_u32))
#define MSG_QMASTER_STARTUP_PHASES_LS          _MESSAGE(34049, _("startup progress " sge_u64 " units, phases in s: " SFNMAX))
// CS-3623: the stalled qmaster went on while this one took over, it may have verified its own name already
#define MSG_QMASTER_TAKEOVER_LOST_S            _MESSAGE(34050, _("the qmaster on " SFQ " went on with its startup or cannot be asked while this one took over, act_qmaster names it again, exiting"))
// CS-3623: started to take over, but act_qmaster does not name the qmaster that prepare_enroll() checked
#define MSG_QMASTER_TAKEOVER_NOACTQMASTER_S    _MESSAGE(34051, _("act_qmaster cannot be read or does not name the qmaster on " SFQ " that sge_shadowd found stalled any more: not taking over, exiting"))
// CS-3718: an entry of a queue's complex entry list without a value is only good for naming an entry to remove
#define MSG_CQUEUE_CEVALUEMISSING_SS           _MESSAGE(34052, _("denied: " SFQ " in " SFQ " has no value, write it as name=value"))
// CS-3710: a request carries the qmaster's own Munge sender identity - a reflected answer credential
#define MSG_QMASTER_REFLECTEDCREDENTIAL_SS     _MESSAGE(34053, _("rejecting a request from host " SFQ " component " SFQ " that carries the qmaster's own credential (a reflected answer or event credential)"))
// CS-3785: follows the messages naming the advance reservations
#define MSG_USERSET_ACLUSEDBYAR_S              _MESSAGE(34054, _("denied: the type of userset " SFQ " must contain ACL while an advance reservation uses it"))
// CS-3789: the reason of the error state in qrstat -explain
#define MSG_AR_REQUESTEDCOMPLEXMISSING_S       _MESSAGE(34055, _("requested complex " SFQ " does not exist"))

// clang-format on
