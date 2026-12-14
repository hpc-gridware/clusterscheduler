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
 * @brief infotext - print a localised message from the message catalogue
 *
 * Lets the shell scripts of the installation emit translated text instead of
 * hard-coding English.
 */


/* Interactive formatted localized text*/
/* __          _          _        ____*/
/* -> infotext binary */
#include <unistd.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include "uti/ocs_parse_number.h"
#include "uti/sge_io.h"
#include "uti/sge_language.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_Version.h"

#include "msg_utilbin.h"
#include <cinttypes>

/** @brief The switches one `infotext` call was given */
typedef struct sge_infotext_opt {
      int e;     ///< print to stderr
      int n;     ///< no new line
      int u;     ///< underline output
      const char* D;   ///< dash string
      int S;     ///< nr of spaces
      const char* yes; ///< yes parameter for -ask
      const char* no;  ///< no parameter for -ask
      const char* def; ///< default parameter for -ask
      int log; ///< file logging on/off
   } sge_infotext_options;




static void  sge_infotext_welcome();
static void  sge_infotext_raw(const char *format_string);
static void  sge_infotext_usage();
static int   sge_infotext_get_nr_of_substrings(const char* buffer, const char* substring);
#if defined(SOLARISAMD64) || __GNUC__ >= 3 || defined(NETBSD)
static const std::string &sge_infotext_string_replace(std::string &buf, const char *arg, const char *what,
                                                      const char *with, int only_first);
#endif
static bool  sge_infotext_string_input_parsing(std::string &buf, const char *string);
static const std::string &sge_infotext_string_output_parsing(std::string &buf, const char *string);
static void  sge_infotext_print_line(const sge_infotext_options *options, const std::string &line);
static void  sge_infotext_format_output(const std::string &dash_buf, sge_infotext_options *options, const char *text);
static const std::string &sge_infotext_get_next_word(std::string &buf, const char *text);
static void  sge_infotext_build_dash(std::string &dash_buf, const sge_infotext_options *options);
static const std::string &sge_infotext_build_test_msgstr(std::string &buffer, const char *text);
static const std::string &sge_infotext_make_line_break(std::string &buffer, const char *text);
static int   sge_infotext_all_spaces(const char *text);
int main(int argc, char *argv[]);

/**
 * @brief Check whether a text holds anything but blanks
 *
 * The name is misleading: the result is 1 when the text is NOT all blanks.
 *
 * @param text the text; nullptr counts as all blanks
 * @return 1 when @p text holds a character other than a blank, 0 otherwise
 */
static int   sge_infotext_all_spaces(const char *text) {
   size_t i;
   int back = 0;
   if (text != nullptr) {
      for(i=0;i<strlen(text);i++) {
         if(text[i] != ' ') {
            back = 1;
            break;
         }
      }
   }
   return back;
}


/**
 * @brief Quote a text as a po file string, broken into lines
 *
 * A line is broken after a literal "\n" (backslash and n) and at a blank after 80 characters; every line is
 * enclosed in double quotes.
 *
 * @param buffer receives the quoted text; it is replaced
 * @param text the text to quote
 * @return @p buffer
 */
static const std::string &sge_infotext_make_line_break(std::string &buffer, const char *text) {
   DENTER(TOP_LAYER);

   size_t h;
   int line;

   buffer.assign("\"");

   DPRINTF("text = <%s>\n", text);

   line = 0;
   for (h=0; h < strlen(text) ; h++) {
      
      if (h>=2) {
         if ( text [h-2] == '\\' && text[h-1] == 'n'  ) {
             line = 0;
             buffer.append("\"\n\"");
         }
      }

      if ((line > 80 && text[h] == ' ') ) {
         line = 0;
         buffer.append("\"\n\"");
      }

      buffer.push_back(text[h]);
      DPRINTF("<%s>\n", buffer.c_str());
      DPRINTF("text[%zu] = %c\n", h, text[h]);
      line++;
   }
   buffer.push_back('"');
   
   DRETURN(buffer);

}


/**
 * @brief Build the msgstr of a po file entry for test purposes
 *
 * Every character but '%', '\\' and a blank, and not following a '%' or a '\\', is followed by a dot, so a
 * test translation is visibly different from the original and still a valid format.
 *
 * @param buffer receives the test text; it is replaced
 * @param text the original text
 * @return @p buffer
 */
static const std::string &sge_infotext_build_test_msgstr(std::string &buffer, const char *text) {
   size_t h;

   buffer.clear();
   for (h=0; h < strlen(text) ; h++) {
      buffer.push_back(text[h]);
      if (text[h] != '%'  &&
          text[h] != '\\' ) {
          if (h>0) {
             if ( text[h-1] == '\\' ) {
                continue;
             }
             if ( text[h-1] == '%' ) {
                continue;
             }

          }
          if (text[h] != ' ') {
             buffer.push_back('.');
          }
      }
   }
   return buffer;
}

/**
 * @brief Build the indentation printed in front of the first line: blanks and the localized dash sign
 *
 * @param dash_buf receives the indentation; it is replaced
 * @param options the output options; the number of blanks and the dash sign are used
 */
static void sge_infotext_build_dash(std::string &dash_buf, const sge_infotext_options *options) {
   dash_buf.assign(options->S > 0 ? static_cast<size_t>(options->S) : 0, ' ');
   if (strlen(options->D) > 0) {
      dash_buf.append(_SGE_GETTEXT__(options->D));
      dash_buf.push_back(' ');
   }
}



/**
 * @brief Get the next word of a text, the way the output formatter splits it
 *
 * More than one leading blank gives a word of one blank less than there are (all of them if the text is
 * nothing but blanks). Otherwise one leading blank is skipped, and the word ends before the next blank that
 * is followed by more than blanks, or after a new line.
 *
 * @param buf receives the word; it is replaced and must not hold @p text
 * @param text the text to take the word from
 * @return @p buf; empty at the end of @p text
 */
static const std::string &sge_infotext_get_next_word(std::string &buf, const char *text) {
   std::string_view p1{text};

   size_t nr_spaces = p1.find_first_not_of(' ');
   if (nr_spaces == std::string_view::npos) {
      nr_spaces = p1.size();
   }
   if (nr_spaces > 1) {
      if (nr_spaces == p1.size()) {
         // nothing but blanks: the whole text
         buf.assign(p1);
      } else {
         buf.assign(nr_spaces - 1, ' ');
      }
      return buf;
   }

   if (nr_spaces == 1) {
      p1.remove_prefix(1);
   }

   for (size_t i = 0; i < p1.size(); i++) {
      if (p1[i] == ' ') {
         // a blank ends the word unless only blanks follow
         if (p1.find_first_not_of(' ', i) != std::string_view::npos) {
            p1 = p1.substr(0, i);
         }
         break;
      }
      if (p1[i] == '\n') {
         p1 = p1.substr(0, i + 1);
         break;
      }
   }
   buf.assign(p1);
   return buf;
}

/**
 * @brief Print a text wrapped at the maximum column, with the indentation and dashes of the options
 *
 * The maximum column comes from `SGE_INFOTEXT_MAX_COLUMN`, 79 if it is not set or no number (strict since
 * CS-3438).
 *
 * @param dash_buf the indentation of the first line; continued lines are indented by as many blanks
 * @param options the output options; the new-line option is used and reset
 * @param text the text to print
 */
static void  sge_infotext_format_output(const std::string &dash_buf, sge_infotext_options *options, const char *text) {
   DENTER(TOP_LAYER);

   size_t max_column = 79;
   int nr_word = 0;
   std::string tmp_buf;
   
   const int new_line_opt = options->n;

   bool done;


   DPRINTF("format 1\n");
   options->n = 0;

   const char *column_var = getenv("SGE_INFOTEXT_MAX_COLUMN");
   // strict (CS-3438): a value that is no number keeps the default width, atoi() made it 0
   if (column_var != nullptr && !ocs::uti::parse_number(column_var, max_column)) {
      DPRINTF("SGE_INFOTEXT_MAX_COLUMN \"%s\" is no number, the default is used\n", column_var);
   }

   const char *tp = text;
   std::string line{dash_buf};
   const std::string dash(line.size(), ' ');
   nr_word = 0;
   DPRINTF("while\n");

   done = false;
   while (!done) {
      int new_line_buffer;

      // next_word refers to tmp_buf, which the next call of sge_infotext_get_next_word() overwrites
      const std::string *next_word = &sge_infotext_get_next_word(tmp_buf, tp);
      if (next_word->empty()) {
         if (nr_word != 0) {
            options->n = new_line_opt;
            sge_infotext_print_line(options, line);
         }
         nr_word = 0;
         done = true;
         break;
      }

      
      if(nr_word != 0 ) {
         if (sge_infotext_all_spaces(next_word->c_str()) != 0 ) {
            line.push_back(' ');
         }
      }
      
      line.append(*next_word);
      nr_word++;
      // the word is a part of tp, so it is found
      tp = strstr(tp, next_word->c_str()) + next_word->size();
      

      if (line.size() > max_column || line.find('\n') != std::string::npos) {
#if 0
/*      
         uncomment this code if a word break should be done
         ==================================================
*/
         std::string line2;
         for(size_t z=0;z < line.size();z++) {
            line2.push_back(line[z]);
            if (line2.size() >= max_column ) {
               sge_infotext_print_line(options,line2);
               line2 = dash;
            } 
         }
         if (!line2.empty()) {
            sge_infotext_print_line(options,line2);
         }
#endif

#if 1
         /*  this will do no word break */ 
         /*  ========================== */
         new_line_buffer = options->n;
         next_word = &sge_infotext_get_next_word(tmp_buf, tp);
         if (next_word->empty()) {
             options->n = 0;
         } else {
             options->n = 1;
         }
         sge_infotext_print_line(options, line);
         options->n = new_line_buffer;
#endif

         nr_word = 0;
         line = dash;
      } else {
         next_word = &sge_infotext_get_next_word(tmp_buf, tp);
         if (next_word->empty()) {
            options->n = new_line_opt;
            sge_infotext_print_line(options, line);
            nr_word = 0;
            done = true;
            break;
         }
         if (line.size() + next_word->size() + 1 > max_column &&
            nr_word != 0) {
            sge_infotext_print_line(options, line);
            nr_word = 0;
            line = dash;
         }      
      }
   }

   options->n = new_line_opt;
   /* Ugly, but needed for remote invocation with -wait or -ask options */
   fflush((options->e == 1) ? stderr : stdout); 
   DRETURN_VOID;
}


/**
 * @brief Print one output line, followed by a new line and an underline as the options ask for
 *
 * Nothing is printed when `SGE_NOMSG` is set, unless the log option is given, and when the log option is
 * given but `SGE_NOMSG` is not set.
 *
 * @param options the output options: stderr, no new line, underline and log
 * @param line the line to print
 */
static void  sge_infotext_print_line(const sge_infotext_options *options, const std::string &line) {
   size_t i;
   FILE* output;
   size_t line_length;
   size_t lc;

   line_length = 0;
   lc = 0;
   
   for(i=0;i<line.size();i++) {
      lc++;
      if (line[i] == '\n') {
         lc=0;
      }
      if(line_length < lc) {
          line_length=lc;
      }
   }


/*   line_length = number of wide characters of line; */

   /* output */
   output=stdout;  
   if (options->e == 1) {
      output=stderr;
   }

   if ((getenv("SGE_NOMSG") != nullptr && options->log == 1) || (getenv("SGE_NOMSG") == nullptr && options->log == 0)) {
      fprintf(output,"%s",line.c_str());
      if (options->n != 1 && line_length > 0 ) {
         fprintf(output,"\n");
      }

      if (options->u == 1 && line_length > 0) {
         if (options->n == 1) {
            fprintf(output,"\n");
         }
         for(i=0;i<line_length;i++) {
            fprintf(output,SGE_INFOTEXT_UNDERLINE);
         }
         if (options->n != 1) {
            fprintf(output,"\n");
         }
      }
   }
}


/**
 * @brief Turn the escape sequences "\n", "\"", "\r" and "\t" of a command line argument into their characters
 *
 * The last character of @p string is dropped when it directly follows such an escape sequence; this is
 * how it has always been.
 *
 * @param string_buffer receives the parsed text; it is replaced, and left untouched for a nullptr @p string
 * @param string the text to parse
 * @return false if @p string is nullptr, true otherwise
 */
static bool sge_infotext_string_input_parsing(std::string &string_buffer, const char *string) {
    const char* h1 = nullptr;
    const char* h2 = nullptr;
    int special_sign = 0;

    if (string == nullptr) {
       return false;
    }
    string_buffer.clear();
    if (strlen(string) == 0) {
       return true;
    }

    h1 = string;
    h2 = h1;
    h2++;
    while (*h1 != 0 && *h2 != 0) {
        special_sign = 0;
        if (*h1 == '\\' && *h2 == 'n') {
           string_buffer.push_back('\n');
           special_sign = 1;
        } 
        if (*h1 == '\\' && *h2 == '\"') {
           string_buffer.push_back('\"');
           special_sign = 1;
        } 
        if (*h1 == '\\' && *h2 == 'r') {
           string_buffer.push_back('\r');
           special_sign = 1;
        } 
        if (*h1 == '\\' && *h2 == 't') {
           string_buffer.push_back('\t');
           special_sign = 1;
        } 
        if (special_sign == 1) {
           h1++;
           h2++;
           if (*h1 == 0 || *h2 == 0) {
              break;
           }
           h1++;
           h2++;
           continue;
        }
        string_buffer.push_back(*h1);
        h1++;
        h2++;
    }
    if (special_sign != 1 && *h1 != 0) {
       string_buffer.push_back(*h1);
    }
    return true;
}

/**
 * @brief Escape a text for a po file string: a new line becomes "\n", a double quote "\""
 *
 * @param string_buffer receives the escaped text; it is replaced and must not hold @p string
 * @param string the text to escape
 * @return @p string_buffer
 */
static const std::string &sge_infotext_string_output_parsing(std::string &string_buffer, const char *string) {
    string_buffer.clear();
    for (const char *h1 = string; *h1 != 0; h1++) {
/*       if (*h1 == '\\') {
          string_buffer.append("\\\\");
          continue;
       } 
*/
       if (*h1 == '\n') {
          string_buffer.append("\\n");
          continue;
       } 
       if (*h1 == '\"') {
          string_buffer.append("\\\"");
          continue;
       } 
       string_buffer.push_back(*h1);
    }

    return string_buffer;
}


#if defined(SOLARISAMD64) || __GNUC__ >= 3 || defined(NETBSD)
/**
 * @brief Replace the first or every occurrence of a text in a string
 *
 * @param tmp_buf receives the result; it is replaced and must not hold @p arg
 * @param arg the string to replace in
 * @param what the text to replace; must not be empty
 * @param with the replacement
 * @param only_first 1 replaces the first occurrence only, any other value every occurrence
 * @return @p tmp_buf
 */
static const std::string &sge_infotext_string_replace(std::string &tmp_buf, const char *arg, const char *what,
                                                      const char *with, int only_first) {
   const std::string_view source{arg};
   const size_t what_length = strlen(what);

   size_t pos = source.find(what);
   if (pos == std::string_view::npos) {
      tmp_buf.assign(source);
      return tmp_buf;
   }
   tmp_buf.clear();
   size_t start = 0;
   while (pos != std::string_view::npos) {
      tmp_buf.append(source.substr(start, pos - start));
      tmp_buf.append(with);
      start = pos + what_length;
      if (only_first == 1) {
         break;
      } 

      pos = source.find(what, start);
   }
   tmp_buf.append(source.substr(start));
   return tmp_buf;
}
#endif

static int sge_infotext_get_nr_of_substrings(const char* buffer, const char* substring) {
   const char* p1 = nullptr;
   const char* buf = nullptr;
   int nr = 0;

   buf = buffer;
   p1 = strstr(buf, substring);
   while (p1 != nullptr) {
      buf = ++p1;
      p1 = strstr(buf, substring);
      nr++;
   }
   return nr;
}
 


static void sge_infotext_welcome() {

   const char* user = nullptr;
   user = getenv("USER");
   if (user == nullptr) {
      user = "(no USER environment variable set)";
   }
   
   printf("\nno l10n:\n");
   printf(SGE_INFOTEXT_TESTSTRING_S, user);
   printf("\n\nl10n:\n");
   printf(_SGE_GETTEXT__((char*)_(SGE_INFOTEXT_TESTSTRING_S)), user);
   printf("\n");

}

/**
 * @brief Print the localized form of a format string, without inserting arguments (`-raw`)
 *
 * @param format_string the format string, with escape sequences as for sge_infotext_string_input_parsing();
 *                      nullptr prints nothing
 */
static void sge_infotext_raw(const char *format_string) {
   std::string tmp_buf;

   if (sge_infotext_string_input_parsing(tmp_buf, format_string)) {
      printf("%s", _SGE_GETTEXT__(_(tmp_buf.c_str())));
   }
}


static void sge_infotext_usage() {
   printf("Version: %s\n", ocs::Version::get_version_string().c_str());
   printf("usage:\n");
   printf("infotext -help    : show help\n");
   printf("infotext -test    : test localization\n");
   printf("infotext -raw     : return localized format string\n");
   printf("infotext -__eoc__ : stop option parsing");
   printf("infotext -message : print empty po file string\n");
   printf("infotext -message-space : print po file string for test purposes\n");
   printf("infotext [-enu] [-D STRING] [-S COUNT] FORMAT_STRING ARGUMENTS\n\n");
   printf("FORMAT_STRING - printf format string\n");
   printf("ARGUMENTS     - printf arguments\n\n");
   printf("options:\n");   
   printf("  e - print to stderr\n");
   printf("  n - no new line\n");
   printf("  u - underline output\n");
   printf("  D - dash sign, e.g. -D \"->\"\n"); 
   printf("  S - nr of spaces, e.g. -S \"5\"\n\n");
   printf("infotext [-log] [-auto 0|1|true|false] [-wait] [-ask YES NO] [-def YES|NO]\n");
   printf("         FORMAT_STRING ARGUMENTS\n\n");
   printf("YES - user answer for exit status 0, e.g. -ask \"y\"\n");
   printf("NO  - user answer for exit status 1, e.g. -ask \"n\"\n\n");
   printf("options:\n");  
   printf("  auto - switch auto off/on [0|false/1|true], this will don't ask or wait,\n");
   printf("         just use default\n");
   printf("  wait - wait for return key\n");
   printf("  ask  - wait for user input\n");
   printf("  def  - default answer when user is just pressing RETURN\n\n");
   printf("  log  - write output to log, if SGE_NOMSG is set\n");
   printf("used environment variables:\n");
   printf("SGE_INFOTEXT_MAX_COLUMN - column for word break (default 79)\n");
}


/**
 * @brief Print a localized message, or ask a question and wait for the answer
 *
 * With -ask or -wait the answer is read from stdin with ocs_read_raw_line() (CS-3409): it can have any
 * length, and an empty line is the default answer as before. Before, an answer longer than 2046 characters
 * was split, and its rest was taken for the next answer.
 *
 * -raw without a format string is a syntax error (CS-3543); it printed the program name before.
 *
 * @param argc argument count
 * @param argv argument vector, see the usage
 * @return 0 for the yes answer or when nothing was asked, 1 for the no answer, 2 at the end of stdin, 10 on a
 *         syntax error or with -help
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "sge_infotext");

   int no_options = 0;
   int ret_val = 0;
   int show_help = 0;
   int do_test = 0;
   int do_raw = 0;
   int do_message = 0;
   int do_message_space = 0;
   int do_ask = 0;
   int do_wait = 0;
   int do_auto = 0;
   int auto_option_used = 0;
   int do_def = 0;
   int args_ok = 1;
   int i = 0;
   int last_option = 0;
   int arg_start = 0;   
   int max_args = 0;
   int string_arguments = 0;
   int first_arg = 0;
   int real_args = 0;
   sge_infotext_options options;
   std::string buffer;
   std::string buffer2;
   std::string sge_infotext_dash_buffer;
   std::string tmp_buf;

#ifdef __SGE_COMPILE_WITH_GETTEXT__  
   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */
  
      
   options.e = 0;
   options.n = 0;
   options.u = 0;
   options.D = "";
   options.S = 0;
   options.no = "";
   options.yes = "";
   options.def = "";
   options.log = 0;

   for(i=1; i< argc; i++) {
      char* arg = argv[i];
      if (arg[0] == '-' && arg_start == 0 && no_options == 0) {
         int o_start = 0;
         char* option = nullptr;
         int h;
         int opt_length; 

         /* option */
         while( arg[o_start++] == '-' );
         option = &arg[--o_start];
         last_option = o_start;
         if ( strcmp(option,"help") == 0) {
            show_help = 1;
            break;
         }
         if ( strcmp(option,"test") == 0) {
            do_test = 1;
            break;
         }
         if ( strcmp(option,"log") == 0) {
            options.log = 1;
            continue;
         }

         if ( strcmp(option,"__eoc__") == 0) {
            no_options = 1;
            continue;
         }

         if ( strcmp(option,"raw") == 0) {
            do_raw = 1;
            continue;
         }

         if ( strcmp(option,"message") == 0) {
            do_message = 1;
            continue;
         }
         if ( strcmp(option,"message-space") == 0) {
            do_message_space = 1;
            do_message = 1;
            continue;
         }
         if (strcmp(option,"wait") == 0) {
            do_wait = 1;
            continue;
         }
         if (strcmp(option,"auto") == 0) {
            do_auto = 1;
            auto_option_used=1;
            if ( (i+1) < argc) {
               i++;
               if (strcmp(argv[i], "false") == 0) {
                  do_auto = 0;
                  continue;
               } 
               if (strcmp(argv[i], "true") == 0) {
                  continue;
               } 

               // strict (CS-3438): only a number other than 0 keeps auto mode, any other word switches it off as
               // before; "1x" was 1
               if (int value = 0; !ocs::uti::parse_number(argv[i], value) || value == 0) {
                  do_auto = 0;
                  continue;
               }
            } else {
               printf("no complete -auto option argument\n");
               args_ok = 0;
            }
            continue;
         }

         if ( strcmp(option,"ask") == 0) {
            do_ask = 1;
            if ( (i+2) < argc) {
               i++;
               options.yes = argv[i];
               i++;
               options.no  = argv[i];
            } else {
               printf("no complete -ask option arguments\n");
               args_ok = 0;
            }
            continue;
         }
         if ( strcmp(option,"def") == 0) {
            do_def = 1;
            if ( (i+1) < argc) {
               i++;
               options.def = argv[i];
            } else {
               printf("no complete -def option argument\n");
               args_ok = 0;
            }
            continue;
         }



         opt_length = strlen(option);
         for(h=0;h<opt_length;h++) {
            if ( option[h] == 'e' ) {
               options.e=1;
               continue;
            }
            if ( option[h] == 'n' ) {
               options.n=1;
               continue;
            } 
            if ( option[h] == 'u' ) {
               options.u=1;
               continue;
            } 
            if ( option[h] == 'D' ) {
               if ( (i+1) < argc) {
                  i++;
                  options.D = argv[i];
               } else {
                  printf("no -D option argument\n");
                  args_ok = 0;
               }
               continue;
            }
            if ( option[h] == 'S' ) {
               if ( (i+1) < argc) {
                  i++;
                  // strict (CS-3438): the argument must be a number, atoi() made "x" 0
                  if (!ocs::uti::parse_number(argv[i], options.S)) {
                     printf("-S option argument \"%s\" is no number\n", argv[i]);
                     args_ok = 0;
                  }
               } else {
                  printf("no -S option argument\n");
                  args_ok = 0;
               }
               continue;
            }
            printf("unknown option \"-%c\"\n",option[h] );
            args_ok = 0;
         }

         
      } else {
         /* argument */
         arg_start = i;
         break;
      }
   }
   if (show_help == 1) {
      sge_infotext_usage();
      exit(10); 
   }

   if (do_test == 1) {
      sge_infotext_welcome();
      exit(0);
   }
   if (do_raw == 1) {
      // without a format string arg_start is still 0, and argv[0] was printed
      if (arg_start == 0) {
         printf("no format string\n");
         printf("syntax error! Type infotext -help for usage!\n");
         exit(10);
      }
      sge_infotext_raw(argv[arg_start]);
      exit(0);
   }

   if (arg_start <= last_option && do_message == 0) {
      printf("no format string\n");
      args_ok = 0;
   }
   if (auto_option_used == 1 && do_def == 0 && do_ask == 1) {
      printf("used -auto -ask options without -def option\n");
      args_ok = 0;
   }   

   if (do_ask == 1 && do_wait == 1) {
      printf("used -wait with -ask option\n");
      args_ok = 0;
   } 

   DPRINTF("pass 1\n");
   /* first pass - get number of %s arguments */
   buffer.clear();
   max_args = argc - arg_start;
   for(i=arg_start; i < (arg_start + max_args) ; i++) {
      const char* arg = argv[i];
      buffer.append(arg);
      string_arguments = sge_infotext_get_nr_of_substrings(buffer.c_str(),"%s");
   }

   if (args_ok != 1) {
      printf("syntax error! Type infotext -help for usage!\n");
      /* sge_infotext_usage(); */
      exit(10);
   }

   DPRINTF("pass 2\n");

   /* second pass - get format string */
   buffer.clear();

   // pass 1 counts the %s of the arguments joined without a blank, so "%" "s" is one there, but not in the format
   // joined here with a blank: the loop ends with the last argument (CS-3543), it read past argv before
   for(i=arg_start; i < argc && sge_infotext_get_nr_of_substrings(buffer.c_str(),"%s") < string_arguments ; i++) {
      const char* arg = argv[i];
      if (i > arg_start) {
         if (arg[0] != ' ') {
            buffer.push_back(' ');
         }
      }
      // a nullptr argument appends nothing
      if (sge_infotext_string_input_parsing(tmp_buf, arg)) {
         buffer.append(tmp_buf);
      }
   }
   first_arg = i;
   if (i == argc) {
      // all arguments went into the format string, there is none left to insert
      string_arguments = std::min(string_arguments, sge_infotext_get_nr_of_substrings(buffer.c_str(), "%s"));
   }
   real_args = 0;
   for(i=first_arg; i < argc ; i++) {
      /* printf("args[%d] is: \"%s\"\n",i,argv[i]); */
      real_args++;
   }

   if (real_args < string_arguments) {
      printf("infotext: too few arguments\n");
      exit(10);
   }

   /* if we have to much args add the rest to the string buffer */
   while(real_args > string_arguments) {
      const char* arg = argv[first_arg];

      // no blank is put between the arguments here (it once was)
      if (sge_infotext_string_input_parsing(tmp_buf, arg)) {
         buffer.append(tmp_buf);
      }
      first_arg++;
      real_args--;
   }

   DPRINTF("pass 3\n");
   /* 3rd pass - localize format string */
   if (do_message == 1) {
      std::string help_buf;
      std::string help_buf2;

      if (strlen(options.D) > 0) {
         DPRINTF("strlen(options.D) > 0\n");
         printf("#\n# This is a (dash) sign, used for enumerations\n");
         printf("msgid \"\"\n%s\n", sge_infotext_make_line_break(help_buf2, options.D).c_str());
         if (do_message_space == 0) {
            DPRINTF("do_message_space == 0\n");
            printf("msgstr \"\"\n\n");
         } else {
            DPRINTF("do_message_space == 1\n");
            sge_infotext_build_test_msgstr(help_buf, options.D);
            printf("msgstr %s\n\n",
                   sge_infotext_make_line_break(help_buf2, help_buf.c_str()).c_str());  
         }
      }

      if (strlen(options.yes) > 0) {
        DPRINTF("strlen(options.yes) > 0\n");
         printf("# This is used as shortcut for yes\n");
         printf("msgid \"\"\n%s\n", sge_infotext_make_line_break(help_buf2, options.yes).c_str());
         if(do_message_space == 0) {
            DPRINTF("do_message_space == 0\n");
            printf("msgstr \"\"\n\n");
         } else {
            DPRINTF("do_message_space == 1\n");
            sge_infotext_build_test_msgstr(help_buf, options.yes);
            printf("msgstr %s\n\n",
                   sge_infotext_make_line_break(help_buf2, help_buf.c_str()).c_str());
         }
      }
      if (strlen(options.no) > 0) {
         DPRINTF("strlen(options.no) > 0\n");
         printf("# This is used as shortcut for no\n");
         printf("msgid \"\"\n%s\n", sge_infotext_make_line_break(help_buf2, options.no).c_str());
         if(do_message_space == 0) {
            DPRINTF("do_message_space == 0\n");
            printf("msgstr \"\"\n\n");
         } else {
            DPRINTF("do_message_space == 1\n");
            sge_infotext_build_test_msgstr(help_buf, options.no);
            printf("msgstr %s\n\n",
                   sge_infotext_make_line_break(help_buf2, help_buf.c_str()).c_str());
         }
      }
      if (strlen(options.def) > 0) {
         DPRINTF("strlen(options.def) > 0\n");
         printf("# This is shortcut default value\n");
         printf("msgid \"\"\n%s\n", sge_infotext_make_line_break(help_buf2, options.def).c_str());
         if(do_message_space == 0) {
            DPRINTF("do_message_space == 0\n");
            printf("msgstr \"\"\n\n");
         } else {
            DPRINTF("do_message_space == 1\n");
            sge_infotext_build_test_msgstr(help_buf, options.def);
            printf("msgstr %s\n\n",
               sge_infotext_make_line_break(help_buf2, help_buf.c_str()).c_str());
         }
      }

      DPRINTF("Here we are\n");

      printf("msgid \"\"\n%s\n", 
         sge_infotext_make_line_break(help_buf2,
            sge_infotext_string_output_parsing(tmp_buf, buffer.c_str()).c_str()).c_str());
      if(do_message_space == 0) { 
         printf("msgstr \"\"\n");
      } else {
         sge_infotext_build_test_msgstr(help_buf,
            sge_infotext_string_output_parsing(tmp_buf, buffer.c_str()).c_str());
         printf("msgstr %s\n\n", 
            sge_infotext_make_line_break(help_buf2, help_buf.c_str()).c_str());
      }
      printf("\n");

      exit(0);
   }
   if (const char *l10n = _SGE_GETTEXT__(buffer.c_str()); l10n != nullptr) {
      buffer2.assign(l10n);
   }
   DPRINTF("format string is: \"%s\"\n", buffer.c_str());
   DPRINTF("l10n string is: \"%s\"\n", buffer2.c_str());
   /* format output */
/*   printf("options: %d %d %d \"%s\" %d \"%s\" \"%s\" \"%s\"\n", options.e, options.n, options.u, options.D, options.S, options.yes , options.no ,options.def);
*/
  
   /* 4th pass - insert parameters */ 
   DPRINTF("pass 4\n");
   {
      if (real_args > 0) {
#if defined(SOLARISAMD64) || __GNUC__ >= 3 || defined(NETBSD)
      for(i=0;i<real_args;i++) {
/*      printf("argument[%d]: \"%s\"\n",i,argv[first_arg +i]); */
         buffer = sge_infotext_string_replace(tmp_buf, buffer2.c_str(), "%s", argv[first_arg + i], 1);
         buffer2 = buffer;
      }  
#else
      // passes argv as a va_list, which only works with some compilers; bounded since CS-3463
      char tbuf1[MAX_STRING_SIZE*4];
      vsnprintf(tbuf1, sizeof(tbuf1), buffer2.c_str(), &argv[first_arg] );
      buffer.assign(tbuf1);

   /*      for(i=0;i<real_args;i++) { 
            buffer = sge_infotext_string_replace(tmp_buf, buffer2.c_str(), "%s", argv[first_arg + i], 1);
            buffer2 = buffer;
         }  
   */
   /*      for(i=0;i<real_args;i++) { 
            printf("argument[%d]: \"%s\"\n",i,argv[first_arg +i]);
         }
   */
#endif
      } else {
         buffer = buffer2;
      }
   }

   /* output */
   DPRINTF("build_dash\n");
   sge_infotext_build_dash(sge_infotext_dash_buffer, &options);
   DPRINTF("output\n");
   if (do_ask != 1) {
      sge_infotext_format_output(sge_infotext_dash_buffer, &options, buffer.c_str());
   }

   ret_val = 0;
   if (do_ask == 1 || do_wait == 1 ) {
      // the answer as typed, any length; an empty line is the default answer (CS-3409)
      std::string input_buffer;
      int done = 0;
      while (done == 0) {
         if (do_wait != 1) {
            sge_infotext_format_output(sge_infotext_dash_buffer, &options, buffer.c_str());
         }
         if (do_auto == 0) {
            if (!ocs_read_raw_line(stdin, input_buffer)) {
               ret_val = 2;
               break;
            }
         } else {
            input_buffer = _SGE_GETTEXT__(options.def);
         }
         if (input_buffer.empty()) {
            if (do_wait == 1) {
               break;
            }
            input_buffer = _SGE_GETTEXT__(options.def);
         }

         if (input_buffer == _SGE_GETTEXT__(options.yes)) {
            ret_val = 0;
            done = 1;
         }
         if (input_buffer == _SGE_GETTEXT__(options.no)) {
            ret_val = 1;
            done = 1;
         }
         if (  (strcmp(options.yes,"") == 0) && 
               (strcmp(options.no ,"") == 0) ) {
            ret_val = 0;
            done = 1;
            input_buffer.clear();
            /* no default values given, return empty string */
         } 
 
         if (done != 1) {
            printf("\n");
            printf( SGE_INFOTEXT_ONLY_ALLOWED_SS , _SGE_GETTEXT__(options.yes), _SGE_GETTEXT__(options.no));
            printf("\n\n");
            if (do_auto != 0) {
               do_auto = 0;
            }
            sleep(1);
         }
      }
      printf("\n");
   }

   DRETURN(ret_val);
}
