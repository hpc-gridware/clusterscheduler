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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Conversion between bytes and hex text
 *
 * Moved out of the commlib (cl_util, CS-3787) so that any code can use it.
 */

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ocs::uti {

   /** @brief The lower-case hex digit for a nibble value
    * @param value the value, 0 to 15
    * @return the digit '0'..'9' or 'a'..'f', '?' when @p value is above 15
    *
    * @note MT-NOTE: hex_digit() is MT safe
    */
   [[nodiscard]] char hex_digit(unsigned value) noexcept;

   /** @brief The value of a hex digit
    * @param c the digit, upper or lower case
    * @return the value 0 to 15, -1 when @p c is no hex digit
    *
    * @note MT-NOTE: hex_value() is MT safe
    */
   [[nodiscard]] int hex_value(char c) noexcept;

   /** @brief Render a byte buffer as lower-case hex text
    *
    * Used e.g. to get binary message content into a line based log.
    *
    * @param bytes the bytes; may be nullptr, which gives the empty text
    * @param length how many bytes
    * @param separator put between two bytes, never before the first or after the last
    * @return the hex text, two digits per byte
    *
    * @note MT-NOTE: to_hex() is MT safe
    */
   [[nodiscard]] std::string to_hex(const unsigned char *bytes, std::size_t length, std::string_view separator = {});

   /** @brief Turn hex text back into bytes
    * @param text the hex text, two digits per byte, upper or lower case, without separators
    * @param bytes receives the bytes, replacing what it held; left untouched on failure
    * @return true on success, false for text of odd length or a character that is no hex digit
    *
    * @note MT-NOTE: from_hex() is MT safe
    */
   [[nodiscard]] bool from_hex(std::string_view text, std::vector<unsigned char> &bytes);

}
