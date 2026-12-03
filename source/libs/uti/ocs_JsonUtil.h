#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2024,2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Typed helpers for writing JSON key/value pairs
 */

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <cinttypes>
#include <type_traits>

/**
 * @brief Write a key and its value
 *
 * The type of the value selects the JSON type: what converts to a C string becomes a string,
 * a floating point value a double, an integer or an enum an integer. A null C string writes
 * nothing, not even the key. Other types do not compile.
 *
 * @param writer the JSON writer to append to
 * @param key the member name
 * @param value the value to write
 */
template<typename T>
void
write_json(rapidjson::Writer<rapidjson::StringBuffer> &writer, const char *key, const T &value) {
   if constexpr (std::is_convertible_v<const T &, const char *>) {
      if (const char *const str = value; str != nullptr) {
         writer.Key(key);
         writer.String(str);
      }
   } else if constexpr (std::is_enum_v<T>) {
      write_json(writer, key, static_cast<std::underlying_type_t<T>>(value));
   } else {
      static_assert(std::is_arithmetic_v<T>, "write_json: no JSON type for this value");
      writer.Key(key);
      if constexpr (std::is_floating_point_v<T>) {
         writer.Double(value);
      } else if constexpr (std::is_signed_v<T>) {
         writer.Int64(value);
      } else {
         writer.Uint64(value);
      }
   }
}
