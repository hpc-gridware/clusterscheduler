#pragma once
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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief AFS token handling for the legacy AFS security mode
 */

#include <cstddef>
#include <optional>
#include <vector>

#define TOKEN_FILE "token.afs" ///< name of the file an AFS token is written to

namespace ocs::uti {
   /**
    * @brief An AFS token in memory, wiped before its memory is released
    *
    * The token is a secret, so the destructor zeroes the whole buffer before the buffer goes back to the heap. The
    * buffer is never copied: copying is not possible, and a move hands the heap block over and leaves the source
    * empty, so no second copy of the token can stay behind in freed memory.
    */
   class AfsToken {
   public:
      explicit AfsToken(std::size_t size);
      AfsToken(AfsToken &&other) noexcept = default;
      AfsToken(const AfsToken &) = delete;
      AfsToken &operator=(const AfsToken &) = delete;
      AfsToken &operator=(AfsToken &&) = delete;
      ~AfsToken();

      [[nodiscard]] char *data() noexcept;
      [[nodiscard]] const char *c_str() const noexcept;
      void wipe() noexcept;

   private:
      std::vector<char> buffer_; ///< the token followed by a '\0', zero-filled when created
   };
}

std::optional<ocs::uti::AfsToken> ocs_read_token(const char *file);

int sge_afs_extend_token(const char *command, const char *tokenbuf, const char *user,
                         int token_extend_time, char *err_str, size_t err_str_size);

int sge_get_token_cmd(const char *tokencmdname, char *buf, size_t buf_size);
