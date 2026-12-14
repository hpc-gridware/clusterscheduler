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
 * @brief Flag tests and flag updates on integral bit masks: has_all(), has_any(), set_bits(), clear_bits()
 *
 * They replace the former macros of uti/sge_bitfield.h (CS-3525): `ISSET(bits, mask)` and `VALID(mask, bits)` are
 * both `has_all(bits, mask)`, `SETBIT(mask, var)` is `var = set_bits(var, mask)` and `CLEARBIT(mask, var)` is
 * `var = clear_bits(var, mask)`. has_any() is the plain test `(bits & mask) != 0` (CS-3545); for a mask with a
 * single bit it gives the same result as has_all().
 *
 * The bit value and the mask may have different integral types, e.g. a `uint32_t` attribute and an `int` flag
 * constant, and either may be an unscoped enumeration, which stands for its underlying type. Both are converted to
 * their common type first, the type the built-in operators would use, so the result is the one of the plain
 * expression; a mask narrower than the value is widened before it is inverted, so clear_bits() never clears bits
 * above the width of the mask.
 */

#include <concepts>
#include <type_traits>

namespace ocs::uti {

/**
 * @brief An integral type or an unscoped enumeration, the types the built-in bit operators accept
 * @tparam T the type that is checked
 */
template <typename T>
concept BitOperand = std::integral<T> || (std::is_enum_v<T> && !std::is_scoped_enum_v<T>);

namespace detail {

/**
 * @brief The integral type a bit operand stands for: the type itself or the enumeration's underlying type
 * @tparam T integral type or unscoped enumeration
 */
template <BitOperand T>
struct bit_integral {
   using type = T;
};

/**
 * @brief The integral type a bit operand stands for, specialisation for an unscoped enumeration
 * @tparam T unscoped enumeration
 */
template <BitOperand T>
   requires std::is_enum_v<T>
struct bit_integral<T> {
   using type = std::underlying_type_t<T>;
};

/// common integral type in which a bit value and a mask are combined
template <BitOperand Bits, BitOperand Mask>
using bit_common_t = std::common_type_t<typename bit_integral<Bits>::type, typename bit_integral<Mask>::type>;

} // namespace detail

/**
 * @brief Tell whether every bit of a mask is set in a bit value
 * @tparam Bits integral type or unscoped enumeration of the bit value
 * @tparam Mask integral type or unscoped enumeration of the mask
 * @param bits the bit value that is tested, e.g. a job state
 * @param mask the bits that must all be set, e.g. a flag constant; an empty mask is always contained
 * @return true if `bits` contains all bits of `mask`
 */
template <BitOperand Bits, BitOperand Mask>
[[nodiscard]] constexpr bool
has_all(const Bits bits, const Mask mask) noexcept {
   using Common = detail::bit_common_t<Bits, Mask>;
   return (static_cast<Common>(bits) & static_cast<Common>(mask)) == static_cast<Common>(mask);
}

/**
 * @brief Tell whether at least one bit of a mask is set in a bit value
 * @tparam Bits integral type or unscoped enumeration of the bit value
 * @tparam Mask integral type or unscoped enumeration of the mask
 * @param bits the bit value that is tested, e.g. a job state
 * @param mask the bits of which one is enough, e.g. `JSUSPENDED | JSUSPENDED_ON_THRESHOLD`; an empty mask is never
 *             matched
 * @return true if `bits` and `mask` have a set bit in common
 */
template <BitOperand Bits, BitOperand Mask>
[[nodiscard]] constexpr bool
has_any(const Bits bits, const Mask mask) noexcept {
   using Common = detail::bit_common_t<Bits, Mask>;
   return (static_cast<Common>(bits) & static_cast<Common>(mask)) != Common{0};
}

/**
 * @brief Return a bit value with the bits of a mask set in addition
 *
 * The mask must not be wider than the bit value, so that no bit of it can get lost on the way back.
 *
 * @tparam Bits integral type of the bit value, also the type of the result
 * @tparam Mask integral type or unscoped enumeration of the mask
 * @param bits the bit value, e.g. a job state
 * @param mask the bits to set
 * @return `bits` with all bits of `mask` set
 */
template <std::integral Bits, BitOperand Mask>
   requires (sizeof(Mask) <= sizeof(Bits))
[[nodiscard]] constexpr Bits
set_bits(const Bits bits, const Mask mask) noexcept {
   using Common = detail::bit_common_t<Bits, Mask>;
   return static_cast<Bits>(static_cast<Common>(bits) | static_cast<Common>(mask));
}

/**
 * @brief Return a bit value with the bits of a mask cleared
 *
 * The mask must not be wider than the bit value, so that no bit of it can get lost on the way back.
 *
 * @tparam Bits integral type of the bit value, also the type of the result
 * @tparam Mask integral type or unscoped enumeration of the mask
 * @param bits the bit value, e.g. a job state
 * @param mask the bits to clear
 * @return `bits` with all bits of `mask` cleared, the other bits unchanged
 */
template <std::integral Bits, BitOperand Mask>
   requires (sizeof(Mask) <= sizeof(Bits))
[[nodiscard]] constexpr Bits
clear_bits(const Bits bits, const Mask mask) noexcept {
   using Common = detail::bit_common_t<Bits, Mask>;
   return static_cast<Bits>(static_cast<Common>(bits) & ~static_cast<Common>(mask));
}

} // namespace ocs::uti
