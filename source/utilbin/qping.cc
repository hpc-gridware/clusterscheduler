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
 * @brief qping - ask a running daemon whether it is alive, and what it is doing
 *
 * Speaks the commlib protocol directly, so it reaches a daemon that is up but
 * no longer answering GDI requests - which is exactly the case worth
 * diagnosing. `-dump` prints the message traffic itself.
 */

#include <cstdlib>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <cctype>
#include <charconv>
#include <string>
#include <string_view>
#include <vector>

#include "uti/ocs_parse_number.h"
#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_component.h"
#include "uti/sge_time.h"
#include "uti/sge_arch.h"
#include "uti/sge_profiling.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_signal.h"
#include "uti/sge_string.h"
#include "uti/ocs_Alloc.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/ocs_Version.h"

#include "gdi/ocs_gdi_Packet.h"

#include "comm/cl_commlib.h"
#include "comm/lists/cl_util.h"

#include <cinttypes>
#include "msg_utilbin.h"
#include "msg_clients_common.h"
#include "tom/ocs_PackCore.h"

/** @brief How many arguments the dump filter accepts */
#define ARGUMENT_COUNT 15
static char*  cl_values[ARGUMENT_COUNT+2];
static int    cl_short_host_name_option = 0;                                       
static int    cl_show[]         = {1,1 ,1,1 ,1,1,1 ,1,1,1,1,0 ,0,1,1};
static int    cl_alignment[]    = {1,0 ,1,0 ,1,1,1 ,1,1,1,1,0 ,0,1,1};
static size_t cl_column_width[] = {0,0 ,0,30,0,0,22,0,0,0,0,20,5,0,0};
static const char*  cl_description[] = {
          /* 00 */               "time of debug output creation",                       
          /* 01 */               "endpoint service name where debug client is connected",
          /* 02 */               "message direction",
          /* 03 */               "name of participating communication endpoint",
          /* 04 */               "message data format",
          /* 05 */               "message acknowledge type",
          /* 06 */               "message tag information",
          /* 07 */               "message id",
          /* 08 */               "message response id",
          /* 09 */               "message length",
          /* 10 */               "time when message was sent/received",
          /* 11 */               "message content dump (xml/bin/packed)",
          /* 12 */               "additional information",
          /* 13 */               "commlib linger time",
          /* 14 */               "nr. of connections"
};

static const char* cl_names[] = {
                       "time",
                       "local",
                       "d.",
                       "remote",
                       "format",
                       "ack type",
                       "msg tag",
                       "msg id",
                       "msg rid",
                       "msg len",
                       "msg time",
                       "msg dump",
                       "info",
                       "msg ltime",
                       "con count"
};



static void sighandler_ping(int sig);
#if 0
static int pipe_signal = 0;
static int hup_signal = 0;
#endif
static volatile sig_atomic_t do_shutdown = 0;  // set by sighandler_ping()

static void sighandler_ping(int sig) {
   if (sig == SIGPIPE) {
#if 0
      pipe_signal = 1;
#endif
      return;
   }
   if (sig == SIGHUP) {
#if 0
      hup_signal = 1;
#endif
      return;
   }
   cl_com_ignore_timeouts(true);
   do_shutdown = 1;
}

/**
 * @brief Apply one `-dump` output option: hide (h), show (s) or set the width (w) of a column, host name format
 *
 * A column or width that is no number (strict since CS-3438) is ignored.
 *
 * @param option_string the option, e.g. "h:3", "s:5", "w:3:20", "hn:short"; it is modified
 */
static void qping_set_output_option(char* option_string) {
   char* option = nullptr;
   char* value1 = nullptr;
   char* value2 = nullptr;
   int opt = 0;
   option = strstr(option_string, ":");
   if (option) {
      option[0]=0;
      if (strcmp(option_string,"h") == 0) {
         opt = 1;
         option++;
         value1=option;
      }
      if (strcmp(option_string,"hn") == 0) {
         opt = 2;
         option++;
         value1=option;
      }
      if (strcmp(option_string,"w") == 0) {
         opt = 3;
         option++;
         value2=strstr(option,":");
         value2[0] = 0;
         value1=option;
         value2++;
      }
      if (strcmp(option_string,"s") == 0) {
         opt = 4;
         option++;
         value1=option;
      }

      switch(opt) {
         case 1: {
            /* h */
            // strict (CS-3438): a column that is no number is ignored, as "x" was
            int column = -1;
            if (value1 && !ocs::uti::parse_number(value1, column)) {
               column = -1;
            }
            column--;
            if (column>=0 && column <ARGUMENT_COUNT) {
               cl_show[column] = 0;
            }
            break;
         }
         case 4: {
            /* s */
            // strict (CS-3438): a column that is no number is ignored, as "x" was
            int column = -1;
            if (value1 && !ocs::uti::parse_number(value1, column)) {
               column = -1;
            }
            column--;
            if (column>=0 && column <ARGUMENT_COUNT) {
               cl_show[column] = 1;
            }
            break;
         }
         case 2: {
            /* hn */
            if(value1) {
               if (strcmp(value1,"short") == 0) {
                  cl_short_host_name_option = 1;
               }
               if (strcmp(value1,"long") == 0) {
                  cl_short_host_name_option = 0;
               }
            }
            break;
         }
         case 3: {
            /* w */
            int column = -1;
            int width = -1;
            // strict (CS-3438): a column or width that is no number is ignored, as "x" was
            if (value1 && !ocs::uti::parse_number(value1, column)) {
               column = -1;
            }
            if (value2 && !ocs::uti::parse_number(value2, width)) {
               width = -1;
            }
            column--;
            if (column>=0 && column <ARGUMENT_COUNT) {
               if (width > 0) {
                  cl_column_width[column] = width;
               }
            }
            break;
         }
      }

   }

   
}

/** @brief Format a `<seconds>.<fraction>` time stamp of a debug line as local time
 * @param buffer the time stamp, `-` or nothing for no time
 * @param[out] dest receives the time, `N.A.` for no time
 * @param dest_size the size of @p dest
 * @param show_hour true to print the hour as well
 * @return nothing
 */
static void qping_convert_time(const char* buffer, char* dest, size_t dest_size, bool show_hour) {
   struct tm tm_buffer{};

   ocs::uti::Tokenizer tok{buffer, "."};
   const std::string_view help = tok.next().value_or("-");
   const std::string_view help2 = tok.next().value_or("nullptr");

   if (help == "-") {
      snprintf(dest, dest_size, "N.A.");
   } else {
      time_t i = 0;
      if (std::from_chars(help.data(), help.data() + help.size(), i).ec != std::errc{}) {
         i = 0;
      }
      auto *tm = (struct tm *)localtime_r(&i, &tm_buffer);
      const int help2_len = static_cast<int>(help2.size());
      if (tm == nullptr) {
         // a time stamp out of the range of localtime_r()
         snprintf(dest, dest_size, "N.A.");
      } else if (show_hour) {
         snprintf(dest, dest_size, "%02d:%02d:%02d.%.*s", tm->tm_hour, tm->tm_min, tm->tm_sec, help2_len,
                  help2.data());
      } else {
         snprintf(dest, dest_size, "%02d:%02d.%.*s", tm->tm_min, tm->tm_sec, help2_len, help2.data());
      }
   }
}

/** @brief Print a commlib error to stderr and stop qping on an access denial
 * @param commlib_error the queued commlib error, may be nullptr
 * @return nothing
 */
static void qping_general_communication_error(const cl_application_error_list_elem_t* commlib_error) {
   if (commlib_error != nullptr) {
      if (!commlib_error->cl_already_logged) {
         if (!commlib_error->cl_info.empty()) {
            fprintf(stderr,"%s: %s\n", cl_get_error_text(commlib_error->cl_error), commlib_error->cl_info.c_str());
         } else {
            fprintf(stderr,"error: %s\n", cl_get_error_text(commlib_error->cl_error));
         }
         if (commlib_error->cl_error == CL_RETVAL_ACCESS_DENIED) {
            do_shutdown = 1;
         } 
      }
   }
}

/** @brief Apply the output options given in SGE_QPING_OUTPUT_FORMAT, separated by blanks
 * @return nothing
 */
static void qping_parse_environment() {
   char* env_opt = nullptr;
   char opt_buffer[1024];

   env_opt = getenv("SGE_QPING_OUTPUT_FORMAT");
   if (env_opt != nullptr) {
      snprintf(opt_buffer, 1024, "%s", env_opt);
      std::string option;
      for (const std::string_view token : ocs::uti::Tokens(opt_buffer, " ")) {
         option.assign(token);
         qping_set_output_option(option.data());
      }
   }
}

static void qping_printf_fill_up(FILE* fd, const char* name, int length, char c, int before) {
   int n = strlen(name);
   int i;

   if (before == 0) {
      fprintf(fd,"%s",name);
   }
   for (i=0;i<(length-n);i++) {
      fprintf(fd,"%c",c);
   }
   if (before != 0) {
      fprintf(fd,"%s",name);
   }

}

/**
 * @brief Print one line of the communication traffic an endpoint sends to a qping -dump client
 *
 * Splits the tab separated debug line into its columns, prints them as configured, and for a message whose
 * content qping knows (GDI requests, reports, acks, job execution, signals, ...) unpacks and prints the content.
 *
 * @param buffer the debug line
 * @param nonewline 0 to print a message on one line (option -nonewline), otherwise with line breaks
 * @param dump_tag which messages to dump: 1 all (ALL), 2 application messages (APP), 3 commlib messages (MSG)
 * @param sender_comp_name the component name of the endpoint that sent the line, e.g. "qmaster"
 * @return nothing
 */
static void qping_print_line(const char* buffer, int nonewline, int dump_tag, const char *sender_comp_name) {
   size_t i=0;
   size_t max_name_length = 0;
   size_t full_width = 0;
   cl_com_debug_message_tag_t debug_tag = CL_DMT_MESSAGE;
   static int show_header = 1;
   char* message_debug_data = nullptr;
   char  time[512];
   char  msg_time[512];
   char  com_time[512];

   for (i=0;i<ARGUMENT_COUNT;i++) {
      if (max_name_length < strlen(cl_names[i])) {
         max_name_length = strlen(cl_names[i]);
      }
   }
   
   // the columns are cut out of a copy of the line: they are terminated and partly rewritten in place
   std::string line{buffer};
   {
      // the first column ends at a tab, every other one at a tab or a newline
      std::vector<std::string_view> columns;
      ocs::uti::Tokenizer tok{line, "\t"};
      for (auto column = tok.next(); column; column = tok.next("\t\n")) {
         columns.push_back(*column);
      }
      i = 0;
      for (const std::string_view column : columns) {
         if (i >= ARGUMENT_COUNT + 1) {
            break;
         }
         char *const begin = line.data() + (column.data() - line.data());
         begin[column.size()] = '\0';
         cl_values[i++] = begin;
      }
      cl_values[i] = nullptr;
   }

   /* check if this message version has tag info (qping after 60u3 release) */
   // strict (CS-3438): only a whole number is a tag, the time column of an older format is none
   if (!ocs::uti::parse_number(cl_values[0], i)) {
      i = -1;
   }
   if (i >= CL_DMT_MESSAGE &&i < CL_DMT_MAX_TYPE) {
      debug_tag = (cl_com_debug_message_tag_t)i;
      for (i=0;i<ARGUMENT_COUNT;i++) {
         cl_values[i] = cl_values[i+1];
      }
   }

   if (debug_tag == CL_DMT_MESSAGE && (dump_tag == 1 || dump_tag == 3)) {

      qping_convert_time(cl_values[0], time, sizeof(time), true);
      cl_values[0] = time;
   
      qping_convert_time(cl_values[10], msg_time, sizeof(msg_time), true);
      cl_values[10] = msg_time;
 
      qping_convert_time(cl_values[13], com_time, sizeof(com_time), false);
      cl_values[13] = com_time;
   
      if (cl_short_host_name_option != 0) {
         char* help = nullptr;
         char* help2 = nullptr;
         char help_buffer[1024];
   
         help = strstr(cl_values[1],".");
         if (help) {
            help2 = strstr(cl_values[1],"/");
   
            help[0]=0;
            if (help2) {
               snprintf(help_buffer, 1024,"%s%s", cl_values[1], help2);
               snprintf(cl_values[1], 1024, "%s", help_buffer);
            }
         }
   
         help = strstr(cl_values[3],".");
         if (help) {
            help2 = strstr(cl_values[3],"/");
   
            help[0]=0;
            if (help2) {
               snprintf(help_buffer,1024, "%s%s", cl_values[3], help2);
               snprintf(cl_values[3], 1024, "%s", help_buffer);
            }
         }
   
      }
   
      if (nonewline != 0) {
         message_debug_data = cl_values[11];
         if ( strstr( cl_values[4] , "bin") != nullptr ) {
            cl_values[11] = (char*)"binary message data";
         } else {
            cl_values[11] = (char*)"xml message data";
         }
      }
   
      for(i=0;i<ARGUMENT_COUNT;i++) {
         if (cl_column_width[i] < strlen(cl_values[i])) {
            cl_column_width[i] = strlen(cl_values[i]);
         }
         if (cl_column_width[i] < strlen(cl_names[i])) {
            cl_column_width[i] = strlen(cl_names[i]);
         }
         if (cl_show[i]) {
            full_width += cl_column_width[i];
            full_width++;
         }
      }
   
      if (show_header == 1) {
         for (i=0;i<ARGUMENT_COUNT;i++) {
            if (cl_show[i]) {
               qping_printf_fill_up(stdout, cl_names[i], cl_column_width[i],' ',cl_alignment[i]);
               printf("|");
            }
         }
         printf("\n");
         for (i=0;i<ARGUMENT_COUNT;i++) {
            if (cl_show[i]) {
               qping_printf_fill_up(stdout, "",cl_column_width[i],'-',cl_alignment[i]);
               printf("|");
            }
         }
         printf("\n");
   
         show_header = 0;
      }
      for (i=0;i<ARGUMENT_COUNT;i++) {
         if (cl_show[i]) {
            qping_printf_fill_up(stdout, cl_values[i],cl_column_width[i],' ',cl_alignment[i]);
            printf("|");
         }
      }
      printf("\n");
   
      if (nonewline != 0 && cl_show[11]) {
         if ( strstr( cl_values[4] , "bin") != nullptr ) {
            std::vector<unsigned char> binary_buffer;
            const char* bin_start = "--- BINARY block start ";
            const char* bin_end   = "--- BINARY block end ";
            int counter = 0;
            size_t message_debug_data_length = strlen(message_debug_data);
            printf("%s", bin_start);
            for(i=strlen(bin_start);i<full_width;i++) {
               printf("-");
            }
            printf("\n");
            for (i=0;i<message_debug_data_length;i++) {
               if (counter == 0) {
                  printf("   ");
               }
               printf("%c", message_debug_data[i]);
               counter++;
               if (counter % 16 == 0) {
                  printf(" ");
               }
               if(counter == 64) {
                  size_t x = i - 63;
                  int hi,lo;
                  int value = 0;
                  int printed = 0;
                  printf("   ");
                  while(x<=i) {
                     hi = message_debug_data[x++];
                     lo = message_debug_data[x++];
                     value = (cl_util_get_hex_value(hi) << 4) + cl_util_get_hex_value(lo);
                     if (isalnum(value)) {
                        printf("%c",value);
                     } else {
                        printf(".");
                     }
                     printed++;
   
                     if ( printed % 8 == 0) {
                        printf(" ");
                     }
                  }
                  counter = 0;
                  printf("\n");
               }
               
               if((i+1) == message_debug_data_length && counter != 0 ) {
                  size_t x = i - counter + 1;
                  int hi,lo;
                  int value = 0;
                  int printed = 0; 
                  int a;
                  printf("   ");
                  for(a=0;a<(64 - counter);a++) {
                     printf(" ");
                     if (a % 16 == 0) {
                        printf(" ");
                     }
   
                  }
                  while(x<=i) {
                     hi = message_debug_data[x++];
                     lo = message_debug_data[x++];
                     value = (cl_util_get_hex_value(hi) << 4) + cl_util_get_hex_value(lo);
                     if (isalnum(value)) {
                        printf("%c",value);
                     } else {
                        printf(".");
                     }
                     printed++;
   
                     if ( printed % 8 == 0) {
                        printf(" ");
                     }
                  }
                  printf("\n");
               }
            }
   
            /* try to unpack gdi data */
            if (strstr( cl_values[6] , "TAG_GDI_REQUEST") != nullptr) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;

                  // unpack the message content
                  // we may *not* decode the auth_info - at least not with munge authentication, as Munge will decode
                  // a certificate only once, and it needs to be decoded in the message receiver as well.
                  // we do not output the parsed auth_info anyway, so we skip decoding and just output the raw auth_info
                  // string.
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     ocs::gdi::Packet packet;
               
                     if (packet.unpack(nullptr, &buf)) {
                        printf("      unpacked gdi request (binary buffer length %lu):\n", buffer_length );
                        printf("         packet:\n");

                        printf("host   : %s\n", packet.host);
                        printf("commproc   : %s\n", packet.commproc);
                        if (packet.version) {
                           printf("version   : " sge_u32 "\n", packet.version);
                        } else {
                           printf("version   : %s\n", "nullptr");
                        }
                        if (buf.auth_info != nullptr) {
                           printf("auth_info   : %s\n", buf.auth_info);
                        } else {
                           printf("auth_info   : %s\n", "nullptr");
                        }
                        for (auto *task : packet.tasks) {
                           printf("         task:\n");

                           if (task->command != ocs::gdi::Command::NONE) {
                              printf("op     : %d\n", static_cast<int>(task->command));
                           } else {
                              printf("op     : %s\n", "nullptr");
                           }
                           if (task->target != ocs::gdi::Target::NO_TARGET) {
                              printf("target : %d\n", static_cast<int>(task->target));
                           } else {
                              printf("target : %s\n", "nullptr");
                           }
   
                           if (task->data_list) {
                              ocs::tom::write_to(stdout, task->data_list);
                           } else {
                              printf("lp   : %s\n", "nullptr");
   
                           }
                           if (task->answer_list) {
                              ocs::tom::write_to(stdout, *task->answer_list);
                           } else {
                              printf("alp   : %s\n", "nullptr");
                           }
   
                           if (task->condition) {
                              ocs::tom::write_to(stdout, task->condition.get());
                           } else {
                              printf("cp   : %s\n", "nullptr");
                           }
                           if (task->enumeration) {
                              ocs::tom::write_to(stdout, task->enumeration.get());
                           } else {
                              printf("enp   : %s\n", "nullptr");
                           }
                        }
                     }

                     ocs::tom::clear_buffer(&buf);
                  }
               }
   
            }
            if (strstr(cl_values[6], "TAG_REPORT_REQUEST") != nullptr) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;
   
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     ocs::tom::RawListPtr rep;
                     bool unpacked = true;
                     try {
                        rep = ocs::tom::unpack_raw_list(&buf);
                     } catch (const ocs::tom::PackException &) {
                        unpacked = false;
                     }
                     if (unpacked) {
                        printf("      unpacked report request (binary buffer length %lu):\n", buffer_length );
                        if (rep) {
                           ocs::tom::write_to(stdout, *rep);
                        } else {
                           printf("rep: nullptr\n");
                        }
                     }
                     ocs::tom::clear_buffer(&buf);
                  }
               }
            }
   
            if (strstr( cl_values[6] , "TAG_EVENT_CLIENT_EXIT") != nullptr) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;
   
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     uint32_t client_id = 0;
                     if (ocs::tom::try_get_uint32(&buf, &client_id) == PACK_SUCCESS) {
                        printf("      unpacked event client exit (binary buffer length %lu):\n", buffer_length );
                        printf("event client " sge_u32 " exit\n", client_id);
                     }
                     ocs::tom::clear_buffer(&buf);
                  }
               }
            }
   
            if (strstr( cl_values[6] , "TAG_ACK_REQUEST") != nullptr ) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;
   
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     while (ocs::tom::buffer_has_unread(&buf)) {
                        ocs::tom::RawElementPtr ack;
                        try {
                           ack = ocs::tom::unpack_raw_elem(&buf, nullptr);
                        } catch (const ocs::tom::PackException &) {
                           // CS-3176: the rest of the buffer is not readable either, reading on would loop forever
                           printf("TAG_ACK_REQUEST: unpack error\n");
                           break;
                        }
                        if (ack) {
                           ocs::tom::write_to(stdout, *ack); /* ack */
                        }
                     }

                     ocs::tom::clear_buffer(&buf);
                  }
               }
            }
   
            if (strstr(cl_values[6] , "TAG_JOB_EXECUTION") != nullptr ||
                strstr(cl_values[6] , "TAG_SLAVE_ALLOW") != nullptr) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;
   
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     if (strcmp(sender_comp_name, "qmaster") == 0) {
                        ocs::tom::RawElementPtr job;
                        try {
                           job = ocs::tom::unpack_raw_elem(&buf, nullptr);
                        } catch (const ocs::tom::PackException &) {
                           // reported below: the owner stays empty
                        }
                        if (job) {
                           ocs::tom::write_to(stdout, *job); /* job */
                        } else {
                           printf("could not unpack job\n");
                        }
                     } else {
                        ocs::tom::RawElementPtr petr;
                        try {
                           petr = ocs::tom::unpack_raw_elem(&buf, nullptr);
                        } catch (const ocs::tom::PackException &) {
                           // reported below: the owner stays empty
                        }
                        if (petr) {
                           ocs::tom::write_to(stdout, *petr);
                        } else {
                           printf("could not unpack pe task request\n");
                        }
                     }
                     ocs::tom::clear_buffer(&buf);
                  }
               }
            }
   
            if (strstr(cl_values[6] , "TAG_SIGJOB") != nullptr) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;
   
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     uint32_t jobid    = 0;
                     uint32_t job_signal   = 0;
                     uint32_t jataskid = 0;
                     ocs::uti::c_ptr<char> qname; // the unpacked string is strdup'd
   
                     if (ocs::tom::try_get_uint32(&buf, &jobid) == PACK_SUCCESS) {
                        printf("jobid (JB_job_number):    " sge_u32 "\n", jobid);
                     }
                     if (ocs::tom::try_get_uint32(&buf, &jataskid) == PACK_SUCCESS) {
                        printf("jataskid (JAT_task_number): " sge_u32 "\n", jataskid);
                     }
                     char *qname_raw = nullptr;
                     const int qname_ret = ocs::tom::try_get_str(&buf, &qname_raw);
                     qname.reset(qname_raw);
                     if (qname_ret == PACK_SUCCESS) {
                        if (qname != nullptr) {
                           printf("qname(QU_full_name):    \"%s\"\n", qname.get());
                        } else {
                           printf("qping: qname(QU_full_name) is nullptr !!!!\n");
                        }
                     }
   
                     if (ocs::tom::try_get_uint32(&buf, &job_signal) == PACK_SUCCESS) {
                        printf("signal:   " sge_u32 " (%s)\n", job_signal, sge_sig2str(job_signal));
                     }
   
                     qname.reset();
                     ocs::tom::clear_buffer(&buf);
                  }
               }
            }
            
   
            if (strstr(cl_values[6], "TAG_SIGQUEUE") != nullptr) {
               // hex text that holds no byte is skipped, as before
               if (cl_util_get_binary_buffer(message_debug_data, &binary_buffer) == CL_RETVAL_OK &&
                   !binary_buffer.empty()) {
                  const unsigned long buffer_length = binary_buffer.size();
                  sge_pack_buffer buf;
   
                  printf("binary buffer length is %lu\n",buffer_length);  
   
                  if (ocs::tom::try_init_buffer_from(
                         &buf, ocs::ByteBuffer::copy_of(binary_buffer.data(), buffer_length), false) == PACK_SUCCESS) {
                     uint32_t jobid    = 0;
                     uint32_t queue_signal   = 0;
                     uint32_t jataskid = 0;
                     ocs::uti::c_ptr<char> qname; // the unpacked string is strdup'd
   
                     if (ocs::tom::try_get_uint32(&buf, &jobid) == PACK_SUCCESS) {
                        printf("jobid (0 - unused):    " sge_u32 "\n", jobid);
                     }
                     if (ocs::tom::try_get_uint32(&buf, &jataskid) == PACK_SUCCESS) {
                        printf("jataskid (0 - unused): " sge_u32 "\n", jataskid);
                     }
                     char *qname_raw = nullptr;
                     const int qname_ret = ocs::tom::try_get_str(&buf, &qname_raw);
                     qname.reset(qname_raw);
                     if (qname_ret == PACK_SUCCESS) {
                        if (qname != nullptr) {
                           printf("qname(QU_full_name):    \"%s\"\n", qname.get());
                        } else {
                           printf("qping: qname(QU_full_name) is nullptr !!!!\n");
                        }
                     }
                     if (ocs::tom::try_get_uint32(&buf, &queue_signal) == PACK_SUCCESS) {
                        printf("signal:   " sge_u32 " (%s)\n", queue_signal, sge_sig2str(queue_signal));
                     }
   
                     qname.reset();
                     ocs::tom::clear_buffer(&buf);
                  }
               }
            }
   
            
            
   #if 0
         CR: 
   
         qping TODO:
    
         a) Add a option do ignore hosts/components
   
         b) Following Tags are not unpacked
         case TAG_SLAVE_ALLOW
         case TAG_CHANGE_TICKET
         case TAG_SIGJOB
         case TAG_SIGQUEUE
         case TAG_KILL_EXECD
         case TAG_GET_NEW_CONF
         case TAG_FULL_LOAD_REPORT
         ...
         are missing !!!
   #endif
   
            printf("%s", bin_end);
            for(i=strlen(bin_end);i<full_width;i++) {
               printf("-");
            }
            printf("\n");
   
   
         } else {
            int spaces = 1;
            int new_line = -1;
            int x;
            const char* xml_start = "--- XML block start ";
            const char* xml_end   = "--- XML block end ";
            unsigned long message_debug_data_length = strlen(message_debug_data);
            printf("%s", xml_start);
            for(i=strlen(xml_start);i<full_width;i++) {
               printf("-");
            }
            printf("\n");
   
            for (i=0;i<message_debug_data_length;i++) {
               if (message_debug_data[i] == '<' && message_debug_data[i+1] != '/') {
                  if (new_line != -1) {
                     printf("\n");
                     spaces++;
                  }
                  new_line = 1;
               }
               if (message_debug_data[i] == '<' && message_debug_data[i+1] == '/' && spaces == 1) {
                  new_line = 1;
                  printf("\n");
               }
   
               if (new_line == 1) {
                  for(x=0;x<spaces;x++) {
                     printf("   ");
                  }
                  new_line = 0;
               }
               printf("%c", message_debug_data[i]);
               if (message_debug_data[i] == '<' && message_debug_data[i+1] == '/') {
                  spaces--;
               }
   
            }
            
            printf("\n%s", xml_end);
            for(i=strlen(xml_end);i<full_width;i++) {
               printf("-");
            }
            printf("\n");
         }
      }
      return;
   }  /* end of CL_DMT_MESSAGE tag */

   if (debug_tag == CL_DMT_APP_MESSAGE && (dump_tag == 1 || dump_tag == 2)) {
      qping_convert_time(cl_values[0], time, sizeof(time), true);
      
      if (nonewline != 0) {
#if 0
         char* app_start = "--- APPLICATION debug block start ";
         char* app_end   = "--- APPLICATION debug block end ";
#endif
         
         printf("--- APP: %s: %s\n", time, cl_values[1]);
      }
      return;
   }
   return;
}


static void usage(int ret) {
   size_t max_name_length = 0;
   size_t i = 0;
   FILE *out = stdout;

   if (ret != 0) {
      out = stderr;
   }

   fprintf(out, "%s %s\n", ocs::Version::get_short_product_name().c_str(), ocs::Version::get_version_string().c_str());
   fprintf(out, "%s qping [-help] [-noalias] [-tls|-tcp] [ [ [-i <interval>] [-info] [-f] ] | [ [-dump_tag tag [param] ] [-dump] [-nonewline] ] ] <host> <port> <name> <id>\n", MSG_UTILBIN_USAGE);
   fprintf(out, "   -i         : set ping interval time\n");
   fprintf(out, "   -info      : show full status information and exit\n");
   fprintf(out, "   -f         : show full status information on each ping interval\n");
   fprintf(out, "   -noalias   : ignore $SGE_ROOT/SGE_CELL/common/host_aliases file\n");
   fprintf(out, "   -tcp       : use TCP framework\n");
   fprintf(out, "   -dump      : dump communication traffic (see \"communication traffic output options\" for additional information)\n");
   fprintf(out, "                   (provides the same output like -dump_tag MSG)\n");
   fprintf(out, "   -dump_tag  : dump communication traffic (see \"communication traffic output options\" for additional information)\n");
   fprintf(out, "                   tag=ALL <debug level> - show all\n");
   fprintf(out, "                   tag=APP <debug level> - show application messages\n");
   fprintf(out, "                   tag=MSG               - show commlib protocol messages\n");
   fprintf(out, "                   <debug level>         - ERROR, WARNING, INFO, DEBUG or DPRINTF\n");
   fprintf(out, "   -nonewline : dump output will not have a linebreak within a message\n");
   fprintf(out, "   -help      : show this info\n");
   fprintf(out, "   host       : host name of running component\n");
   fprintf(out, "   port       : port number of running component\n");
   fprintf(out, "   name       : name of running component (e.g.: \"qmaster\" or \"execd\")\n");
   fprintf(out, "   id         : id of running component (e.g.: 1 for daemons)\n\n");
   fprintf(out, "example:\n");
   fprintf(out, "   qping -info clustermaster 5000 qmaster 1\n\n");
   fprintf(out, "communication traffic output options:\n");
   fprintf(out, "   The environment variable SGE_QPING_OUTPUT_FORMAT can be used to hide columns and\n");
   fprintf(out, "   to set default column width. For hostname output the parameter hn is used.\n");
   fprintf(out, "   SGE_QPING_OUTPUT_FORMAT=\"h:1 h:4 w:1:20\"\n");
   fprintf(out, "   will hide the columns 1 and 4 and set the width of column 1 to 20 characters.\n");
   fprintf(out, "       h:X   -> hide column X\n");
   fprintf(out, "       s:X   -> show column X\n");
   fprintf(out, "       w:X:Y -> set width of column X to Y\n");
   fprintf(out, "       hn:X  -> set hostname output parameter X. X values are \"long\" or \"short\"\n\n");
   fprintf(out, "   available columns are:\n\n");

   qping_parse_environment();

   for (i = 0; i < ARGUMENT_COUNT; i++) {
      if (max_name_length < strlen(cl_names[i])) {
         max_name_length = strlen(cl_names[i]);
      }
  }

  for(i=0;i<ARGUMENT_COUNT;i++) {
     const char *visible="yes";
     if (cl_show[i] == 0) {
        visible="no";
     }
     if (i==0) {
        fprintf(out, "   nr active ");
        qping_printf_fill_up(out, "name", max_name_length, ' ', 0);
        fprintf(out, " description\n");
        fprintf(out, "   == ====== ");
        qping_printf_fill_up(out, "====", max_name_length, ' ', 0);
        fprintf(out, " ===========\n");
     }
     fprintf(out, "   %02d %3s    ", (int)i + 1, visible);
     qping_printf_fill_up(out, cl_names[i], max_name_length, ' ', 0);
     fprintf(out, " %s\n",cl_description[i] );
  }
   
   if (ret == 1) {
      fprintf(out, "%s\n", MSG_PARSE_NOOPTIONARGUMENT);
   } 
   
   exit(ret);
}


/**
 * @brief qping - contact a communication endpoint and print its status, or dump its message traffic
 *
 * @param argc number of command line arguments
 * @param argv the command line arguments: options, host, port, component name and component id
 * @return 1 when the status of the endpoint could not be fetched, 0 otherwise; some errors, among them a rejected
 *         object model, exit with 1
 */
int main(int argc, char *argv[]) {
   char* comp_host          = nullptr;
   std::string resolved_comp_host_name;          // the resolved host name
   char* resolved_comp_host = nullptr;           // views resolved_comp_host_name, for the commlib calls
   char* comp_name          = nullptr;
   cl_com_handle_t* handle  = nullptr;
   cl_framework_t   communication_framework = CL_CT_TCP;
   cl_tcp_connect_t connect_type = CL_TCP_DEFAULT;
   cl_xml_connection_type_t connection_type = CL_CM_CT_MESSAGE;
   const char* client_name  = "qping";

   int   parameter_start   = 1;
   int   comp_id           = -1;
   int   comp_port         = -1;
   int   interval          = 1;
   int   dump_tag          = 0;
   int   i                 = 0;
   int   exit_value        = 0;
   int   retval            = CL_RETVAL_OK;
   struct sigaction sa;
   int   option_f          = 0;
   int   option_info       = 0;
   int   option_noalias    = 0;
   int   option_tls        = 0;
   int   option_tcp        = 0;
   int   option_dump       = 0;
   int   option_nonewline  = 1;
   int   option_debuglevel = 0;
   int   parameter_count   = 4;
   int   commlib_error = CL_RETVAL_OK;

   
   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_ping;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);

   component_set_component_id(QPING);

   // install_model() has printed why the model was rejected
   if (!ocs::tom::install_model(ocs::tom::gcs_model())) {
      exit(1);
   }

   for (i=1;i<argc;i++) {
      if (argv[i][0] == '-') {
         if (strcmp( argv[i] , "-i") == 0) {
             parameter_count = parameter_count + 2;
             parameter_start = parameter_start + 2;
             i++;
             if ( argv[i] != nullptr) {
                // strict (CS-3438): "5x" is no interval any more
                if (!ocs::uti::parse_number(argv[i], interval) || interval < 1) {
                   fprintf(stderr, "interval parameter must be larger than 0\n");
                   exit(1);
                }
             } else {
                fprintf(stderr, "no interval parameter value\n");
                exit(1);
             }
         }
         if (strcmp( argv[i] , "-info") == 0) {
             option_info = 1;
             parameter_count++;
             parameter_start++;
         }
         if (strcmp( argv[i] , "-f") == 0) {
             option_f = 1;
             parameter_count++;
             parameter_start++;
         }
         if (strcmp( argv[i] , "-noalias") == 0) {
             option_noalias = 1;
             parameter_count++;
             parameter_start++;
         }
         if (strcmp( argv[i] , "-tcp") == 0) {
             option_tcp = 1;
             parameter_count++;
             parameter_start++;
         }
         if (strcmp( argv[i] , "-tls") == 0) {
             option_tls = 1;
             parameter_count++;
             parameter_start++;
         }
         if (strcmp( argv[i] , "-dump") == 0) {
             option_dump = 1;
             dump_tag = 3;
             parameter_count++;
             parameter_start++;
         }
         if (strcmp( argv[i] , "-dump_tag") == 0) {
             option_dump = 1;
             parameter_count += 2;
             parameter_start += 2;
             i++;
             if ( argv[i] != nullptr) {
                if (strcmp(argv[i],"ALL") == 0) {
                   dump_tag = 1;
                   parameter_count++;
                   parameter_start++;
                   i++;
                   if (argv[i] != nullptr) {
                      if (strcmp(argv[i],"ERROR") == 0) {
                         option_debuglevel = 1;
                      }
                      if (strcmp(argv[i],"WARNING") == 0) {
                         option_debuglevel = 2;
                      }
                      if (strcmp(argv[i],"INFO") == 0) {
                         option_debuglevel = 3;
                      }
                      if (strcmp(argv[i],"DEBUG") == 0) {
                         option_debuglevel = 4;
                      }
                      if (strcmp(argv[i],"DPRINTF") == 0) {
                         option_debuglevel = 5;
                      }
                      if (option_debuglevel == 0) {
                         fprintf(stderr, "unexpected debug level\n");
                         exit(1);
                      }
                   }
                }
                if (strcmp(argv[i],"APP") == 0) {
                   dump_tag = 2;
                   parameter_count++;
                   parameter_start++;
                   i++;
                   if (argv[i] != nullptr) {
                      if (strcmp(argv[i],"ERROR") == 0) {
                         option_debuglevel = 1;
                      }
                      if (strcmp(argv[i],"WARNING") == 0) {
                         option_debuglevel = 2;
                      }
                      if (strcmp(argv[i],"INFO") == 0) {
                         option_debuglevel = 3;
                      }
                      if (strcmp(argv[i],"DEBUG") == 0) {
                         option_debuglevel = 4;
                      }
                      if (strcmp(argv[i],"DPRINTF") == 0) {
                         option_debuglevel = 5;
                      }
                      if (option_debuglevel == 0) {
                         fprintf(stderr, "unexpected debug level\n");
                         exit(1);
                      }
                   }
                }
                if (strcmp(argv[i],"MSG") == 0) {
                   dump_tag = 3;
                }
                if (dump_tag == 0) {
                   fprintf(stderr, "unexpected dump tag\n");
                   exit(1);
                }
             } else {
                fprintf(stderr, "no -dump_tag parameter value\n");
                exit(1);
             }
         }
         

         if (strcmp( argv[i] , "-nonewline") == 0) {
             option_nonewline = 0;
             parameter_count++;
             parameter_start++;
         }

         if (strcmp( argv[i] , "-help") == 0) {
             usage(0);
         }
      } else {
         break;
      }
   }

   if (argc != parameter_count + 1) {
      usage(1);
   }

   comp_host = argv[parameter_start];
   if (argv[parameter_start + 1] != nullptr) {
      // strict (CS-3438): a port or id that is no number is reported below, atoi() took "6444x" as 6444
      if (!ocs::uti::parse_number(argv[parameter_start + 1], comp_port)) {
         comp_port = -1;
      }
   }
   comp_name = argv[parameter_start + 2];
   if (argv[parameter_start + 3] != nullptr) {
      if (!ocs::uti::parse_number(argv[parameter_start + 3], comp_id)) {
         comp_id = 0;
      }
   }

   if (comp_host == nullptr) {
      fprintf(stderr,"please enter a host name\n");
      exit(1);
   }

   if (comp_name == nullptr) {
      fprintf(stderr,"please enter a component name\n");
      exit(1);
   }
   if (comp_port < 0) {
      fprintf(stderr,"please enter a correct port number\n");
      exit(1);
   }
   if (comp_id <= 0) {
      fprintf(stderr,"please enter a component id larger than 0\n");
      exit(1);
   }

   retval = cl_com_setup_commlib(CL_RW_THREAD ,CL_LOG_OFF, nullptr);
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr,"%s\n",cl_get_error_text(retval));
      exit(1);
   }

   retval = cl_com_set_error_func(qping_general_communication_error);
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr,"%s\n",cl_get_error_text(retval));
   }


   /* set alias file */
   if (!option_noalias) {
      const std::string alias_path = sge_get_alias_path();
      retval = cl_com_set_alias_file(alias_path.c_str());
      if (retval != CL_RETVAL_OK) {
         fprintf(stderr,"%s\n",cl_get_error_text(retval));
      }
   }

   if (option_tcp + option_tls > 1) {
      fprintf(stderr,"only one option of -tls and -tcp may be used\n");
      exit(1);
   }
   

   /* find out the framework type to use */
   if (option_tcp == 0 && option_tls == 0) {
      if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_TLS)) {
         option_tls = 1;
      } else {
         option_tcp = 1;
      }
   }

   retval = cl_com_cached_gethostbyname(comp_host, &resolved_comp_host_name, nullptr, nullptr, nullptr);
   resolved_comp_host = resolved_comp_host_name.data();
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr, "could not resolve hostname %s\n", comp_host);
      cl_com_cleanup_commlib();
      exit(1);
   }

   if (option_tcp != 0) {
      communication_framework = CL_CT_TCP;
   }
   if (option_tls != 0) {
      communication_framework = CL_CT_SSL_TLS;
#if defined(OCS_WITH_OPENSSL)
         DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
         if (!ocs::uti::OpenSSL::is_openssl_available() && !ocs::uti::OpenSSL::initialize(&dstr_error)) {
            fprintf(stderr, "initializing OpenSSL failed: %s", sge_dstring_get_string(&dstr_error)); // @todo i18n
            exit(EXIT_FAILURE);
         }
         // pass the client certificate of the component to connect to (identified by hostname)
         cl_ssl_setup_t *sec_ssl_setup_config = nullptr;
         std::string client_cert_path;
         ocs::uti::OpenSSL::build_cert_path(client_cert_path, nullptr, resolved_comp_host, comp_name);
         int cl_ret = cl_com_create_ssl_setup(&sec_ssl_setup_config,
                                          CL_SSL_PEM_FILE,
                                          CL_SSL_TLS,
                                          client_cert_path.c_str(),
                                          "",
                                          "");
         if (cl_ret != CL_RETVAL_OK) {
            fprintf(stderr, "cannot create ssl setup");
            exit(EXIT_FAILURE);
         }
         cl_ret = cl_com_specify_ssl_configuration(sec_ssl_setup_config);
         cl_com_free_ssl_setup(&sec_ssl_setup_config);
         if (cl_ret != CL_RETVAL_OK) {
            fprintf(stderr,"cannot set ssl configuration: %s\n", cl_get_error_text(cl_ret));
            exit(EXIT_FAILURE);
         }
#else
      fprintf(stderr, "SSL support is not built in\n");
#endif
   }

   if (option_dump != 0) {
      connect_type = CL_TCP_RESERVED_PORT;
      connection_type = CL_CM_CT_STREAM;
      client_name  = "debug_client";
   }

   retval = cl_com_set_error_func(qping_general_communication_error);
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr,"%s\n",cl_get_error_text(retval));
   }


   handle=cl_com_create_handle(&commlib_error, communication_framework, connection_type, false, comp_port, connect_type, client_name, 0, 1,0 );

   if (handle == nullptr) {
      fprintf(stderr, "could not create communication handle: %s\n", cl_get_error_text(commlib_error));
      cl_com_cleanup_commlib();
      exit(1);
   }

   if (option_dump == 0) {
      /* enable auto close of application */
      cl_com_set_auto_close_mode(handle, CL_CM_AC_ENABLED );
   }

   if (option_dump == 0) {
      while (do_shutdown == 0 ) {
         std::unique_ptr<cl_com_SIRM_t> status;
         retval = cl_commlib_get_endpoint_status(handle, resolved_comp_host , comp_name, comp_id, status);
         if (retval != CL_RETVAL_OK) {
            printf("endpoint %s/%s/%d at port %d: %s\n",
                   resolved_comp_host, comp_name, comp_id, comp_port,
                   cl_get_error_text(retval) );  
            exit_value = 1;
         } else {
            if (status != nullptr) {
               printf("%s", ocs_ctime64(0).c_str());
   
               if (option_info == 0 && option_f == 0) {
                  printf(" endpoint %s/%s/%d at port %d is up since %ld seconds\n", 
                         resolved_comp_host, comp_name, comp_id, comp_port,
                         status->runtime);  
               } else {
                  uint64_t starttime = sge_gmt32_to_gmt64(status->starttime);
                  
                  printf(":\nSIRM version:             %s\n", status->version ? status->version->c_str() : "(null)");
                  printf("SIRM message id:          %ld\n", status->mid);
                  printf("start time:               %s (" sge_u64 ")\n", ocs_ctime64(starttime).c_str(), starttime);
                  printf("run time [s]:             %ld\n", status->runtime);
                  printf("messages in read buffer:  %ld\n", status->application_messages_brm);
                  printf("messages in write buffer: %ld\n", status->application_messages_bwm);
                  printf("nr. of connected clients: %ld\n", status->application_connections_noc);
                  printf("status:                   %ld\n", status->application_status);
                  printf("info:                     %s\n", status->info ? status->info->c_str() : "(null)");
                  printf("\n");
               }
            } else {
               printf("unexpected error\n");
            }
         }
   
         status.reset();
   
         if (option_info != 0) {
            break;
         }
         sleep(interval);
      }
   } else {
      // collects the payload up to the next newline, a partial line is kept for the next message
      std::string line_buffer;

      qping_parse_environment();

      while (do_shutdown == 0 ) {
         int                retval  = 0;
#if 0
         static int stop_running = 15;
#endif
         cl_com_message_t*  message = nullptr;
         cl_com_endpoint_t* sender  = nullptr;

#if 0
         if (stop_running-- == 0) {
            do_shutdown = 1;
         }
#endif

         cl_commlib_trigger(handle, 1);
         retval = cl_commlib_receive_message(handle, nullptr, nullptr, 0,      /* handle, comp_host, comp_name , comp_id, */
                                             false, 0,                 /* syncron, response_mid */
                                             &message, &sender );
         
         if ( retval != CL_RETVAL_OK) {
            if ( retval == CL_RETVAL_CONNECTION_NOT_FOUND ) {
                char command_buffer[256];
                printf("open connection to \"%s/%s/%d\" ... " ,resolved_comp_host , comp_name, comp_id);
                retval = cl_commlib_open_connection(handle, resolved_comp_host , comp_name, comp_id);
                printf("%s\n", cl_get_error_text(retval));
                if (retval == CL_RETVAL_CREATE_RESERVED_PORT_SOCKET) {
                   printf("please start qping as root\n");
                   break;       
                }


                /*
                 * set message tag we want to receive from endpoint 
                 */
                switch(dump_tag) {
                   case 1: {
                      snprintf(command_buffer,256,"set tag ALL");
                      break;
                   }
                   case 2: {
                      snprintf(command_buffer,256,"set tag APP");
                      break;
                   }
                   case 3: {
                      snprintf(command_buffer,256,"set tag MSG");
                      break;
                   }
                }
                cl_commlib_send_message(handle,
                                    resolved_comp_host, comp_name, comp_id,
                                    CL_MIH_MAT_NAK, 
                                    ocs::ByteBuffer::copy_of(command_buffer, strlen(command_buffer) + 1),
                                    nullptr, 0, 0, false);

                /*
                 * set if we want the message dump 
                 */

                if (cl_show[11] != 0) {
                   snprintf(command_buffer,256,"set dump ON");
                } else {
                   snprintf(command_buffer,256,"set dump OFF");
                }
                cl_commlib_send_message(handle,
                                    resolved_comp_host, comp_name, comp_id,
                                    CL_MIH_MAT_NAK, 
                                    ocs::ByteBuffer::copy_of(command_buffer, strlen(command_buffer) + 1),
                                    nullptr, 0, 0, false);

                            
                /*
                 * set debug level 
                 */
                switch(option_debuglevel) {
                   case 1: {
                      snprintf(command_buffer,256,"set debug ERROR");
                      break;
                   }
                   case 2: {
                      snprintf(command_buffer,256,"set debug WARNING");
                      break;
                   }
                   case 3: {
                      snprintf(command_buffer,256,"set debug INFO");
                      break;
                   }
                   case 4: {
                      snprintf(command_buffer,256,"set debug DEBUG");
                      break;
                   }
                   case 5: {
                      snprintf(command_buffer,256,"set debug DPRINTF");
                      break;
                   }
                   default: {
                      snprintf(command_buffer,256,"set debug OFF");
                      break;
                   }
                }

                cl_commlib_send_message(handle,
                                    resolved_comp_host, comp_name, comp_id,
                                    CL_MIH_MAT_NAK, 
                                    ocs::ByteBuffer::copy_of(command_buffer, strlen(command_buffer) + 1),
                                    nullptr, 0, 0, false);
            }
         } else {
            size_t i;
            for (i=0; i < message->message_length; i++) {
               const char c = message->payload.data()[i];
               // NUL bytes are dropped, as the former line buffer did
               if (c != '\0') {
                  line_buffer.push_back(c);
               }
               if (c == '\n') {
                  qping_print_line(line_buffer.c_str(), option_nonewline, dump_tag, sender->comp_name.c_str());
                  line_buffer.clear();
               }
            }
            fflush(stdout);
            cl_com_free_message(&message);
            cl_com_free_endpoint(&sender);
         }
      }
   }
   retval = cl_commlib_shutdown_handle(handle,false);
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr,"%s\n",cl_get_error_text(retval));
      resolved_comp_host_name = std::string{};
      resolved_comp_host = nullptr;
      cl_com_cleanup_commlib();
      exit(1);
   }

   retval = cl_com_cleanup_commlib();
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr,"%s\n",cl_get_error_text(retval));
      resolved_comp_host_name = std::string{};
      resolved_comp_host = nullptr;
      exit(1);
   }
   resolved_comp_host_name = std::string{};
   resolved_comp_host = nullptr;
   
   return exit_value;
}
