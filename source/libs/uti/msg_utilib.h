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
 *   Portions of this code are Copyright 2011 Univa Inc.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Localisable message catalogue of the uti library
 */

#include "uti/sge_string.h"

// clang-format off

#define MSG_TOKEN_NOSTART_S         _MESSAGE(49000, _("can't start set_token_command " SFQ))
#define MSG_TOKEN_NOWRITEAFS_S      _MESSAGE(49001, _("can't write AFS token to set_token_command " SFQ))
#define MSG_TOKEN_NOSETAFS_SI       _MESSAGE(49002, _("failed to set AFS token - set_token_command " SFQ " returned with exit status %d"))
#define MSG_COMMAND_NOPATHFORTOKEN  _MESSAGE(49003, _("can't get path for command to get AFS token"))
#define MSG_COMMAND_NOFILESTATUS_S  _MESSAGE(49004, _("can't determine file status of command " PFQMAX))
#define MSG_COMMAND_NOTEXECUTABLE_S _MESSAGE(49005, _("command " SFQ " is not executable"))
#define MSG_SGEROOTNOTSET           _MESSAGE(49006, _("Please set the environment variable SGE_ROOT."))

#define MSG_INFO_NUMBOFPROCESSORS_I          _MESSAGE(49013, _("Number of Processors '%d'"))

#define MSG_FILE_NOCDTODIRECTORY_S           _MESSAGE(49016, _("can't change to directory " PFQMAX))
#define MSG_PROC_FIRSTFORKFAILED_S           _MESSAGE(49017, _("1st fork() failed while daemonizing: " SFN))
#define MSG_PROC_SECONDFORKFAILED_S          _MESSAGE(49018, _("2nd fork() failed while daemonizing: " SFN))
#define MSG_POINTER_NULLPARAMETER            _MESSAGE(49019, _("nullptr parameter"))
#define MSG_FILE_OPENDIRFAILED_SS            _MESSAGE(49020, _("opendir(" PFNMAX ") failed: " SFN))
#define MSG_FILE_STATFAILED_SS               _MESSAGE(49021, _("stat(" SFN ") failed: " SFN))
#define MSG_FILE_RECURSIVERMDIRFAILED        _MESSAGE(49022, _("==================== recursive_rmdir() failed"))
#define MSG_FILE_UNLINKFAILED_SS             _MESSAGE(49023, _("unlink(" PFNMAX ") failed: " SFN))
#define MSG_FILE_RMDIRFAILED_SS              _MESSAGE(49024, _("rmdir(" PFNMAX ") failed: " SFN))

#define MSG_LOG_CRITICALERROR                _MESSAGE(49033, _("critical error: "))
#define MSG_LOG_ERROR                        _MESSAGE(49034, _("error: "))
#define MSG_LOG_CALLEDLOGGINGSTRING_S        _MESSAGE(49035, _("logging called with " SFN " logging string"))
#define MSG_LOG_ZEROLENGTH                   _MESSAGE(49036, _("zero length"))
#define MSG_POINTER_NULL                     _MESSAGE(49037, _("nullptr"))

// 49038 (MSG_SYSTEM_EXECBINSHFAILED) was written by the sge_peopen() child, replaced by 49130 (CS-3286)
#define MSG_SYSTEM_NOROOTRIGHTSTOSWITCHUSER     _MESSAGE(49039, _("you have to be root to become another user" ))
#define MSG_SYSTEM_NOUSERFOUND_SS               _MESSAGE(49040, _("can't get user " SFN ": " SFN))
#define MSG_SYSTEM_INITGROUPSFORUSERFAILED_ISS  _MESSAGE(49041, _("res = %d, can't initialize groups for user " SFN ": " SFN ""))
#define MSG_SYSTEM_SWITCHTOUSERFAILED_SS        _MESSAGE(49042, _("can't change to user " SFN ": " SFN))
#define MSG_SYSTEM_FAILOPENPIPES_SS             _MESSAGE(49043, _("failed opening pipes for " SFN ": " SFN))

#define MSG_PROC_UNKNOWNSIGNAL                  _MESSAGE(49046, _("unknown signal"))
#define MSG_PROC_SIGACTIONFAILED_IS             _MESSAGE(49047, _("sigaction for signal %d failed: " SFN ""))
#define MSG_FILE_FOPENFAILED_SS                 _MESSAGE(49048, _("fopen(" SFQ ") failed: " SFN))
#define MSG_FILE_FREADFAILED_SS                 _MESSAGE(49049, _("fread(" SFQ ") failed: " SFN))
#define MSG_FILE_OPENFAILED_S                   _MESSAGE(49050, _("cant open file " PFQMAX))
#define MSG_FILE_WRITEBYTESFAILED_IS            _MESSAGE(49051, _("cant write %d bytes into file " PFQMAX))
#define MSG_POINTER_INVALIDSTRTOKCALL           _MESSAGE(49052, _("Invalid sge_strtok_r call, last is not nullptr"))
#define MSG_POINTER_SETADMINUSERNAMEFAILED      _MESSAGE(49053, _("set_admin_username() with zero length username"))
#define MSG_SYSTEM_ADMINUSERNOTEXIST_S          _MESSAGE(49054, _("admin_user " SFQ " does not exist"))
#define MSG_SWITCH_USER_NOT_INITIALIZED         _MESSAGE(49055, _("Module 'sge_switch_user' not initialized"))
#define MSG_SWITCH_USER_NOT_ROOT                _MESSAGE(49056, _("User 'root' did not start the application"))
#define MSG_SYSCONF_UNABLETORETRIEVE_I          _MESSAGE(49057, _("unable to retrieve value for system limit (%d)"))
#define MSG_FILE_FCLOSEFAILED_SS                _MESSAGE(49058, _("fclose(" SFQ ") failed: " SFN))
#define MSG_SYSTEM_CHANGEUIDORGIDFAILED         _MESSAGE(49061, _("tried to change uid/gid without being root"))
#define MSG_SYSTEM_GIDLESSTHANMINIMUM_Sgg       _MESSAGE(49062, _("gid of user " SFN " (" gid_t_fmt ") less than minimum allowed in conf (" gid_t_fmt ")"))
#define MSG_SYSTEM_UIDLESSTHANMINIMUM_Suu       _MESSAGE(49063, _("uid of user " SFN " (" uid_t_fmt ") less than minimum allowed in conf (" uid_t_fmt ")"))
#define MSG_SYSTEM_SETGIDFAILED_g               _MESSAGE(49064, _("setgid(" gid_t_fmt ") failed"))
#define MSG_SYSTEM_SETUIDFAILED_u               _MESSAGE(49065, _("setuid(" uid_t_fmt ") failed"))
#define MSG_SYSTEM_SETEGIDFAILED_g              _MESSAGE(49066, _("setegid(" gid_t_fmt ") failed"))
#define MSG_SYSTEM_SETEUIDFAILED_u              _MESSAGE(49067, _("seteuid(" uid_t_fmt ") failed"))
#define MSG_SYSTEM_INITGROUPSFAILED_I           _MESSAGE(49068, _("initgroups() failed with errno %d"))
#define MSG_SYSTEM_ADDGROUPIDFORSGEFAILED_uuS   _MESSAGE(49069, _("can't set additional group id (uid=" uid_t_fmt ", euid=" uid_t_fmt "): " SFN))
#define MSG_SYSTEM_INVALID_NGROUPS_MAX          _MESSAGE(49070, _("invalid value for NGROUPS_MAX"))
#define MSG_SYSTEM_USER_HAS_TOO_MANY_GIDS       _MESSAGE(49071, _("the user already has too many group ids"))
#define MSG_SYSTEM_RESOLVEUSER                  _MESSAGE(49118, _("can't resolve user"))
#define MSG_SYSTEM_RESOLVEGROUP                 _MESSAGE(49119, _("can't resolve group"))
#define MSG_FILE_SETMODEFAILED_SOS              _MESSAGE(49120, _("can't set the mode of file " SFQ " to %o: " SFN))
#define MSG_FILE_DIRNOTOURS_S                   _MESSAGE(49121, _("refusing " PFNMAX ": not a directory of the daemon or the new owner"))
#define MSG_FILE_FCHOWNFAILED_SS                _MESSAGE(49122, _("can't change the owner of directory " PFNMAX ": " SFN))
#define MSG_FILE_FCHMODFAILED_SS                _MESSAGE(49123, _("can't change the mode of directory " PFNMAX ": " SFN))
#define MSG_FILE_OPENDIRECTORYFAILED_SS         _MESSAGE(49124, _("open(" PFNMAX ") failed: " SFN))
#define MSG_FILE_REMOVINGPLANTED_S              _MESSAGE(49125, _("removing " PFNMAX ": not a directory, it blocks the one to be created"))
#define MSG_FILE_RMDIRTOODEEP_IS                _MESSAGE(49126, _("the directory tree is deeper than %d levels below " PFNMAX))
// 49127 (MSG_FILE_MOVINGASIDE_SS) was replaced by 49129, which names the owner of the directory
#define MSG_FILE_RENAMEFAILED_SSS               _MESSAGE(49128, _("rename(" PFNMAX ", " PFNMAX ") failed: " SFN))
#define MSG_FILE_MOVINGASIDE_SSUU               _MESSAGE(49129, _("moving " PFNMAX " aside to " PFNMAX ": a directory of another user (uid " uid_t_fmt ", gid " gid_t_fmt ") in the place of one to be created"))
#define MSG_SYSTEM_EXECFAILED_SSS               _MESSAGE(49130, _("can't exec " SFQ " to run " SFQ ": " SFN))

#define MSG_MEMORY_MALLOCFAILED                 _MESSAGE(49072, _("malloc() failure"))
#define MSG_MEMORY_REALLOCFAILED                _MESSAGE(49073, _("realloc() failure"))

#define MSG_POINTER_SUFFIXISNULLINSGEUNLINK     _MESSAGE(49075, _("suffix == nullptr in sge_unlink()"))
#define MSG_VAR_PATHISNULLINSGEMKDIR            _MESSAGE(49076, _("path == nullptr in sge_mkdir()"))
#define MSG_FILE_CREATEDIRFAILED_SS             _MESSAGE(49077, _("can't create directory " PFQMAX ": " SFN))

#define MSG_GDI_NUMERICALVALUENOTPOSITIVE               _MESSAGE(49081, _("Error! value not positive"))
#define MSG_UNREC_ERROR                                 _MESSAGE(49082, _("unrecoverable error - contact systems manager"))
#define MSG_GDI_VALUETHATCANBESETTOINF                  _MESSAGE(49083, _("value that can be set to infinity"))
#define MSG_GDI_UNRECOGNIZEDVALUETRAILER_SS             _MESSAGE(49084, _("Error! Unrecognized value-trailer '%20s' near '%20s'\nI expected multipliers k, K, m and M.\nThe value string is probably badly formed!" ))
#define MSG_GDI_UNEXPECTEDENDOFNUMERICALVALUE_SC        _MESSAGE(49085, _("Error! Unexpected end of numerical value near " SFN ".\nExpected one of ',', '/' or '\\0'. Got '%c'" ))
#define MSG_GDI_NUMERICALVALUEFORHOUREXCEEDED_SS        _MESSAGE(49086, _("Error! numerical value near %20s for hour exceeded.\n'%20s' is no valid time specifier!"))
#define MSG_GDI_NUMERICALVALUEINVALID_SS                _MESSAGE(49087, _("Error! numerical value near %20s invalid.\n'%20s' is no valid time specifier!" ))
#define MSG_GDI_NUMERICALVALUEFORMINUTEEXCEEDED_SS      _MESSAGE(49088, _("Error! numerical value near %20s for minute exceeded.\n'%20s' is no valid time specifier!"))
#define MSG_GDI_NUMERICALVALUEINVALIDNONUMBER_SS        _MESSAGE(49089, _("Error! numerical value near %20s invalid.\n>%20s< contains no valid decimal or fixed float number"))
#define MSG_GDI_NUMERICALVALUEINVALIDNOHEXOCTNUMBER_SS  _MESSAGE(49090, _("Error! numerical value near " SFN " invalid.\n'" SFN "' contains no valid hex or octal number"))

#define MSG_PROF_INVALIDLEVEL_SD                _MESSAGE(49091, _(SFN ": invalid profiling level %d"))
#define MSG_PROF_ALREADYACTIVE_S                _MESSAGE(49092, _(SFN ": profiling is already active"))
#define MSG_PROF_NOTACTIVE_S                    _MESSAGE(49093, _(SFN ": profiling is not active"))
#define MSG_PROF_CYCLICNOTALLOWED_SD            _MESSAGE(49094, _(SFN ": cyclic measurement for level %d requested - disabling profiling"))
#define MSG_PROF_RESETWHILEMEASUREMENT_S        _MESSAGE(49095, _(SFN ": cannot reset profiling while a measurement is active"))
#define MSG_PROF_MAXTHREADSEXCEEDED_S           _MESSAGE(49096, _(SFN ": maximum number of threads mas been exceeded"))
#define MSG_PROF_NULLLEVELNAME_S                _MESSAGE(49097, _(SFN ": the assigned level name is nullptr"))
#define MSG_LOG_PROFILING                       _MESSAGE(49098, _("profiling: "))
#define MSG_UTI_CANNOTRESOLVEBOOTSTRAPFILE      _MESSAGE(49100, _("cannot resolve name of bootstrap file"))
#define MSG_UTI_UNKNOWNCOMMUNICATIONPARAM_S     _MESSAGE(49101, _("unknown parameter " SFQ " in communication_params of the bootstrap file - it has no effect"))
#define MSG_UTI_CANNOTLOCATEATTRIBUTE_SS        _MESSAGE(49102, _("cannot read attribute <" SFN "> from bootstrap file " PFNMAX))
#define MSG_UTI_CANNOTLOCATEATTRIBUTEMAN_SS     _MESSAGE(49103, _("cannot read attribute <" SFN "> from management.properties file " PFNMAX))
#define MSG_UTI_SECURITYMODEREMOVED_S           _MESSAGE(49105, _("security mode " SFQ " is no longer supported - use \"tls\" and/or \"munge\" instead"))
#define MSG_UTI_UNKNOWNSECURITYMODE_S           _MESSAGE(49106, _("unknown security mode " SFQ " in the bootstrap file"))
#define MSG_UTI_INVALIDADDRESSFORMAT_S          _MESSAGE(49104, _("address_from_hostname format " SFQ " does not hold four %%d and cannot yield an IPv4 address - host names are resolved as usual"))
#define MSG_UTI_INVALIDHOSTCACHETIME_S          _MESSAGE(49107, _(SFQ " in communication_params of the bootstrap file is not a positive number of seconds - it has no effect"))
#define MSG_UTI_HOSTCACHETIMESNOTFIT_III         _MESSAGE(49108, _("host_cache_life_time %d, host_cache_update_time %d and host_cache_reresolve_time %d in communication_params of the bootstrap file do not fit together - the host name cache keeps its times"))

#define MSG_UTI_SGEROOTNOTADIRECTORY_S          _MESSAGE(49110, _("$SGE_ROOT=" SFN " is not a directory"))
#define MSG_UTI_DIRECTORYNOTEXIST_S             _MESSAGE(49111, _("directory doesn't exist: " PFNMAX))
#define MSG_SGETEXT_NOSGECELL_S                 _MESSAGE(49112, _("cell directory " PFQMAX " doesn't exist"))
#define MSG_UTI_CANT_GET_ENV_OR_PORT_SS         _MESSAGE(49113, _("could not get environment variable " SFN " or service " SFQ))
#define MSG_UTI_USING_CACHED_PORT_SI            _MESSAGE(49114, _("using cached " SFQ " port value %d"))

#define MSG_UTI_MONITOR_DEFLINE_SF              _MESSAGE(59120, _(SFN ": runs: %.2fr/s"))
#define MSG_UTI_MONITOR_DEFLINE_FFFFF           _MESSAGE(59121, _(" out: %.2fm/s APT: %.4fs/m idle: %.2f%% wait: %.2f%% time: %.2fs"))
#define MSG_UTI_MONITOR_GDIEXT_FFFFFFFFFFFFFFUUU  _MESSAGE(59122, _("EXECD (l:%.2f,j:%.2f,c:%.2f,p:%.2f,a:%.2f)/s GDI (a:%.2f,g:%.2f,m:%.2f,d:%.2f,c:%.2f,t:%.2f,p:%.2f,gp:%.2f,mp:%.2f)/s OTHER (ql:" sge_u32 ",rql:" sge_u32 ",wrql:" sge_u32 ")"))
#define MSG_UTI_MONITOR_DISABLED                _MESSAGE(59123, _("Monitor:                  disabled"))
#define MSG_UTI_MONITOR_COLON                   _MESSAGE(59124, _("Monitor:"))
#define MSG_UTI_MONITOR_OK                      _MESSAGE(59125, _("OK"))
#define MSG_UTI_MONITOR_WARNING                 _MESSAGE(59126, _("WARNING"))
#define MSG_UTI_MONITOR_ERROR                   _MESSAGE(59127, _("ERROR"))
#define MSG_UTI_MONITOR_INFO_SCF                _MESSAGE(59128, _(SFN ": %c (%.2f) | "))
#define MSG_UTI_MONITOR_NOLINES_S               _MESSAGE(59129, _("no additional monitoring output lines availabe for thread " SFN))
#define MSG_UTI_MONITOR_UNSUPPORTEDEXT_D        _MESSAGE(59130, _("not supported monitoring extension %d"))
#define MSG_UTI_MONITOR_NODATA                  _MESSAGE(59131, _(": no monitoring data available"))
#define MSG_UTI_MONITOR_MEMERROR                _MESSAGE(59132, _("not enough memory for monitor output"))
#define MSG_UTI_MONITOR_MEMERROREXT             _MESSAGE(59133, _("not enough memory for monitor extension"))
#define MSG_UTI_MONITOR_TETEXT_FF               _MESSAGE(59134, _("pending: %.2f executed: %.2f/s"))
#define MSG_UTI_MONITOR_EDTEXT_FFFFFFFF         _MESSAGE(59135, _("clients: %.2f mod: %.2f/s ack: %.2f/s blocked: %.2f busy: %.2f | events: %.2f/s added: %.2f/s skipt: %.2f/s"))
#define MSG_UTI_MONITOR_LISEXT_FFFFFFF          _MESSAGE(59136, _("in (g:%.2f a:%.2f e:%.2f r:%.2f)/s GDI (g:%.2f,t:%.2f,p:%.2f)/s"))
#define MSG_UTI_MONITOR_SCHEXT_UUUUUUUUUU       _MESSAGE(59137, _("malloc:                   arena(" sge_u32 ") |ordblks(" sge_u32 ") | smblks(" sge_u32 ") | hblksr(" sge_u32 ") | hblhkd(" sge_u32 ") usmblks(" sge_u32 ") | fsmblks(" sge_u32 ") | uordblks(" sge_u32 ") | fordblks(" sge_u32 ") | keepcost(" sge_u32 ")"))
#define MSG_UTI_DAEMONIZE_CANT_PIPE             _MESSAGE(59140, _("can't create pipe"))
#define MSG_UTI_DAEMONIZE_CANT_FCNTL_PIPE       _MESSAGE(59141, _("can't set daemonize pipe to not blocking mode"))
#define MSG_UTI_DAEMONIZE_OK                    _MESSAGE(59142, _("process successfully daemonized"))
#define MSG_UTI_DAEMONIZE_DEAD_CHILD            _MESSAGE(59143, _("daemonize error: child exited before sending daemonize state"))
#define MSG_UTI_DAEMONIZE_TIMEOUT               _MESSAGE(59144, _("daemonize error: timeout while waiting for daemonize state"))
#define MSG_SMF_PTHREAD_ONCE_FAILED_S           _MESSAGE(59145, _(SFQ " -> pthread_once call failed"))
#define MSG_SMF_CONTRACT_CREATE_FAILED          _MESSAGE(59146, _("can't create new contract"))
#define MSG_SMF_CONTRACT_CREATE_FAILED_S        _MESSAGE(59147, _("can't create new contract: " SFQ))
#define MSG_SMF_CONTRACT_CONTROL_OPEN_FAILED_S  _MESSAGE(59148, _("can't open contract ctl file: " PFQMAX))
#define MSG_SMF_CONTRACT_ABANDON_FAILED_US      _MESSAGE(59149, _("can't abandon contract " sge_u32 ": " SFQ))
#define MSG_SMF_LOAD_LIBSCF_FAILED_S            _MESSAGE(59150, _(SFQ " -> can't load libscf"))
#define MSG_SMF_LOAD_LIB_FAILED                 _MESSAGE(59151, _("can't load libcontract and libscf"))
#define MSG_SMF_DISABLE_FAILED_SSUU             _MESSAGE(59152, _("could not temporary disable instance " SFQ " : " SFQ "   [euid=" sge_u32 ", uid=" sge_u32 "]"))
#define MSG_SMF_FORK_FAILED_SS                  _MESSAGE(59153, _(SFQ " failed: " SFQ))
#define MSG_POINTER_INVALIDSTRTOKCALL1          _MESSAGE(59154, _("Invalid sge_strtok_r call, last is nullptr"))
#define MSG_UIDGID_GETPWNAMFAILED_SS            _MESSAGE(59322, _("can't get password entry for user " SFQ ": " SFN))
#define MSG_UIDGID_GETPWUIDFAILED_uS            _MESSAGE(59323, _("can't get password entry for uid " uid_t_fmt ": " SFN))
#define MSG_UIDGID_GETGRNAMFAILED_SS            _MESSAGE(59324, _("can't get group entry for group " SFQ ": " SFN))
#define MSG_UIDGID_GETGRGIDFAILED_gS            _MESSAGE(59325, _("can't get group entry for gid " gid_t_fmt ": " SFN))
#define MSG_UIDGID_UIDUNKNOWN_u                 _MESSAGE(59326, _("uid " uid_t_fmt " does not exist"))

#define MSG_TMPNAM_GOT_NULL_PARAMETER           _MESSAGE(59160, _("got nullptr parameter for file buffer"))
#define MSG_TMPNAM_CANNOT_GET_TMP_PATH          _MESSAGE(59161, _("can't get temporary directory path"))
#define MSG_TMPNAM_SGE_MAX_PATH_LENGTH_US       _MESSAGE(59162, _("reached max path length of " sge_u32 " bytes for file " PFQMAX))
#define MSG_TMPNAM_GOT_SYSTEM_ERROR_SS          _MESSAGE(59163, _("got system error " SFQ " while checking file in " PFQMAX))

#define MSG_SYN_EXPLICIT_NOTFOUND               _MESSAGE(59200, _("'explicit:' not found in string!"))
#define MSG_SYN_EXPLICIT_NOPAIR                 _MESSAGE(59201, _("No <socket,core> pair given!"))
#define MSG_SYN_EXPLICIT_FIRSTSOCKNONUMBER      _MESSAGE(59202, _("First socket is not a number!"))
#define MSG_SYN_EXPLICIT_MISSINGFIRSTCORE       _MESSAGE(59203, _("Missing first core number!"))
#define MSG_SYN_EXPLICIT_FIRSTCORENONUMBER      _MESSAGE(59204, _("First core is not a number!"))
#define MSG_SYN_EXPLICIT_SOCKNONUMBER           _MESSAGE(59205, _("Socket is not a number!"))
#define MSG_SYN_EXPLICIT_NOCOREFORSOCKET        _MESSAGE(59206, _("No core for a given socket!"))
#define MSG_SYN_EXPLICIT_COREISNONUMBER         _MESSAGE(59207, _("Core is not a number!"))
#define MSG_SYN_EXPLICIT_PAIRSNOTUNIQUE         _MESSAGE(59208, _("<socket,core> pairs are not unique!"))

#define MSG_SYNTAX_DSTRINGBUG                   _MESSAGE(59210, _("BUG detected: dstring not initialized!"))
#define MSG_RMON_ILLEGALDBUGLEVELFORMAT         _MESSAGE(59211, "illegal debug level format")
#define MSG_RMON_UNABLETOOPENXFORWRITING_S      _MESSAGE(59212, "unable to open " SFN " for writing")
#define MSG_RMON_ERRNOXY_DS                     _MESSAGE(59213, "    ERRNO: %d, " SFN)
#define MSG_LCK_MUTEXLOCKFAILED_SSS             _MESSAGE(59214, _(SFQ " failed to lock " SFQ " - error: " SFQ))
#define MSG_LCK_MUTEXUNLOCKFAILED_SSS           _MESSAGE(59215, _(SFQ " failed to unlock " SFQ " - error: " SFQ))
#define MSG_LCK_RWLOCKFORWRITINGFAILED_SSS      _MESSAGE(59216, _(SFQ " failed to lock " SFQ " for writing - error: " SFQ))
#define MSG_LCK_RWLOCKUNLOCKFAILED_SSS          _MESSAGE(59217, _(SFQ " failed to unlock " SFQ " - error: " SFQ))
#define MSG_SGETEXT_SGEROOTNOTFOUND_S           _MESSAGE(59218, _("SGE_ROOT directory " PFQMAX " doesn't exist"))

/* ocs_Munge.cc */
#define MSG_MUNGE_ALREADY_INITIALIZED           _MESSAGE(59230, _("Munge already initialized"))
#define MSG_MUNGE_OPEN_LIBMUNGE_SS              _MESSAGE(59231, _("can't open shared library " SFN ": " SFN))
#define MSG_MUNGE_LOAD_FUNC_SS                  _MESSAGE(59232, _("can't load function " SFN ": " SFN))

/* ocs_component.cc */
#define MSG_UTI_MUNGE_ENCODE_FAILED_S        _MESSAGE(59240, _("failed to munge encode authinfo: " SFN))
#define MSG_UTI_MUNGE_DECODE_FAILED_S        _MESSAGE(59241, _("failed to munge decode authinfo: " SFN))
#define MSG_UTI_MUNGE_AUTH_UID_MISMATCH_II   _MESSAGE(59242, _("uid mismatch between munge (" uid_t_fmt ") and auth_info (" uid_t_fmt ")"))
#define MSG_UTI_MUNGE_AUTH_GID_MISMATCH_II   _MESSAGE(59243, _("gid mismatch between munge (" gid_t_fmt ") and auth_info (" gid_t_fmt ")"))
#define MSG_UTI_MUNGE_NOT_INITIALIZED        _MESSAGE(59248, _("munge is configured as security mode but the munge library is not initialized"))
#define MSG_UTI_UNABLE_TO_EXTRACT_UID        _MESSAGE(59244, _("unable to extract uid from auth_info"))
#define MSG_UTI_UNABLE_TO_EXTRACT_GID        _MESSAGE(59245, _("unable to extract gid from auth_info"))
#define MSG_UTI_UNABLE_TO_EXTRACT_NSUP       _MESSAGE(59246, _("unable to extract number of supplementary groups from auth_info"))
#define MSG_UTI_UNABLE_TO_EXTRACT_SUP_S      _MESSAGE(59247, _("unable to extract supplementary groups from auth_info: " SFN))

/* ocs_Systemd.cc */
#define MSG_SYSTEMD_ALREADY_INITIALIZED            _MESSAGE(59250, _("Systemd library already loaded"))
#define MSG_SYSTEMD_OPEN_LIB_SS                    _MESSAGE(59251, _("can't open shared library " SFN ": " SFN4))
#define MSG_SYSTEMD_LOAD_FUNC_SS                   _MESSAGE(59252, _("can't load function " SFN ": " SFN4))
#define MSG_SYSTEMD_CANNOT_CONNECT_IS              _MESSAGE(59253, _("cannot connect to system bus: error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_CALL_SSIS               _MESSAGE(59254, _("systemd method " SFN "(" SFN ") failed: error %d: " SFN4))
#define MSG_SYSTEMD_AFTER_RETRIES_I                _MESSAGE(59255, _(" (%d retries after EINTR)"))
#define MSG_SYSTEMD_CANNOT_READ_RESULT_SISS        _MESSAGE(59256, _("cannot read result from systemd method " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_EMPTY_RESULT_S                 _MESSAGE(59257, _("empty result from systemd method " SFN))
#define MSG_SYSTEMD_CANNOT_CREATE_MESSAGE_CALL_SIS _MESSAGE(59258, _("cannot create message for systemd method " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_APPEND_TO_MESSAGE_SSIS  _MESSAGE(59259, _("cannot append " SFN " to message for systemd method " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_OPEN_CONTAINER_SSIS     _MESSAGE(59260, _("cannot open container " SFN " for systemd method " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_CLOSE_CONTAINER_SSIS    _MESSAGE(59261, _("cannot close container " SFN " for systemd method " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_APPEND_PROPERTY_SSIS    _MESSAGE(59262, _("cannot append property " SFN " to message for systemd method " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_READ_PROPERTY_RESULT_SIS  _MESSAGE(59263, _("cannot read result value of property " SFN ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_ENCODE_PATH_SIS         _MESSAGE(59264, _("cannot encode path for unit " PFNMAX ": error %d: " SFN4))
#define MSG_SYSTEMD_CANNOT_DETECT_CGROUP_VERSION   _MESSAGE(59265, _("cannot detect cgroup version"))
#define MSG_SYSTEMD_NOT_ROOT                       _MESSAGE(59266, _("cannot initialize the systemd integration, we are not running as root user"))
#define MSG_SYSTEMD_BUS_FD_CLOSED_IS               _MESSAGE(59317, _("the file descriptor %d of our connection to systemd has been closed by someone else, it now refers to " SFQ " - not closing the connection"))
#define MSG_SYSTEMD_CONNECTION_LOST_SISI           _MESSAGE(59318, _("lost the connection to systemd (" SFN "): error %d: " SFN4 " (sd_bus_is_open returns %d) - no further calls will be made on this connection"))
#define MSG_SYSTEMD_CONNECTION_DEAD                _MESSAGE(59319, _("the connection to systemd is dead"))

// ocs_OpenSSL.cc
#define MSG_OPENSSL_ALREADY_INITIALIZED            _MESSAGE(59280, _("openssl library already loaded"))
#define MSG_OPENSSL_OPEN_LIB_SS                    _MESSAGE(59281, _("can't open shared library " SFN ": " SFN4))
#define MSG_OPENSSL_LOAD_FUNC_SS                   _MESSAGE(59282, _("can't load function " SFN ": " SFN4))
#define MSG_OPENSSL_INIT_FAILED                    _MESSAGE(59283, _("openssl initialization failed"))
#define MSG_OPENSSL_CANNOT_CREATE_KEY_S            _MESSAGE(59321, _("cannot create RSA key: " SFN4))
#define MSG_OPENSSL_LOADED_LIB_SS                  _MESSAGE(59320, _("loaded shared library " SFN ", " SFN))
#define MSG_CANNOT_CREATE_SSL_CONTEXT_S            _MESSAGE(59284, _("cannot create SSL context: " SFN4))
#define MSG_CANNOT_CREATE_SSL_S                    _MESSAGE(59285, _("cannot create SSL: " SFN4))
#define MSG_CANNOT_SET_FD_S                        _MESSAGE(59286, _("cannot set file descriptor to SSL: " SFN4))
#define MSG_CANNOT_READ_DS                         _MESSAGE(59287, _("cannot read from SSL: %d: " SFN4))
#define MSG_CANNOT_WRITE_DS                        _MESSAGE(59288, _("cannot write to SSL: %d: " SFN4))
#define MSG_CANNOT_ACCEPT_DS                       _MESSAGE(59289, _("cannot SSL accept connection: %d: " SFN4))
#define MSG_CANNOT_SET_SERVERNAME_S                _MESSAGE(59290, _("cannot set server name for SSL SNI: " SFN4))
#define MSG_CANNOT_CONNECT_DS                      _MESSAGE(59291, _("cannot SSL connect: %d: " SFN4))
#define MSG_SSL_SNI_CALLED_ON_SERVER               _MESSAGE(59313, _("SSL server name for SNI set on server connection"))
#define MSG_SSL_NOT_BUILT_IN                       _MESSAGE(59296, _("SSL support is not built in"))
#define MSG_OPENSSL_CANNOT_CREATE_CERT_DIR_SS      _MESSAGE(59297, _("cannot create certificate directory " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_CREATE_KEY_DIR_SS       _MESSAGE(59298, _("cannot create key directory " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_PERM_CERT_DIR_SS        _MESSAGE(59299, _("cannot set permissions on certificate directory " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_PERM_KEY_DIR_SS         _MESSAGE(59300, _("cannot set permissions on key directory " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_OPEN_CERT_FILE_SS       _MESSAGE(59303, _("cannot open certificate file: " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_READ_CERT_FILE_S        _MESSAGE(59304, _("cannot read from certificate file: " PFQMAX))
#define MSG_OPENSSL_CANNOT_CALC_DIFF_TIME          _MESSAGE(59305, _("cannot calculate difference between current time and certificate notAfter time"))
#define MSG_OPENSSL_CANNOT_OPEN_KEY_FILE_SS        _MESSAGE(59306, _("cannot open key file: " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_PERM_KEY_FILE_SS        _MESSAGE(59314, _("cannot set permissions on key file: " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_STAT_KEY_DIR_SS         _MESSAGE(59315, _("cannot examine key directory " PFQMAX ": " SFN4))
#define MSG_OPENSSL_KEY_DIR_WRITABLE_SS            _MESSAGE(59316, _("refusing to write a private key into " PFQMAX ": the directory is writable by " SFN4))
#define MSG_OPENSSL_CANNOT_USE_CERT_X509_S         _MESSAGE(59307, _("cannot use certificate from x509: " SFN4))
#define MSG_OPENSSL_CANNOT_USE_CERT_FILE_SS        _MESSAGE(59308, _("cannot use certificate file: " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CANNOT_USE_KEY_PKEY_S          _MESSAGE(59309, _("cannot use private key from pkey: " SFN4))
#define MSG_OPENSSL_CANNOT_USE_KEY_FILE_SS         _MESSAGE(59310, _("cannot use private key file: " PFQMAX ": " SFN4))
#define MSG_OPENSSL_CERT_KEY_MISMATCH_SSS          _MESSAGE(59312, _("certificate " PFQMAX " and private key " PFQMAX " do not belong together; the certificate was created by installation " SFN4 " - remove the stale file or reinstall"))
#define MSG_OPENSSL_EMPTY_CERT_PATH                _MESSAGE(59311, _("certificate path is empty in configuration of client context"))
#define MSG_OPENSSL_CANNOT_CREATE_CERT_SSS         _MESSAGE(59327, _("cannot create the certificate for host " SFQ ", " SFN " failed: " SFN4))
#define MSG_OPENSSL_CERT_WITHOUT_HOSTNAME_SS       _MESSAGE(59328, _("certificate " PFQMAX " does not carry the host name " SFQ ", creating a new one"))

// clang-format on
