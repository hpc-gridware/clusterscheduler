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
 * @brief Mail recipients and the occasions mail is sent on
 *
 * @see sge_mailrec.h
 */

#include <string>
#include <vector>

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_Bits.h"
#include "uti/sge_dstring.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/tom/ocs_tom_MR.h"
#include "tom/ocs_Element.h"

#include "symbols.h"
#include "get_path.h"

#include "msg_common.h"

/**
 * @brief Whether a list of mail recipients holds an address
 *
 * An address is the user and the mail domain. The user is compared as it is written, the domain without regard
 * to case, as domain names are case-insensitive (RFC 5321); a missing domain only matches a missing domain.
 *
 * @param list the mail recipients (MR), maybe empty
 * @param user the user of the address
 * @param host the mail domain of the address, nullptr for none
 * @return true if the list holds an entry with the same user and the same domain
 */
static bool ocs_mailrec_contains(const ocs::tom::ConstList<ocs::tom::MR> list, const char *user, const char *host) {
   if (!list) {
      return false;
   }
   for (const auto ep : list) {
      if (sge_strnullcmp(user, ep.get<MR_user>()) == 0 && sge_strnullcasecmp(host, ep.get<MR_host>()) == 0) {
         return true;
      }
   }
   return false;
}

/**
 * @brief Parse a list of mail recipients into a list
 *
 * Parse a list of mail recipients: user[`@host`][,user[`@host`],...].
 * Recipients the list already holds are skipped.
 *
 * @param[in,out] list MR list the recipients are appended to; created if empty, reset on the errors 2 and 3
 * @param mail_str stringlist of mail recipients
 *
 * @return error state 0 - success >0 - error (2 no input string, 3 no recipient)
 *
 * @note MT-NOTE: mailrec_parse_into() is MT safe
 */
static int mailrec_parse_into(ocs::tom::ListPtr<ocs::tom::MR> &list, const char *mail_str) {
   DENTER(TOP_LAYER);

   if (mail_str == nullptr) {
      list.reset();
      DRETURN(2);
   }
   // the copy is cut into tokens by string_list(), which returns a nullptr terminated array of pointers into it
   std::string mail{mail_str};
   std::vector<char *> str_str = string_list(mail.data(), ",");
   if (str_str.empty()) {
      list.reset();
      DRETURN(3);
   }

   if (!list) {
      list = ocs::tom::ListPtr<ocs::tom::MR>::create("mail_list");
   }

   for (char **pstr = str_str.data(); *pstr; pstr++) {
      ocs::uti::Tokenizer tok{*pstr, "@"};
      const std::optional<std::string> user_token = tok.next_string();
      const std::optional<std::string> host_token = tok.next_string();
      const char *const user = user_token ? user_token->c_str() : nullptr;
      const char *const host = host_token ? host_token->c_str() : nullptr;
      // CS-3188: an address given twice is kept once, every entry of the user is compared, not only the first
      if (ocs_mailrec_contains(*list, user, host)) {
         continue;
      }

      /* got a new adress - add it */
      auto ep = ocs::tom::ElementPtr<ocs::tom::MR>::create();
      ep->set<MR_user>(user);
      if (host) 
         ep->set<MR_host>(host);
      list->push_back(std::move(ep));
   }

   DRETURN(0);
}

/**
 * @brief Parse a list of mail recipients
 *
 * Parse a list of mail recipients.
 * user[`@host`][,user[`@host`],...]
 *
 * @param mail_str stringlist of mail recipients
 *
 * @return error state 0 - success >0 - error, and the MR list (empty handle on an error)
 *
 * @note MT-NOTE: mailrec_parse() is MT safe
 *
 * @see #mailrec_unparse
 */
std::pair<int, ocs::tom::ListPtr<ocs::tom::MR>> mailrec_parse(const char *mail_str) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::MR> list;
   const int ret = mailrec_parse_into(list, mail_str);
   DRETURN(std::make_pair(ret, std::move(list)));
}

/**
 * @brief Add mail recipients to a list, keeping each address once
 *
 * An address is the user and the mail domain: a recipient of a domain the list already holds for another user
 * is added (CS-3188), only an address the list holds already is dropped. The order of the recipients is kept.
 *
 * @param[in,out] list the mail recipients (MR) to add to; created if it is empty and there is something to add
 * @param add the recipients to add, taken over
 *
 * @note MT-NOTE: ocs_mailrec_merge() is MT safe
 */
void ocs_mailrec_merge(ocs::tom::ListPtr<ocs::tom::MR> &list, ocs::tom::ListPtr<ocs::tom::MR> add) {
   DENTER(TOP_LAYER);

   if (add) {
      if (!list) {
         list = ocs::tom::ListPtr<ocs::tom::MR>::create("mail_list");
      }
      for (const auto ep : *add) {
         if (!ocs_mailrec_contains(*list, ep.get<MR_user>(), ep.get<MR_host>())) {
            list->push_back(ep.clone());
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Build a string of mail reipients
 *
 * Build a string of mail reipients ("`user@host`,user,...")
 *
 * @param head MR list
 * @param mail_str buffer to be filled
 * @param mail_str_len size of buffer
 *
 * @return error state 0 - success >0 - error
 *
 * @see #mailrec_parse
 */
int mailrec_unparse(const ocs::tom::ConstList<ocs::tom::MR> head, char *mail_str, const unsigned int mail_str_len) {
   DENTER(TOP_LAYER);
   int len=0;
   int comma_needed = 0; /* whether we need to insert a comma */
   char tmpstr[1000];    /* need 1000 for brain damaged mail addresse(e)s */

   if (!head) {
      strcpy(mail_str, MSG_NONE);
      DRETURN(0);
   }

   *mail_str = '\0';

   for (const auto elem : head) {
      const char *u = elem.get<MR_user>();
      if (!u)
         u = MSG_SMALLNULL;

      const char *h = elem.get<MR_host>();
      if (!h)
         snprintf(tmpstr, sizeof(tmpstr), "%s", u);
      else
         snprintf(tmpstr, sizeof(tmpstr), "%s@%s", u, h);

      if (strlen(tmpstr)+len+1+comma_needed > mail_str_len) {
         DRETURN(1);              /* forgot the rest */
      }

      if (comma_needed)
         strcat(mail_str, ",");
      else
         comma_needed = 1;      /* need comma after first mailaddress */

      strcat(mail_str, tmpstr);
   }
   DRETURN(0);
}

/**
 * @brief Append the mail options as the letters a user writes
 *
 * @param out the string to append to; its content is kept
 * @param opt the mail option bit field
 * @return @p out
 *
 * @note MT-NOTE: ocs_mailopt_append() is MT safe
 */
std::string &ocs_mailopt_append(std::string &out, const uint32_t opt) {
   if (ocs::uti::has_all(opt, MAIL_AT_ABORT)) {
      out.push_back('a');
   }
   if (ocs::uti::has_all(opt, MAIL_AT_BEGINNING)) {
      out.push_back('b');
   }
   if (ocs::uti::has_all(opt, MAIL_AT_EXIT)) {
      out.push_back('e');
   }
   if (ocs::uti::has_all(opt, NO_MAIL)) {
      out.push_back('n');
   }
   if (ocs::uti::has_all(opt, MAIL_AT_SUSPENSION)) {
      out.push_back('s');
   }
   return out;
}

/**
 * @brief Append the mail options to a dstring, a bridge over ocs_mailopt_append()
 *
 * Goes with its last caller (CS-3463). Nothing is appended when no option bit is set, so the text of an
 * untouched dynamic dstring stays nullptr, as before.
 *
 * @param opt the mail option bit field
 * @param[out] string receives the letters, appended
 * @return true
 */
bool sge_mailopt_to_dstring(const uint32_t opt, dstring *string) {
   std::string text;
   if (!ocs_mailopt_append(text, opt).empty()) {
      sge_dstring_append(string, text.c_str());
   }
   return true;
}

/***********************************************************************/
/* MT-NOTE: sge_parse_mail_options() is MT safe */
/**
 * @brief Parse the `-m` letters into the mail option bit field
 *
 * @param[out] alpp receives the message naming an unknown letter
 * @param mail_str the letters the user wrote
 * @param prog_number the calling program, since not every client accepts every letter
 * @return the mail option bit field
 */
int sge_parse_mail_options(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *mail_str, uint32_t prog_number) {
   DENTER(TOP_LAYER);

   int i, j;
   int mail_opt = 0;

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
