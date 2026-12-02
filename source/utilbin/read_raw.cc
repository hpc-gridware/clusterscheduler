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
 * @brief read_raw - copy standard input to standard output without interpreting it
 *
 * The counterpart of echo_raw, for the shell scripts that have to move data
 * they must not alter.
 */

#include <cstdio>
#include <string>

/*
 * Implements a binary which reads in from stdin in "raw" mode thill 
 * the first newline character occures
 *
 * This command can be used as a replacement for the buildin command
 * "read" in bourne shell. On most platforms this not able to read
 * in raw mode therefore it does backslash escaping. 
 *
 * As a result "binary" data with masked newline and backslash
 * characters can be read into a bourne shell scripts with this 
 * command.
 */

/**
 * @brief Copy one line of standard input, of any length, to standard output
 *
 * The shell JSV library calls this once per protocol line on the pipe from the client or sge_qmaster, so it
 * must not consume anything after the newline: standard input is unbuffered and is read one character at a
 * time. A line can have any length (CS-3294). The former fixed buffer of 8 KiB returned only the start of a
 * longer line and left the rest in the pipe, where the next call read it as a line of its own - the JSV then
 * took a piece of a value for an unknown command and the job was rejected.
 *
 * @return 0 if a complete line was read, a non-zero value if the end of the input was reached
 */
int main() {
   setvbuf(stdin, nullptr, _IONBF, 0);

   std::string line;
   int c;
   while ((c = getc(stdin)) != EOF) {
      line.push_back(static_cast<char>(c));
      if (c == '\n') {
         break;
      }
   }

   fwrite(line.data(), 1, line.size(), stdout);
   return feof(stdin);
}
