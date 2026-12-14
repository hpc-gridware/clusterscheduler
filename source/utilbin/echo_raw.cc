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
 *   Copyright: 2008 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief echo_raw - `echo` that does not interpret its arguments
 *
 * Exists because the `echo` built into the various shells differs in how it
 * treats backslashes and leading dashes.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/types.h>
#include <sys/time.h>

#include <string>

/**
 * @brief Print all parameters separated by a blank, without interpreting "\<character>" sequences like \n
 *
 * This command can be used as a replacement for the bourne shell builtin
 * command echo and also /bin/echo
 *
 * A new line character is appended as last character. With `-e` the escape sequences are interpreted and no new
 * line is appended; the blank between two arguments is part of the output in this mode as well (CS-3543): it was
 * written before the rest of the output, so `echo_raw -e a b` printed " ab".
 *
 * @param argc the number of arguments
 * @param argv the arguments
 * @return 0; `-h` exits with 0 as well
 */
int main(int argc, char *argv[]) {
   int i = 1;
   int first = 1;
   int mode = 0;
   std::string output_buffer;
   
   if (argc >= 2 && strcmp(argv[1], "-e") == 0) {
      /* skip this argument and change the mode */
      mode = 1;
      i++;
   } else if (argc >= 2 && 
              (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
      /* show the usage and terminate */
      printf("usage: echo_raw [-h|-e] [arg] ...\n");
      printf("write arguments separated by blank and followed by new line to stdout\n");
      printf("\n");
      printf(" -h    show this help\n");
      printf(" -e    enable interpretation of backslash escapes\n");
      printf("       and skip new line character at the end\n");
      printf("       following sequences are recognized:\n");
      printf("        \\\\   backslash\n");
      printf("        \\a   alert (BEL)\n");
      printf("        \\b   backspace\n");
      printf("        \\f   form feed\n");
      printf("        \\n   new line\n");
      printf("        \\r   carriage return\n");
      printf("        \\t   horizontal tab\n");
      printf("        \\v   vertical tab\n");
      exit(0); 
   }

   while (i < argc) {
      if (!first) {
         output_buffer.push_back(' ');
      }
      if (mode == 0) {
         output_buffer.append(argv[i++]);
      } else {
         if (argv[i] != nullptr) {
            size_t length = strlen(argv[i]);
            size_t j = 0;

            while (j <= length) {
               char first = argv[i][j++];
            
               if (first == '\\') {
                  char second = argv[i][j];
                  char out;

                  switch (second) {
                     case '\\':
                        out = '\\';
                        break;
                     case 'a':
                        out = '\a';
                        break;
                     case 'b':
                        out = '\b';
                        break;
                     case 'n':
                        out = '\n';
                        break;
                     case 'f':
                        out = '\f';
                        break;
                     case 'r':
                        out = '\r';
                        break;
                     case 't':
                        out = '\t';
                        break;
                     case 'v':
                        out = '\v';
                        break;
                     default:
                        /*
                         * should not happen. we got an unknown escape sequence.
                         * we do the same bourne shell does: 
                         * print both characters - backlash now and the following
                         * character in the next loop.
                         */
                        j--;
                        out = first;
                  }
                  j++;
                  output_buffer.push_back(out);
               } else if (first != '\0') {
                  // the loop also reads the terminating NUL, which must not become part of the output
                  output_buffer.push_back(first);
               }
            }
            i++;
         }
      }
      first = 0;
   }
   if (mode == 0) {
      output_buffer.push_back('\n');
   }
   printf("%s", output_buffer.c_str());
   return 0;
}
