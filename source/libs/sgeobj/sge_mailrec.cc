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

#include <cstring>
#include <string>
#include <vector>

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_Bits.h"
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
#include "msg_sgeobjlib.h"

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
 * @see #ocs_mailrec_append
 */
std::pair<int, ocs::tom::ListPtr<ocs::tom::MR>> mailrec_parse(const char *mail_str) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::MR> list;
   const int ret = mailrec_parse_into(list, mail_str);
   DRETURN(std::make_pair(ret, std::move(list)));
}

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
ocs_mailrec_verify_recipient(const char *user, const char *host,
                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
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
 * @param mail_list the mail recipients (MR, JB_mail_list or AR_mail_list), may be an empty handle
 * @param answer_list answer list to pass back the error message
 * @return true if all recipients are acceptable, false with the error in @p answer_list otherwise
 *
 * @note MT-NOTE: ocs_mailrec_verify_list() is MT safe
 */
bool
ocs_mailrec_verify_list(const ocs::tom::ConstList<ocs::tom::MR> mail_list,
                        ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   for (const auto mail : mail_list) {
      if (!ocs_mailrec_verify_recipient(mail.get<MR_user>(), mail.get<MR_host>(), answer_list)) {
         DRETURN(false);
      }
   }
   DRETURN(true);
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
 * @brief Append the mail recipients as the text a user writes
 *
 * Appends "`user@host`,user,..." - the recipients joined with ",", `user` alone when the entry has no host. A
 * missing user is written as MSG_SMALLNULL. An empty handle appends MSG_NONE, an empty list appends nothing.
 * There is no length limit; neither the whole text nor a single address is cut.
 *
 * @param out the string to append to; its content is kept
 * @param head MR list, maybe an empty handle
 * @return @p out
 *
 * @see #mailrec_parse
 *
 * @note MT-NOTE: ocs_mailrec_append() is MT safe
 */
std::string &ocs_mailrec_append(std::string &out, const ocs::tom::ConstList<ocs::tom::MR> head) {
   if (!head) {
      out.append(MSG_NONE);
      return out;
   }

   bool comma_needed = false;
   for (const auto elem : head) {
      if (comma_needed) {
         out.push_back(',');
      }
      comma_needed = true;

      const char *const user = elem.get<MR_user>();
      out.append(user != nullptr ? user : MSG_SMALLNULL);
      if (const char *const host = elem.get<MR_host>(); host != nullptr) {
         out.push_back('@');
         out.append(host);
      }
   }
   return out;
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
         mail_opt = ocs::uti::set_bits(mail_opt, MAIL_AT_ABORT);
      } else if ((char) mail_str[j] == 'b') {
         mail_opt = ocs::uti::set_bits(mail_opt, MAIL_AT_BEGINNING);
      } else if ((char) mail_str[j] == 'e') {
         mail_opt = ocs::uti::set_bits(mail_opt, MAIL_AT_EXIT);
      } else if ((char) mail_str[j] == 'n') {
         mail_opt = ocs::uti::set_bits(mail_opt, NO_MAIL);
      } else if ((char) mail_str[j] == 's') {
         if (prog_number == QRSUB) {
            answer_list_add_sprintf(alpp, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                   MSG_PARSE_XOPTIONMUSTHAVEARGUMENT_S, "-m");
            DRETURN(0);
         }
         mail_opt = ocs::uti::set_bits(mail_opt, MAIL_AT_SUSPENSION);
      } else {
         DRETURN(0);
      }
   }

   DRETURN(mail_opt);
}
