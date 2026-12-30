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

#include <cstring>
#include <string>

#include "uti/sge_bitfield.h"
#include "uti/sge_bootstrap.h"
#include "uti/sge_dstring.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_mailrec.h"

#include "symbols.h"
#include "get_path.h"

#include "msg_common.h"
#include "msg_sgeobjlib.h"

/** @brief Verify that one mail recipient is safe to hand to the mailer
 *
 * A recipient (user and, optionally, host) is passed to the mailer (e.g. /bin/mail) as a plain
 * command line argument. It is restricted to a safe set of characters so that it cannot be read by
 * the mailer as an option ("-..."), a pipe to a command ("|cmd"), or a file to write ("/path"), and
 * so that it cannot inject a line into the config file of sge_shepherd (CS-3489, CS-3731).
 *
 * @param user the user part of the recipient (MR_user), must not be nullptr or empty
 * @param host the host part of the recipient (MR_host), may be nullptr
 * @param answer_list answer list to pass back the error message
 * @return true if the recipient is acceptable, false with the error in @p answer_list otherwise
 *
 * @note MT-NOTE: ocs_mailrec_verify_recipient() is MT safe
 */
bool
ocs_mailrec_verify_recipient(const char *user, const char *host, lList **answer_list) {
   static const char allowed_chars[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_+%@";

   DENTER(TOP_LAYER);

   if (user == nullptr || user[0] == '\0') {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_MAIL_RECIPIENT_EMPTY);
      DRETURN(false);
   }

   // build the recipient as the mailer would see it, for the error messages
   std::string recipient = user;
   if (host != nullptr) {
      recipient.append("@").append(host);
   }

   // a line break would add entries of its own to the config file of sge_shepherd (CS-3489)
   if (strpbrk(user, "\n\r") != nullptr || (host != nullptr && strpbrk(host, "\n\r") != nullptr)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_JOB_MAIL_LINEBREAK_S,
                              ocs_env_file_encode_value(recipient.c_str()).c_str());
      DRETURN(false);
   }

   // a recipient that starts with a "-" would be read as an option by the mailer (CS-3731)
   if (user[0] == '-') {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_MAIL_RECIPIENT_LEADINGDASH_S, recipient.c_str());
      DRETURN(false);
   }

   // every character of user and host must be in the allow-list; this also rejects "|cmd", "/path",
   // shell metacharacters and white space (CS-3731)
   if (user[strspn(user, allowed_chars)] != '\0' ||
       (host != nullptr && host[strspn(host, allowed_chars)] != '\0')) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_MAIL_RECIPIENT_INVALIDCHAR_S,
                              ocs_env_file_encode_value(recipient.c_str()).c_str());
      DRETURN(false);
   }

   DRETURN(true);
}

/** @brief Verify that every recipient in a mail list is safe to hand to the mailer
 *
 * @param mail_list the mail recipients (MR_Type, e.g. JB_mail_list or AR_mail_list), may be nullptr
 * @param answer_list answer list to pass back the error message
 * @return true if all recipients are acceptable, false with the error in @p answer_list otherwise
 *
 * @note MT-NOTE: ocs_mailrec_verify_list() is MT safe
 */
bool
ocs_mailrec_verify_list(const lList *mail_list, lList **answer_list) {
   const lListElem *mail;

   DENTER(TOP_LAYER);
   for_each_ep(mail, mail_list) {
      if (!ocs_mailrec_verify_recipient(lGetString(mail, MR_user), lGetHost(mail, MR_host),
                                        answer_list)) {
         DRETURN(false);
      }
   }
   DRETURN(true);
}

/****** sgeobj/mailrec/mailrec_parse() ****************************************
*  NAME
*     mailrec_parse() -- Parse a list of mail recipients 
*
*  SYNOPSIS
*     int mailrec_parse(lList **lpp, const char *mail_str) 
*
*  FUNCTION
*     Parse a list of mail recipients.
*     user[@host][,user[@host],...] 
*
*  INPUTS
*     lList **lpp          - MR_Type list 
*     const char *mail_str - stringlist of mail recipients 
*
*  RESULT
*     int - error state
*        0 - success
*       >0 - error
*
*  SEE ALSO
*     sgeobj/mailrec/mailrec_unparse() 
*
*  NOTES
*     MT-NOTE: mailrec_parse() is MT safe
*******************************************************************************/
int mailrec_parse(lList **lpp, const char *mail_str) 
{
   const char *user;
   const char *host;
   char **str_str;
   char **pstr;
   lListElem *ep;
   const lListElem *tmp;
   char *mail;
   struct saved_vars_s *context;

   DENTER(TOP_LAYER);

   if (!lpp) {
      DRETURN(1);
   }

   mail = sge_strdup(nullptr, mail_str);
   if (!mail) {
      *lpp = nullptr;
      DRETURN(2);
   }
   str_str = string_list(mail, ",", nullptr);
   if (!str_str || !*str_str) {
      *lpp = nullptr;
      sge_free(&mail);
      DRETURN(3);
   }

   if (!*lpp) {
      *lpp = lCreateList("mail_list", MR_Type);
      if (!*lpp) {
         sge_free(&mail);
         sge_free(&str_str);
         DRETURN(4);
      }
   }

   for (pstr = str_str; *pstr; pstr++) {
      context = nullptr;
      user = sge_strtok_r(*pstr, "@", &context);
      host = sge_strtok_r(nullptr, "@", &context);
      if ((tmp=lGetElemStr(*lpp, MR_user, user))) {
         if (!sge_strnullcmp(host, lGetHost(tmp, MR_host))) {
            /* got this mail adress twice */
            sge_free_saved_vars(context);
            continue;
         }
      }

      /* got a new adress - add it */
      ep = lCreateElem(MR_Type);
      lSetString(ep, MR_user, user);
      if (host) 
         lSetHost(ep, MR_host, host);
      lAppendElem(*lpp, ep);

      sge_free_saved_vars(context);
   }

   sge_free(&mail);
   sge_free(&str_str);
   DRETURN(0);
}

/**
 * @brief Build a string of mail recipients
 *
 * Build a string of mail recipients ("user@host,user,..."). Only whole addresses
 * are written; the first one that does not fit ends the list.
 *
 * @param head MR_Type list
 * @param mail_str buffer to be filled
 * @param mail_str_len size of the buffer
 *
 * @return error state: 0 - success, 1 - the list did not fit into the buffer
 *
 * @see mailrec_parse()
 */
int mailrec_unparse(const lList *head, char *mail_str, unsigned int mail_str_len)
{
   int len=0;
   int comma_needed = 0; /* whether we need to insert a comma */
   char tmpstr[1000];    /* need 1000 for brain damaged mail addresse(e)s */
   const lListElem *elem;
   const char *h;
   const char *u;

   if (!head) {
      strcpy(mail_str, MSG_NONE);
      return 0;
   }

   *mail_str = '\0';

   for_each_ep(elem,head) {
      if (!(u = lGetString(elem, MR_user)))
         u = MSG_SMALLNULL;

      if (!(h = lGetHost(elem, MR_host)))
         snprintf(tmpstr, sizeof(tmpstr), "%s", u);
      else
         snprintf(tmpstr, sizeof(tmpstr), "%s@%s", u, h);

      if (strlen(tmpstr)+len+1+comma_needed > mail_str_len)
         return 1;              /* forgot the rest */

      if (comma_needed)
         strcat(mail_str, ",");
      else
         comma_needed = 1;      /* need comma after first mailaddress */

      strcat(mail_str, tmpstr);
      len = static_cast<int>(strlen(mail_str));   // the size check above needs what is already written (CS-3560)
   }
   return 0;
}

bool
sge_mailopt_to_dstring(u_long32 opt, dstring *string)
{
   bool success = true;

   DENTER(TOP_LAYER);
   if (VALID(MAIL_AT_ABORT, opt)) {
      sge_dstring_append_char(string, 'a');
   } 
   if (VALID(MAIL_AT_BEGINNING, opt)) {
      sge_dstring_append_char(string, 'b');
   } 
   if (VALID(MAIL_AT_EXIT, opt)) {
      sge_dstring_append_char(string, 'e');
   } 
   if (VALID(NO_MAIL, opt)) {
      sge_dstring_append_char(string, 'n');
   } 
   if (VALID(MAIL_AT_SUSPENSION, opt)) {
      sge_dstring_append_char(string, 's');
   } 
   DRETURN(success);
}

/***********************************************************************/
/* MT-NOTE: sge_parse_mail_options() is MT safe */
int 
sge_parse_mail_options(lList **alpp, const char *mail_str, u_long32 prog_number)
{
   int i, j;
   int mail_opt = 0;

   DENTER(TOP_LAYER);

   i = strlen(mail_str);

   for (j = 0; j < i; j++) {
      if ((char) mail_str[j] == 'a') {
         mail_opt = mail_opt | MAIL_AT_ABORT;
      } else if ((char) mail_str[j] == 'b') {
         mail_opt = mail_opt | MAIL_AT_BEGINNING;
      } else if ((char) mail_str[j] == 'e') {
         mail_opt = mail_opt | MAIL_AT_EXIT;
      } else if ((char) mail_str[j] == 'n') {
         mail_opt = mail_opt | NO_MAIL;
      } else if ((char) mail_str[j] == 's') {
         if (prog_number == QRSUB) {
            answer_list_add_sprintf(alpp, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                   MSG_PARSE_XOPTIONMUSTHAVEARGUMENT_S, "-m");
            DRETURN(0);
         }
         mail_opt = mail_opt | MAIL_AT_SUSPENSION;
      } else {
         DRETURN(0);
      }
   }

   DRETURN(mail_opt);

}

