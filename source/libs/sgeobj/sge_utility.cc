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
 * @brief Verifying the names users choose for objects
 *
 * Which characters a name may contain depends on where it is used - a name
 * that becomes a spool file key is checked more strictly than a job name. The
 * character tables are #KEY_TABLE and #QSUB_TABLE.
 *
 * @see sge_utility.h
 */

#include <cctype>
#include <cstring>

#include "comm/cl_communication.h"

#include "uti/sge_log.h"
#include "uti/sge_hostname.h"
#include "uti/ocs_Pattern.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/msg_sgeobjlib.h"

#include "comm/cl_commlib.h"

#include "msg_qmaster.h"

#include <uti/sge_rmon_macros.h>

/**
 * @brief Generic function for verifying object names
 *
 * Verifies object names. The follwing verification tables are
 * used
 *    QSUB_TABLE    job account strings
 *       (see qsub(1) -A for characters not allowed)
 *    QSUB_TABLE    job name
 *       (see qsub(1) -N for characters not allowed)
 *    KEY_TABLE     parallel environemnt names
 *       (see sge_pe(5))
 *    KEY_TABLE     calendar names
 *       (see calendar_conf(5))
 *    KEY_TABLE     cluster queue names
 *       (see queue_conf(5))
 *    KEY_TABLE     project names
 *       (see project(5))
 *    KEY_TABLE     userset names
 *       (see access_list(5))
 *    KEY_TABLE     department names
 *       (see access_list(5))
 *    KEY_TABLE     checkpoint interface name
 *       (see checkpoint(5))
 *    KEY_TABLE     user name
 *       (see user(5))
 *    KEY_TABLE     hostgroup names
 *       (see hostgroup(5))
 *    KEY_TABLE     event client name (internal purposes only)
 *    KEY_TABLE     JAPI session key (internal purposes only)
 *       Note, there is test_sge_utility
 *
 * @param alpp answer list
 * @param str string to be verified
 * @param str_length length of the string to be verified
 * @param name verbal description of the object
 * @param table verification table to be used, #KEY_TABLE or #QSUB_TABLE
 * @param exceptions characters that are accepted although the table forbids
 *                   them; nullptr for none
 *
 * @return STATUS_OK upon success
 *
 * @note MT-NOTE: verify_str_key() is MT safe
 */
an_status_t
verify_str_key(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *str, size_t str_length, const char *name, int table,
               const char *exceptions) {
   static const char *begin_strings[2][3];
   static const char *mid_strings[2][20];

   static const char begin_chars[2][3] =
      { { '.', '#', 0 },
        { 0, 0, 0 } };

   static const char mid_characters[2][20] =
      { { '\n', '\t', '\r', ' ', '/', ':', '\'', '\"', '\\', '[', ']', '{', '}', '|', '(', ')', '@', '%', ',', 0},  /* KEY_TABLE  */
        { '\n', '\t', '\r', '/', ':', '@', '\\', '*', '?', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} };                      /* QSUB_TABLE */
   static const char* keyword[] = { "NONE", "ALL", "TEMPLATE", nullptr };
   static const char* keyword_strings[4];

   static int initialized = 0;
   char forbidden_char;
   const char* forbidden_string;
   int i;

   table = table -1;
   if (!initialized) {
      begin_strings[0][0] = MSG_GDI_KEYSTR_DOT;
      begin_strings[0][1] = MSG_GDI_KEYSTR_HASH;
      begin_strings[0][2] = nullptr;
      begin_strings[1][0] = nullptr;
      begin_strings[1][1] = nullptr;
      begin_strings[1][2] = nullptr;

      mid_strings[0][0] = MSG_GDI_KEYSTR_RETURN;
      mid_strings[0][1] = MSG_GDI_KEYSTR_TABULATOR;
      mid_strings[0][2] = MSG_GDI_KEYSTR_CARRIAGERET;
      mid_strings[0][3] = MSG_GDI_KEYSTR_SPACE;
      mid_strings[0][4] = MSG_GDI_KEYSTR_SLASH;
      mid_strings[0][5] = MSG_GDI_KEYSTR_COLON;
      mid_strings[0][6] = MSG_GDI_KEYSTR_QUOTE;
      mid_strings[0][7] = MSG_GDI_KEYSTR_DBLQUOTE;
      mid_strings[0][8] = MSG_GDI_KEYSTR_BACKSLASH;
      mid_strings[0][9] = MSG_GDI_KEYSTR_BRACKETS;
      mid_strings[0][10] = MSG_GDI_KEYSTR_BRACKETS;
      mid_strings[0][11] = MSG_GDI_KEYSTR_BRACES;
      mid_strings[0][12] = MSG_GDI_KEYSTR_BRACES;
      mid_strings[0][13] = MSG_GDI_KEYSTR_PIPE;
      mid_strings[0][14] = MSG_GDI_KEYSTR_PARENTHESIS;
      mid_strings[0][15] = MSG_GDI_KEYSTR_PARENTHESIS;
      mid_strings[0][16] = MSG_GDI_KEYSTR_AT;
      mid_strings[0][17] = MSG_GDI_KEYSTR_PERCENT;
      mid_strings[0][18] = MSG_GDI_KEYSTR_COMMA;
      mid_strings[0][19] = nullptr;
      mid_strings[1][0] = MSG_GDI_KEYSTR_RETURN;
      mid_strings[1][1] = MSG_GDI_KEYSTR_TABULATOR;
      mid_strings[1][2] = MSG_GDI_KEYSTR_CARRIAGERET;
      mid_strings[1][3] = MSG_GDI_KEYSTR_SLASH;
      mid_strings[1][4] = MSG_GDI_KEYSTR_COLON;
      mid_strings[1][5] = MSG_GDI_KEYSTR_AT;
      mid_strings[1][6] = MSG_GDI_KEYSTR_BACKSLASH;
      mid_strings[1][7] = MSG_GDI_KEYSTR_ASTERISK;
      mid_strings[1][8] = MSG_GDI_KEYSTR_QUESTIONMARK;
      mid_strings[1][9] = nullptr;

      keyword_strings[0] = MSG_GDI_KEYSTR_KEYWORD;
      keyword_strings[1] = MSG_GDI_KEYSTR_KEYWORD;
      keyword_strings[2] = MSG_GDI_KEYSTR_KEYWORD;
      keyword_strings[3] = nullptr;

      initialized = 1;
   }

   if (str == nullptr) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_NULL_S, name);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      return STATUS_EUNKNOWN;
   }

   /* check string length first, if too long -> error */
   if (strlen(str) > str_length) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_LENGTH_U, static_cast<uint32_t>(str_length));
      answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      return STATUS_EUNKNOWN;
   }

   /* check first character */
   i = -1;
   while ((forbidden_char = begin_chars[table][++i])) {
      if (str[0] == forbidden_char) {
         if (isprint((int) forbidden_char)) {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_FIRSTCHAR_SC, begin_strings[table][i], begin_chars[table][i]);
         } else {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_FIRSTCHAR_S, begin_strings[table][i]);
         }
         answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         return STATUS_EUNKNOWN;
      }
   }

   /* check all characters in str */
   i = -1;
   while ((forbidden_char = mid_characters[table][++i])) {
      if (exceptions != nullptr && strchr(exceptions, forbidden_char) != nullptr) {
         continue;
      }
      if (strchr(str, forbidden_char)) {
         if (isprint((int) forbidden_char)) {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_MIDCHAR_SC, mid_strings[table][i], mid_characters[table][i]);
         } else {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_MIDCHAR_S, mid_strings[table][i]);
         }
         answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         return STATUS_EUNKNOWN;
      }
   }

   /* reject invalid keywords */
   i = -1;
   while ((forbidden_string = keyword[++i])) {
      if (!strcasecmp(str, forbidden_string)) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_KEYWORD_SS, keyword_strings[i], forbidden_string);
         answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         return STATUS_EUNKNOWN;
      }
   }

   return STATUS_OK;
}

/**
 * @brief Verify the primary name of a configuration object
 *
 * Verifies the name an object is created with, e.g. the group name of a
 * host group or the name of a cluster queue. In addition to the checks
 * done by verify_str_key() with KEY_TABLE the name must not contain any
 * of the characters that make up a wildcard expression.
 * Object names and the references pointing at them share one namespace.
 * Wildcards are a legal and intended means of *referencing* objects
 * (RQS scopes, "-q wc_qdomain", "qsub -pe 'mpi*'"), so an object whose
 * name carries such a character cannot be addressed unambiguously and
 * resolves differently depending on the code path (CS-2450). Names are
 * therefore restricted, references are not.
 * KEY_TABLE already rejects "[", "]", "|", "(" and ")", so in practice
 * this function adds "*", "?", "&" and "!". The check is done via
 * ocs::is_expression() so that validation and expression evaluation can
 * never drift apart.
 * Do NOT use this function for references to objects - use
 * verify_str_key() with KEY_TABLE there.
 *
 * @param alpp answer list
 * @param str name to be verified
 * @param str_length maximum length of the name
 * @param name verbal description of the object
 * @param exceptions characters to be accepted although KEY_TABLE forbids them (see verify_str_key())
 *
 * @return STATUS_OK upon success
 *
 * @note MT-NOTE: verify_obj_name() is MT safe
 *
 * @see #verify_str_key
 */
an_status_t
verify_obj_name(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *str, size_t str_length, const char *name,
                const char *exceptions) {
   an_status_t ret = verify_str_key(alpp, str, str_length, name, KEY_TABLE, exceptions);

   if (ret != STATUS_OK) {
      /* verify_str_key() has already added a descriptive message */
      return ret;
   }

   if (ocs::is_expression(str)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_GDI_KEYSTR_PATTERNCHAR_SS, name, str);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      return STATUS_EUNKNOWN;
   }

   return STATUS_OK;
}

/**
 * @brief Verify that a hostname is acceptable.
 *
 * Rejects an empty/nullptr name, a name longer than CL_MAXHOSTNAMELEN, and a
 * name that is unsafe as a single filesystem path component - i.e. one that
 * contains '/' or starts with '.' (".", "..", "../x", ".hidden"). The latter
 * matters because a host name becomes a spool-file key
 * (`EXECHOST_DIR/<name>`), so such a name could escape the spool directory
 * (CS-2364, CWE-22).
 *
 * @note MT-NOTE: verify_host_name() is MT safe
 *
 * @param[out] answer_list answer list to receive the error message on failure
 * @param[in]  host_name   the hostname to verify
 * @return true if the hostname is acceptable, false otherwise (with answer_list set)
 */
bool verify_host_name(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *host_name) {
   DENTER(TOP_LAYER);
   bool ret = true;

   if (host_name == nullptr || *host_name == '\0') {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_HOSTNAME_NOT_EMPTY);
      ret = false;
   }

   if (ret) {
      // a host name is held in char[CL_MAXHOSTNAMELEN] buffers, which need one byte for the terminator,
      // and the commlib refuses to resolve a name of CL_MAXHOSTNAMELEN characters (CS-3214)
      if (strlen(host_name) >= CL_MAXHOSTNAMELEN) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_HOSTNAME_TOO_LONG_D, CL_MAXHOSTNAMELEN - 1);
         ret = false;
      }
   }

   /* Reject names that are unsafe as a single filesystem path component: a host
    * name is used verbatim as a spool-file key (EXECHOST_DIR/<name>), so a '/'
    * or a leading '.' (".", "..", "../x", ".hidden") could escape the spool
    * directory (CS-2364, CWE-22). */
   if (ret && (host_name[0] == '.' || strchr(host_name, '/') != nullptr)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_HOSTNAME_ILLEGAL_CHAR_S, host_name);
      ret = false;
   }

   /* CS-2680: the matcher prefixes are reserved in every host field of the
    * system. A host group *member* may be a matcher; the *name* of a host never
    * may - an execution host or a queue instance named after one would appear in
    * the host overviews and, through the reserved execution host group, in the
    * candidate set matchers are resolved against. This is the one check both the
    * execution host and the queue instance host part go through. */
   if (ret && ocs::is_matcher(host_name)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_HOSTNAME_IS_MATCHER_S, host_name);
      ret = false;
   }

   DRETURN(ret);
}

/**
 * @brief Resolve this host's own qualified name again
 *
 * Called after the configuration changed, since `ignore_fqdn` decides whether
 * the domain is part of the name this component reports.
 *
 * @return `CL_RETVAL_OK` on success, otherwise a commlib error code
 */
int reresolve_qualified_hostname() {
   int ret = CL_RETVAL_OK;

   char unique_hostname[256];
   const char *qh = component_get_qualified_hostname();

#if 1
   // lazy initialize of the qualified hostname store in uti_state
   if (qh == nullptr) {
      char tmp_str[CL_MAXHOSTNAMELEN + 1];
      struct hostent *hent = nullptr;

      SGE_ASSERT((gethostname(tmp_str, CL_MAXHOSTNAMELEN) == 0));
      SGE_ASSERT(((hent = sge_gethostbyname(tmp_str, nullptr)) != nullptr));
      component_set_qualified_hostname(hent->h_name);
      sge_free_hostent(&hent);
      qh = component_get_qualified_hostname();
   }
#endif

   // (re)resolve
   ret = getuniquehostname(qh, unique_hostname, 0);
   if (ret != CL_RETVAL_OK) {
      return ret;
   }

   // store the re(resolved) name
   component_set_qualified_hostname(unique_hostname);
   return ret;
}
