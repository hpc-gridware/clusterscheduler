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
 * @brief AFS token handling for the legacy AFS security mode
 */

#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>

#include <cinttypes>

#include "uti/msg_utilib.h"
#include "uti/sge_afsutil.h"
#include "uti/sge_io.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_unistd.h"

/**
 * @brief Create a token buffer of a fixed size, filled with zeros.
 *
 * @param size number of bytes, the token plus its terminating '\0'
 */
ocs::uti::AfsToken::AfsToken(const std::size_t size) : buffer_(size, '\0') {
}

/**
 * @brief Wipe the token, then release its buffer.
 */
ocs::uti::AfsToken::~AfsToken() {
   wipe();
}

/**
 * @brief The writable buffer, for reading the token into it.
 *
 * @return the first byte of the buffer, may be `nullptr` for an empty buffer such as one that was moved from
 */
char *ocs::uti::AfsToken::data() noexcept {
   return buffer_.data();
}

/**
 * @brief The token as a C string.
 *
 * @return the token, terminated by the last byte of the buffer; may be `nullptr` for a token that was moved from
 */
const char *ocs::uti::AfsToken::c_str() const noexcept {
   return buffer_.data();
}

/**
 * @brief Overwrite the whole buffer with zeros.
 *
 * The writes go through a volatile pointer, so the compiler cannot drop them as dead stores to memory that is
 * released right after.
 */
void ocs::uti::AfsToken::wipe() noexcept {
   volatile char *bytes = buffer_.data();
   for (std::size_t i = 0; i < buffer_.size(); ++i) {
      bytes[i] = '\0';
   }
}

/**
 * @brief Read token from file.
 *
 * @param[in] file Filename.
 *
 * @return The token, or `std::nullopt` if the file cannot be stat'ed, opened or read completely. An empty file gives
 *         an empty token, not `std::nullopt`. The token wipes itself before its memory is released, also when a
 *         partly read token is dropped on an error path.
 *
 * @note MT-NOTE: ocs_read_token() is MT safe.
 */
std::optional<ocs::uti::AfsToken> ocs_read_token(const char *file) {
   DENTER(TOP_LAYER);

   SGE_STRUCT_STAT sb;
   if (SGE_STAT(file, &sb)) {
      DRETURN(std::nullopt);
   }

   const size_t size = sb.st_size + 1;
   if ((SGE_OFF_T) size != sb.st_size + 1) {
      DRETURN(std::nullopt);
   }
   // wiped and released on every error path, handed to the caller on success
   std::optional<ocs::uti::AfsToken> token{std::in_place, size};

   const int fd = SGE_OPEN2(file, O_RDONLY);
   if (fd == -1) {
      DRETURN(std::nullopt);
   }

   if (read(fd, token->data(), sb.st_size) != sb.st_size) {
      close(fd);
      DRETURN(std::nullopt);
   }

   close(fd);
   DRETURN(token);
}

/**
 * @brief Extend an AFS token.
 *
 * @param[in] command Command to execute.
 * @param[in] tokenbuf Input for the command.
 * @param[in] user First argument for the command.
 * @param[in] token_extend_time Second argument for the command.
 * @param[out] err_str Error message.
 * @param[in] err_str_size Size of the error message buffer.
 *
 * @return Error state:
 * @retval 0 OK
 * @retval -1 Error
 *
 * @note MT-NOTE: sge_afs_extend_token() is not MT safe because it uses MT unsafe sge_peopen().
 */
int sge_afs_extend_token(const char *command, const char *tokenbuf, const char *user,
                         int token_extend_time, char *err_str, size_t err_str_size) {
   DENTER(TOP_LAYER);

   pid_t command_pid;
   FILE *fp_in, *fp_out, *fp_err;
   int ret;
   char cmdbuf[SGE_PATH_MAX + 128];

   snprintf(cmdbuf, sizeof(cmdbuf), "%s %s %d", command, user, token_extend_time);
   if (err_str != nullptr) {
      // Honour err_str_size, like the other err_str writes below; the previous
      // strcpy ignored it and would overflow an err_str smaller than cmdbuf
      // (CS-2353, CWE-120). Current callers pass large-enough buffers, so this
      // is a defensive fix against a future undersized caller.
      snprintf(err_str, err_str_size, "%s", cmdbuf);
   }

   command_pid = sge_peopen("/bin/sh", 0, cmdbuf, nullptr, nullptr, &fp_in, &fp_out, &fp_err, false);
   if (command_pid == -1) {
      if (err_str) {
         snprintf(err_str, err_str_size, MSG_TOKEN_NOSTART_S, cmdbuf);
      }
      DRETURN(-1);
   }
   if (sge_string2bin(fp_in, tokenbuf) == -1) {
      if (err_str) {
         snprintf(err_str, err_str_size, MSG_TOKEN_NOWRITEAFS_S, cmdbuf);
      }
      DRETURN(-1);
   }

   if ((ret = sge_peclose(command_pid, fp_in, fp_out, fp_err, nullptr)) != 0) {
      if (err_str) {
         snprintf(err_str, err_str_size, MSG_TOKEN_NOSETAFS_SI, cmdbuf, ret);
      }
      DRETURN(-1);
   }

   DRETURN(0);
}

/**
 * @brief Check if 'tokencmdname' is executable.
 *
 * @param[in] tokencmdname Command to check.
 * @param[out] buf Buffer for error message, or nullptr.
 * @param[in] buf_size Size of the error message buffer.
 *
 * @return Error state:
 * @retval 0 OK
 * @retval 1 Error
 *
 * @note MT-NOTE: sge_get_token_cmd() is MT safe.
 */
int sge_get_token_cmd(const char *tokencmdname, char *buf, size_t buf_size) {
   SGE_STRUCT_STAT sb{};

   if (!tokencmdname || !strlen(tokencmdname)) {
      if (!buf) {
         fprintf(stderr, "%s\n", MSG_COMMAND_NOPATHFORTOKEN);
      } else {
         strcpy(buf, MSG_COMMAND_NOPATHFORTOKEN);
      }
      return 1;
   }

   if (SGE_STAT(tokencmdname, &sb) == -1) {
      if (!buf) {
         fprintf(stderr, MSG_COMMAND_NOFILESTATUS_S, tokencmdname);
         fprintf(stderr, "\n");
      } else {
         snprintf(buf, buf_size, MSG_COMMAND_NOFILESTATUS_S, tokencmdname);
      }
      return 1;
   }

   if (!(sb.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH))) {
      if (!buf) {
         fprintf(stderr, MSG_COMMAND_NOTEXECUTABLE_S, tokencmdname);
         fprintf(stderr, "\n");
      } else {
         snprintf(buf, buf_size, MSG_COMMAND_NOTEXECUTABLE_S, tokencmdname);
      }
      return 1;
   }

   return 0;
}
