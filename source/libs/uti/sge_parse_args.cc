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
 * @brief Split a command line string into an argument vector
 */

#include <cctype>
#include <string>
#include <vector>

#include "uti/ocs_Tokenizer.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_log.h"

/** @brief Count the arguments a string would split into
 *
 * Counts without building the vector. The count is an estimate and may differ
 * from what #sge_parse_args returns (quotes are not parsed); its callers only
 * trace it and test it for zero.
 *
 * @param args the argument string
 * @return the number of arguments @p args contains
 *
 * @note MT-NOTE: sge_quick_count_num_args() is MT safe
 */
int sge_quick_count_num_args(const char *args) {
   DENTER(TOP_LAYER);
   int num_args = 0;
   for ([[maybe_unused]] const std::string_view s : ocs::uti::Tokens(args, " \t")) {
      num_args++;
   }

   DRETURN(num_args);
}


/**
 * @brief Split a command line string into an argument vector
 *
 * Splits at whitespace, honouring single and double quotes so a quoted section
 * stays one argument; the quotes are removed. Leading whitespace yields an empty
 * first argument, an empty @p args one empty argument.
 *
 * @param args the argument string to split, nullptr gives no argument
 * @return the arguments
 */
std::vector<std::string> sge_parse_args(const char *args) {
   DENTER(TOP_LAYER);

   std::vector<std::string> pargs;
   if (args == nullptr) {
      DRETURN(pargs);
   }

   const char *s = args;
   std::string current;
   bool finished = false;

   while (!finished) {
      if (*s == '"' || *s == '\'') {      /* copy quoted arguments */
         const char quote = *s++;          /* without quotes */
         while (*s && *s != quote) {
            current += *s++;
         }
         if (*s == quote) {
            s++;
         }
      }

      if (*s == '\0') {
         finished = true;                 /* line end ? */
      }

      if (finished || isspace(*s)) {      /* found delimiter or line end */
         pargs.push_back(std::move(current));   /* assign argument */
         current.clear();
         if (!finished) {
            while (isspace(*(++s)));      /* skip any number whitespace */
         }
         if (*s == '\0') {
            finished = true;
         }
      } else {
         current += *s++;                 /* copy one character */
      }
   }

   DRETURN(pargs);
}

/**
 * @brief Parses a command line with quoted arguments
 *
 * Parses a command line with quoted arguments and appends the single
 * arguments to @p args. This function recognizes the quotes <tt>&quot;</tt>
 * and <tt>'</tt>. It cannot handle escaped quotes, see the last example.
 * A closing quote ends an argument even if no whitespace follows it, an
 * opening quote inside an unquoted argument is kept as an ordinary character.
 *
 * @code
 * command line: foo "bar trala 'hey hu'"
 * args:
 * + foo
 * + bar trala 'hey hu'
 *
 * command line: 'foo bar' trala "hey" hu
 * args:
 * + foo bar
 * + trala
 * + hey
 * + hu
 *
 * command line: foo "bar trala '"hey hu'
 * args:
 * + foo
 * + bar trala '
 * + hey
 * + hu'
 *
 * command line: "foo \"bar huhu\" trala" hey
 * args:
 * + foo \
 * + bar
 * + huhu\"
 * + trala"
 * + hey
 * @endcode
 *
 * An unterminated quote ends the parse: the command line
 * <tt>foo &quot;bar trala hey hu</tt> yields the single argument
 * <tt>foo</tt> and the return value 1.
 *
 * @param command the command line to be parsed, it is not modified; nullptr is treated like an empty command line
 * @param args receives the arguments, appended at the end. In case of error, it contains all arguments up to, but
 *             not including, the one with the missing closing quote
 *
 * @return 0 on success, 1 on an unterminated double quote, 2 on an
 *         unterminated single quote
 *
 * @note MT-NOTE: parse_quoted_command_line() is MT safe
 */
int parse_quoted_command_line(const char *const command, std::vector<std::string> &args) {
   if (command == nullptr) {
      return 0;
   }

   const char *p_cur_char = command;
   while (*p_cur_char != '\0') {
      // skip leading whitespace
      while (isspace(static_cast<unsigned char>(*p_cur_char))) {
         p_cur_char++;
      }

      if (*p_cur_char == '"' || *p_cur_char == '\'') {
         // quoted argument: it ends at the matching closing quote
         const char quote = *p_cur_char++;
         const char *p_cur_arg = p_cur_char;
         while (*p_cur_char != '\0' && *p_cur_char != quote) {
            p_cur_char++;
         }
         if (*p_cur_char == '\0') {
            // the closing quote is missing
            return quote == '\'' ? 2 : 1;
         }
         args.emplace_back(p_cur_arg, p_cur_char);
         // skip the closing quote
         p_cur_char++;
      } else if (*p_cur_char != '\0') {
         // unquoted argument: it ends at the next whitespace or at the end of the line
         const char *p_cur_arg = p_cur_char;
         while (*p_cur_char != '\0' && !isspace(static_cast<unsigned char>(*p_cur_char))) {
            p_cur_char++;
         }
         args.emplace_back(p_cur_arg, p_cur_char);
         // skip the terminating whitespace
         if (*p_cur_char != '\0') {
            p_cur_char++;
         }
      }
   }
   return 0;
}

/**
 * @brief Creates an argument vector from a list of arguments
 *
 * Creates an argument vector out of @p args, like you get it in the main()
 * function. The strings are not copied, the elements of the argument vector
 * point into the buffers of the strings in @p args, so @p args must neither be
 * changed nor destroyed while the argument vector is in use. @p args is taken
 * by non-const reference because <tt>execv()</tt> and its siblings want
 * <tt>char *const argv[]</tt>: the elements are taken from
 * <tt>std::string::data()</tt>, no cast is needed.
 *
 * @code
 * std::vector<std::string> args;
 * parse_quoted_command_line("foo bla \"trala\"", args);
 * auto argv = convert_arg_list_to_vector(args);
 * execvp(argv[0], argv.data());
 * @endcode
 *
 * @param args the arguments; they have to outlive the returned vector
 *
 * @return the argument vector, terminated by a nullptr element, so its size is the number of arguments plus one
 *
 * @note MT-NOTE: convert_arg_list_to_vector() is MT safe
 */
std::vector<char *> convert_arg_list_to_vector(std::vector<std::string> &args) {
   std::vector<char *> argv;
   argv.reserve(args.size() + 1);
   for (auto &arg : args) {
      argv.push_back(arg.data());
   }
   argv.push_back(nullptr);
   return argv;
}
