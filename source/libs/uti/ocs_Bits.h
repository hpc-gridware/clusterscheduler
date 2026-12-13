#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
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
 * @brief Flag tests and flag updates on integral bit masks: has_all(), set_bits(), clear_bits() (CS-3525)
 *
 * They replace the former macros of uti/sge_bitfield.h: `ISSET(bits, mask)` and `VALID(mask, bits)` are both
 * `has_all(bits, mask)`, `SETBIT(mask, var)` is `var = set_bits(var, mask)` and `CLEARBIT(mask, var)` is
 * `var = clear_bits(var, mask)`.
 *
 * The bit value and the mask may have different integral types, e.g. a `uint32_t` attribute and an `int` flag
 * constant. Both are converted to their common type first, the type the built-in operators would use, so the
 * result is the one of the plain expression; a mask narrower than the value is widened before it is inverted,
 * so clear_bits() never clears bits above the width of the mask.
 */

#include <concepts>
#include <type_traits>

namespace ocs::uti {

/**
 * @brief Tell whether every bit of a mask is set in a bit value
 * @tparam Bits integral type of the bit value
 * @tparam Mask integral type of the mask
 * @param bits the bit value that is tested, e.g. a job state
 * @param mask the bits that must all be set, e.g. a flag constant; an empty mask is always contained
 * @return true if `bits` contains all bits of `mask`
 */
template <std::integral Bits, std::integral Mask>
[[nodiscard]] constexpr bool
has_all(const Bits bits, const Mask mask) noexcept {
   using Common = std::common_type_t<Bits, Mask>;
   return (static_cast<Common>(bits) & static_cast<Common>(mask)) == static_cast<Common>(mask);
}

/**
 * @brief Return a bit value with the bits of a mask set in addition
 *
 * The mask must not be wider than the bit value, so that no bit of it can get lost on the way back.
 *
 * @tparam Bits integral type of the bit value, also the type of the result
 * @tparam Mask integral type of the mask
 * @param bits the bit value, e.g. a job state
 * @param mask the bits to set
 * @return `bits` with all bits of `mask` set
 */
template <std::integral Bits, std::integral Mask>
   requires (sizeof(Mask) <= sizeof(Bits))
[[nodiscard]] constexpr Bits
set_bits(const Bits bits, const Mask mask) noexcept {
   using Common = std::common_type_t<Bits, Mask>;
   return static_cast<Bits>(static_cast<Common>(bits) | static_cast<Common>(mask));
}

/**
 * @brief Return a bit value with the bits of a mask cleared
 *
 * The mask must not be wider than the bit value, so that no bit of it can get lost on the way back.
 *
 * @tparam Bits integral type of the bit value, also the type of the result
 * @tparam Mask integral type of the mask
 * @param bits the bit value, e.g. a job state
 * @param mask the bits to clear
 * @return `bits` with all bits of `mask` cleared, the other bits unchanged
 */
template <std::integral Bits, std::integral Mask>
   requires (sizeof(Mask) <= sizeof(Bits))
[[nodiscard]] constexpr Bits
clear_bits(const Bits bits, const Mask mask) noexcept {
   using Common = std::common_type_t<Bits, Mask>;
   return static_cast<Bits>(static_cast<Common>(bits) & ~static_cast<Common>(mask));
}

} // namespace ocs::uti
