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
 * @brief Module test of the flag functions of uti/ocs_Bits.h: has_all(), has_any(), set_bits() and clear_bits()
 *        (CS-3525, CS-3545)
 *
 * The functions are constexpr, so most expectations are checked at compile time as well; the runtime checks
 * use values the compiler cannot know, so that the code that runs in the daemons is exercised too.
 */

#include <cstdint>
#include <limits>

#include "uti/ocs_Bits.h"

#include "ocs_module_test.h"

namespace {

   constexpr int flag_a = 0x00000080;   ///< an int flag constant like JRUNNING
   constexpr int flag_b = 0x00000100;   ///< an int flag constant like JSUSPENDED

   static_assert(ocs::uti::has_all(uint32_t{0x180}, flag_a | flag_b));
   static_assert(!ocs::uti::has_all(uint32_t{0x080}, flag_a | flag_b));
   static_assert(ocs::uti::set_bits(uint32_t{0}, flag_a) == 0x80U);
   static_assert(ocs::uti::clear_bits(uint32_t{0x180}, flag_b) == 0x80U);
   static_assert(ocs::uti::clear_bits(UINT64_MAX, uint32_t{1}) == UINT64_MAX - 1);
   static_assert(ocs::uti::has_any(uint32_t{0x080}, flag_a | flag_b));
   static_assert(!ocs::uti::has_any(uint32_t{0x200}, flag_a | flag_b));
   static_assert(!ocs::uti::has_any(UINT32_MAX, 0));

   /// an unscoped enumeration of flags like the job hold targets MINUS_H_TGT_*
   enum test_flags { TF_ONE = 0x1, TF_TWO = 0x2, TF_BOTH = 0x3 };
   /// a scoped enumeration, which the functions do not accept
   enum class test_scoped : uint32_t { ONE = 1 };

   static_assert(ocs::uti::has_all(uint32_t{0x3}, TF_BOTH));
   static_assert(ocs::uti::has_any(TF_BOTH, TF_TWO));
   static_assert(ocs::uti::set_bits(uint32_t{0}, TF_TWO) == 0x2U);

   // set_bits() and clear_bits() refuse a mask that is wider than the bit value, it could lose bits
   template <typename Bits, typename Mask>
   concept settable = requires(Bits b, Mask m) { ocs::uti::set_bits(b, m); };
   template <typename Bits, typename Mask>
   concept clearable = requires(Bits b, Mask m) { ocs::uti::clear_bits(b, m); };
   static_assert(settable<uint32_t, int>);
   static_assert(settable<uint64_t, uint32_t>);
   static_assert(!settable<uint32_t, uint64_t>);
   static_assert(!clearable<uint32_t, uint64_t>);
   static_assert(!settable<double, int>);
   static_assert(settable<uint32_t, test_flags>);
   static_assert(!settable<uint32_t, test_scoped>);
   template <typename Bits, typename Mask>
   concept testable = requires(Bits b, Mask m) { ocs::uti::has_any(b, m); };
   static_assert(testable<uint32_t, test_flags>);
   static_assert(!testable<uint32_t, test_scoped>);

   /**
    * @brief Hide a value from the optimiser, so that a check runs on a runtime value
    * @tparam T type of the value
    * @param value the value
    * @return the same value, read through a volatile
    */
   template <typename T>
   T
   opaque(const T value) {
      volatile T v = value;
      return v;
   }

} // namespace

/**
 * @brief has_all() tells whether all bits of the mask are set, for 32 and 64 bit values
 */
static void
test_has_all() {
   const auto u32 = opaque<uint32_t>(0x00010180);
   CHECK(1, "uint32_t: a single set bit is contained", ocs::uti::has_all(u32, opaque<uint32_t>(0x80)));
   CHECK(2, "uint32_t: several set bits are contained", ocs::uti::has_all(u32, opaque<uint32_t>(0x00010100)));
   CHECK(3, "uint32_t: one missing bit of the mask is detected", !ocs::uti::has_all(u32, opaque<uint32_t>(0x81)));
   CHECK(4, "uint32_t: a clear single bit is not contained", !ocs::uti::has_all(u32, opaque<uint32_t>(0x400)));

   const auto u64 = opaque<uint64_t>(0x8000000100000001ULL);
   CHECK(5, "uint64_t: bits above 32 are contained", ocs::uti::has_all(u64, opaque<uint64_t>(0x8000000100000000ULL)));
   CHECK(6, "uint64_t: a clear bit above 32 is detected", !ocs::uti::has_all(u64, opaque<uint64_t>(1ULL << 40)));
}

/**
 * @brief The empty mask and the mask with all bits behave like the plain expression
 */
static void
test_empty_and_full_mask() {
   CHECK(10, "the empty mask is contained in 0", ocs::uti::has_all(opaque<uint32_t>(0), opaque<uint32_t>(0)));
   CHECK(11, "the empty mask is contained in any value", ocs::uti::has_all(opaque<uint64_t>(0x1234), opaque(0)));
   CHECK(12, "setting the empty mask changes nothing",
         ocs::uti::set_bits(opaque<uint32_t>(0x1234), opaque(0)) == 0x1234);
   CHECK(13, "clearing the empty mask changes nothing",
         ocs::uti::clear_bits(opaque<uint64_t>(0x1234), opaque(0)) == 0x1234);

   const auto all32 = opaque(std::numeric_limits<uint32_t>::max());
   const auto all64 = opaque(std::numeric_limits<uint64_t>::max());
   CHECK(14, "all 32 bits are contained in UINT32_MAX", ocs::uti::has_all(all32, all32));
   CHECK(15, "all 32 bits are not contained in UINT32_MAX - 1", !ocs::uti::has_all(opaque<uint32_t>(all32 - 1), all32));
   CHECK(16, "setting all 64 bits gives UINT64_MAX", ocs::uti::set_bits(opaque<uint64_t>(0), all64) == all64);
   CHECK(17, "clearing all 64 bits gives 0", ocs::uti::clear_bits(opaque<uint64_t>(0x1234), all64) == 0);
}

/**
 * @brief set_bits() and clear_bits() change only the bits of the mask
 */
static void
test_set_and_clear() {
   auto state = opaque<uint32_t>(flag_b);
   state = ocs::uti::clear_bits(state, flag_b);
   state = ocs::uti::set_bits(state, flag_a);
   CHECK(20, "suspended -> running: clear one flag, set another", state == static_cast<uint32_t>(flag_a));
   state = ocs::uti::set_bits(state, flag_a);
   CHECK(21, "setting a bit twice keeps the value", state == static_cast<uint32_t>(flag_a));
   state = ocs::uti::clear_bits(state, flag_b);
   CHECK(22, "clearing a clear bit keeps the value", state == static_cast<uint32_t>(flag_a));

   auto wide = opaque<uint64_t>(1ULL << 63);
   wide = ocs::uti::set_bits(wide, opaque<uint64_t>(1));
   CHECK(23, "uint64_t: setting bit 0 keeps bit 63", wide == ((1ULL << 63) | 1));
   wide = ocs::uti::clear_bits(wide, opaque<uint64_t>(1ULL << 63));
   CHECK(24, "uint64_t: clearing bit 63 keeps bit 0", wide == 1);
}

/**
 * @brief Mixed types: the operation is done in the common type, as the built-in operators would do it
 */
static void
test_mixed_types() {
   const auto u32 = opaque<uint32_t>(0x180);
   CHECK(30, "uint32_t value, int mask", ocs::uti::has_all(u32, opaque(flag_a | flag_b)));
   CHECK(31, "int value, uint32_t mask", ocs::uti::has_all(opaque(flag_a | flag_b), opaque<uint32_t>(0x100)));
   CHECK(32, "uint64_t value, int mask", ocs::uti::has_all(opaque<uint64_t>(0x100000180ULL), opaque(flag_a)));
   CHECK(33, "uint64_t value, uint32_t mask with bit 31",
         ocs::uti::has_all(opaque<uint64_t>(0x80000000ULL), opaque<uint32_t>(0x80000000U)));
   CHECK(34, "uint64_t value, int mask with all bits (-1 widens to all 64 bits)",
         !ocs::uti::has_all(opaque<uint64_t>(0xffffffffULL), opaque(-1)));

   CHECK(35, "clear an int flag in a uint64_t keeps the high bits",
         ocs::uti::clear_bits(opaque<uint64_t>(0xffffffff00000180ULL), opaque(flag_a)) == 0xffffffff00000100ULL);
   CHECK(36, "clear a uint32_t mask in a uint64_t keeps the high bits",
         ocs::uti::clear_bits(opaque<uint64_t>(0xffffffff00000180ULL), opaque<uint32_t>(0x80)) ==
            0xffffffff00000100ULL);
   CHECK(37, "set an int flag in a uint64_t", ocs::uti::set_bits(opaque<uint64_t>(1ULL << 40), opaque(flag_b)) ==
                                                 ((1ULL << 40) | 0x100));
   CHECK(38, "set a uint32_t mask in an int", ocs::uti::set_bits(opaque(flag_a), opaque<uint32_t>(0x100)) == 0x180);
}

/**
 * @brief has_any() tells whether at least one bit of the mask is set, for 32 and 64 bit values and mixed types
 */
static void
test_has_any() {
   const auto u32 = opaque<uint32_t>(0x00010180);
   CHECK(40, "uint32_t: a single set bit is found", ocs::uti::has_any(u32, opaque<uint32_t>(0x80)));
   CHECK(41, "uint32_t: one set bit of several is enough", ocs::uti::has_any(u32, opaque<uint32_t>(0x501)));
   CHECK(42, "uint32_t: no common bit gives false", !ocs::uti::has_any(u32, opaque<uint32_t>(0x600)));
   CHECK(43, "the empty mask is never matched", !ocs::uti::has_any(opaque<uint32_t>(UINT32_MAX), opaque(0)));
   CHECK(44, "uint64_t: a set bit above 32 is found",
         ocs::uti::has_any(opaque<uint64_t>(1ULL << 40), opaque<uint64_t>((1ULL << 40) | 1)));
   CHECK(45, "uint64_t value, int mask with all bits finds the low bits",
         ocs::uti::has_any(opaque<uint64_t>(0x1ULL), opaque(-1)));
   CHECK(46, "has_any equals has_all for a single bit mask",
         ocs::uti::has_any(u32, opaque(flag_b)) == ocs::uti::has_all(u32, opaque(flag_b)) &&
            ocs::uti::has_any(u32, opaque(0x200)) == ocs::uti::has_all(u32, opaque(0x200)));
}

/**
 * @brief The functions accept unscoped enumerations as value and as mask, like the built-in operators
 */
static void
test_unscoped_enum() {
   CHECK(50, "has_all with an enum mask", ocs::uti::has_all(opaque<uint32_t>(0x7), TF_BOTH));
   CHECK(51, "has_all detects a missing bit of an enum mask", !ocs::uti::has_all(opaque<uint32_t>(0x1), TF_BOTH));
   CHECK(52, "has_any with an enum value and an int mask", ocs::uti::has_any(opaque(TF_BOTH), opaque(0x2)));
   CHECK(53, "set_bits with an enum mask", ocs::uti::set_bits(opaque<uint32_t>(0x4), TF_ONE) == 0x5U);
   CHECK(54, "clear_bits with an enum mask keeps the high bits",
         ocs::uti::clear_bits(opaque<uint64_t>(0xffffffff00000003ULL), TF_TWO) == 0xffffffff00000001ULL);
}

/**
 * @brief Module-test entry point of the flag functions
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"BITS-01", "has_all() (CS-3525)",
       "has_all() is true exactly when every bit of the mask is set in the value",
       {"test single and several bits of a uint32_t", "test bits above 32 of a uint64_t"},
       "contained masks give true, a mask with one clear bit gives false",
       {}, {1, 2, 3, 4, 5, 6}, test_has_all},
      {"BITS-02", "empty and full mask (CS-3525)",
       "the empty mask is always contained and changes nothing, the full mask covers every bit",
       {"test, set and clear the empty mask", "test, set and clear the mask with all bits"},
       "the results equal the plain bit expressions",
       {}, {10, 11, 12, 13, 14, 15, 16, 17}, test_empty_and_full_mask},
      {"BITS-03", "set_bits() and clear_bits() (CS-3525)",
       "set_bits() and clear_bits() return the value with only the bits of the mask changed",
       {"suspend/resume sequence on a uint32_t state", "set twice, clear a clear bit", "bits 0 and 63 of a uint64_t"},
       "only the bits of the mask change",
       {}, {20, 21, 22, 23, 24}, test_set_and_clear},
      {"BITS-04", "mixed types (CS-3525)",
       "value and mask of different integral types are combined in their common type",
       {"uint32_t/int, int/uint32_t, uint64_t/int and uint64_t/uint32_t combinations"},
       "the results equal the built-in operators, clearing never touches bits above the mask's width",
       {}, {30, 31, 32, 33, 34, 35, 36, 37, 38}, test_mixed_types},
      {"BITS-05", "has_any() (CS-3545)",
       "has_any() is true exactly when the value and the mask have a set bit in common",
       {"test single and several bits of a uint32_t, bits above 32 of a uint64_t, the empty mask"},
       "one common bit gives true, no common bit and the empty mask give false",
       {}, {40, 41, 42, 43, 44, 45, 46}, test_has_any},
      {"BITS-06", "unscoped enumerations (CS-3545)",
       "an unscoped enumeration stands for its underlying type, as value and as mask",
       {"test, set and clear with enum masks and an enum value"},
       "the results equal the built-in operators",
       {}, {50, 51, 52, 53, 54}, test_unscoped_enum},
   });
}
