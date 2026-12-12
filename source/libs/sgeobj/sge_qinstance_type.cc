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
 * @brief The queue type: which kinds of job a queue accepts
 *
 * Two of the four types are stored bits of `QU_qtype`; parallel and
 * checkpointing are derived from whether the queue references a PE or a
 * checkpointing environment.
 *
 * @see sge_qinstance_type.h
 */

#include "uti/sge_rmon_macros.h"

#include "tom/ocs_Types.h"

#include "sgeobj/parse.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_qinstance_type.h"
#include "sgeobj/sge_utility.h"
#include "tom/ocs_Element.h"

#include "msg_common.h"

/// Debug layer the queue type traces are written to
#define QINSTANCE_TYPE_LAYER TOP_LAYER

/**
 * @brief Is a type bit of a queue instance set?
 *
 * On the scheduler's hot path; it has no trace frame, as before.
 *
 * @param this_elem the queue instance to check
 * @param type the bits to test, #BQ or #IQ
 * @return true when one of the bits is set
 */
static bool
qinstance_has_type(const ocs::tom::ConstElement<ocs::tom::QU> this_elem, const uint32_t type) {
   bool ret = false;

   if (this_elem.get<QU_qtype>() & type) {
      ret = true;
   }
   return ret;
}

/**
 * @brief Append the names of queue type bits, as the cluster queue attribute is written
 *
 * The names of the set bits are separated by a blank; if no bit is set, `NONE` is appended.
 *
 * @param out the string to append to; its content is kept
 * @param qtype bitmask
 * @return @p out
 *
 * @note MT-NOTE: ocs_qtype_append() is MT safe
 */
std::string &
ocs_qtype_append(std::string &out, const uint32_t qtype) {
   uint32_t bitmask = 1;
   bool qtype_defined = false;

   for (const char *const *ptr = queue_types; *ptr != nullptr; ptr++) {
      if (bitmask & qtype) {
         if (qtype_defined) {
            out.push_back(' ');
         }
         out.append(*ptr);
         qtype_defined = true;
      }
      bitmask <<= 1;
   }
   if (!qtype_defined) {
      out.append("NONE");
   }
   return out;
}

/**
 * @brief Append the names of queue type bits to a dstring, a bridge over ocs_qtype_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param qtype bitmask
 * @param string dynamic string, may be nullptr
 * @return the text of @p string, nullptr if @p string is nullptr
 */
const char *
qtype_append_to_dstring(const uint32_t qtype, dstring *string) {
   const char *ret = nullptr;

   if (string != nullptr) {
      std::string text;
      ret = sge_dstring_append(string, ocs_qtype_append(text, qtype).c_str());
   }
   return ret;
}

/**
 * @brief Append the names of queue type bits, as the queue instance's own type field is written
 *
 * Each name of a set bit is followed by a blank, so the text of a queue with types ends with a blank; without a
 * bit `NONE` is appended. This is the long form of ocs_qinstance_print_qtype_append() and the spooled form of
 * `QU_qtype`; the cluster queue attribute (`AQTLIST_value`) is written without the trailing blank by
 * ocs_qtype_append().
 *
 * @param out the string to append to; its content is kept
 * @param qtype the bit field
 * @return @p out
 *
 * @note MT-NOTE: ocs_qinstance_qtype_append() is MT safe
 */
std::string &
ocs_qinstance_qtype_append(std::string &out, const uint32_t qtype) {
   uint32_t bitmask = 1;
   bool qtype_defined = false;

   for (const char *const *ptr = queue_types; *ptr != nullptr; ptr++) {
      if (bitmask & qtype) {
         qtype_defined = true;
         out.append(*ptr).push_back(' ');
      }
      bitmask <<= 1;
   }
   if (!qtype_defined) {
      out.append("NONE");
   }
   return out;
}

/**
 * @brief Append the names of queue type bits to a dstring, a bridge over ocs_qinstance_qtype_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param qtype the bit field
 * @param[out] string receives the text, appended; may be nullptr
 * @return the resulting text, nullptr if @p string is nullptr
 */
const char *
ocs_qinstance_qtype_append_to_dstring(const uint32_t qtype, dstring *string) {
   const char *ret = nullptr;

   if (string != nullptr) {
      std::string text;
      ret = sge_dstring_append(string, ocs_qinstance_qtype_append(text, qtype).c_str());
   }
   return ret;
}

/**
 * @brief Append a queue's type as qstat prints it
 *
 * The abbreviated form additionally shows `P` for a parallel queue and `C` for a checkpointing one, which the
 * long form does not - those two are derived from references, not from the stored bits. The long form is
 * ocs_qinstance_qtype_append() of the queue's bits.
 *
 * @param out the string to append to; its content is kept
 * @param this_elem the queue instance to read, may be an empty handle, nothing is appended then
 * @param only_first_char true for the one letter per type form, false for the names
 * @return @p out
 *
 * @note MT-NOTE: ocs_qinstance_print_qtype_append() is MT safe
 */
std::string &ocs_qinstance_print_qtype_append(std::string &out, const ocs::tom::ConstElement<ocs::tom::QU> this_elem,
                                              const bool only_first_char) {
   if (this_elem) {
      if (!only_first_char) {
         ocs_qinstance_qtype_append(out, this_elem.get<QU_qtype>());
      } else {
         uint32_t bitmask = 1;
         bool qtype_defined = false;

         for (const char *const *ptr = queue_types; *ptr != nullptr; ptr++) {
            if (bitmask & this_elem.get<QU_qtype>()) {
               qtype_defined = true;
               out.push_back((*ptr)[0]);
            }
            bitmask <<= 1;
         }
         if (qinstance_is_parallel_queue(this_elem)) {
            out.push_back('P');
            qtype_defined = true;
         }
         if (qinstance_is_checkpointing_queue(this_elem)) {
            out.push_back('C');
            qtype_defined = true;
         }
         if (!qtype_defined) {
            out.push_back('N');
         }
      }
   }
   return out;
}


/**
 * @brief Append a queue's type as qstat prints it to a dstring, a bridge over ocs_qinstance_print_qtype_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param this_elem the queue instance to read, may be an empty handle
 * @param[out] string receives the text, appended; may be nullptr
 * @param only_first_char true for the one letter per type form, false for the names
 * @return always true
 */
bool qinstance_print_qtype_to_dstring(const ocs::tom::ConstElement<ocs::tom::QU> this_elem, dstring *string,
                                      const bool only_first_char) {
   if (this_elem && string != nullptr) {
      std::string text;
      sge_dstring_append(string, ocs_qinstance_print_qtype_append(text, this_elem, only_first_char).c_str());
   }
   return true;
}


/**
 * @brief Parse a queue type list as the queue instance's own type field takes it
 *
 * An empty or missing value is no type, it is not an error. The bit parser
 * reports nothing (it gets no answer list); a value with a bad name yields
 * false and the bits understood before that name, which are stored all the
 * same.
 *
 * @param value the type names, as an administrator wrote them, or nullptr
 * @return whether the value was understood, and the bits to store in either case
 *
 * @note MT-NOTE: ocs_qinstance_qtype_parse() is not MT safe, as sge_parse_bitfield_str() is not
 */
std::pair<bool, uint32_t>
ocs_qinstance_qtype_parse(const char *value) {
   DENTER(QINSTANCE_TYPE_LAYER);

   bool ret = true;
   uint32_t type = 0;

   if (value != nullptr && *value != 0) {
      if (!sge_parse_bitfield_str(value, queue_types, &type, "queue type", nullptr, true)) {
         ret = false;
      }
   }
   DRETURN(std::make_pair(ret, type));
}


/**
 * @brief Is this a batch queue?
 *
 * @param this_elem the queue instance to check
 * @return true when the #BQ bit is set
 */
bool qinstance_is_batch_queue(const ocs::tom::ConstElement<ocs::tom::QU> this_elem) {
   return qinstance_has_type(this_elem, BQ);
}

/**
 * @brief Is this an interactive queue?
 *
 * @param this_elem the queue instance to check
 * @return true when the #IQ bit is set
 */
bool qinstance_is_interactive_queue(const ocs::tom::ConstElement<ocs::tom::QU> this_elem) {
   return qinstance_has_type(this_elem, IQ);
}

/**
 * @brief Is this a checkpointing queue?
 *
 * @param this_elem the queue instance to check
 * @return true when it references a checkpointing environment
 */
bool qinstance_is_checkpointing_queue(const ocs::tom::ConstElement<ocs::tom::QU> this_elem) {
   return qinstance_is_a_ckpt_referenced(this_elem);
}

/**
 * @brief Is this a parallel queue?
 *
 * @param this_elem the queue instance to check
 * @return true when it references a parallel environment
 */
bool qinstance_is_parallel_queue(const ocs::tom::ConstElement<ocs::tom::QU> this_elem) {
   return qinstance_is_a_pe_referenced(this_elem);
}
