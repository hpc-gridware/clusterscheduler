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
 * @brief Range lists: compact sets of numbers such as array task ids
 *
 * A range is a `min`-`max`-`step` triple (`RN`); a range list holds
 * several of them and is kept sorted in descending order with no two ranges
 * overlapping. That representation is what lets an array job with a million
 * tasks be stored, spooled and printed as `1-1000000:1` instead of a million
 * elements.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "sgeobj/sge_range.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

/// Characters separating two ranges in a textual range list
#define RANGE_SEPARATOR_CHARS ","
/// Debug layer the range list traces are written to
#define RANGE_LAYER BASIS_LAYER


static bool range_is_overlapping(ocs::tom::ConstElement<ocs::tom::RN> range1,
                                 ocs::tom::ConstElement<ocs::tom::RN> range2);
static void ocs_range_list_insert_id(ocs::tom::List<ocs::tom::RN> list, uint32_t id);

/**
 * @brief Merge a range into a range list that is kept in descending order without overlaps
 *
 * The list is created if it does not exist yet. The range is taken over: it
 * is either linked into the list or, when the list covers it already or it
 * was merged into a range of the list, freed.
 *
 * @param r the range (`RN`), which the function takes over
 * @param rl in-out: the `RN` list, created if the handle is empty
 *
 * @note MT-NOTE: expand_range_list() is MT safe
 */
static void expand_range_list(ocs::tom::ElementPtr<ocs::tom::RN> &&r, ocs::tom::ListPtr<ocs::tom::RN> &rl) {
   DENTER(TOP_LAYER);

   const auto rmin = r->get<RN_min>();
   const auto rmax = r->get<RN_max>();
   const auto rstep = r->get<RN_step>();

   /* create list */
   if (!rl) {
      rl = ocs::tom::ListPtr<ocs::tom::RN>::create("ranges");
   }
   const auto list = *rl;

   if (!list.empty()) {
      auto ep = list.front();
      while (ep) {

         if (rstep != ep.get<RN_step>() || rstep > 1 || ep.get<RN_step>() > 1) {
            list.push_front(std::move(r));
            break;
         } else if (rmin > ep.get<RN_max>()) {

            /*
             ** r and ep are non-overlapping and r is to be
             ** sorted ahead of ep.
             */
            list.push_front(std::move(r));
            break;

         } else if (rmax < ep.get<RN_min>()) {
            /*
             ** r and ep are non-overlapping and r is to be
             ** sorted after ep ==> go for the next iteration
             */
            ep = ep.next();
            if (!ep) {
               /* We are at the end of the list ==> append r */
               list.push_back(std::move(r));
            }

            continue;

         } else if ((rmax <= ep.get<RN_max>()) &&
                    (rmin >= ep.get<RN_min>())) {

            /*
             ** r is fully contained within ep ==> delete it
             */
            r.reset();
            break;

         } else if (rmin < ep.get<RN_min>()) {

            /*
             ** ep is either fully contained within r
             ** or r overlaps ep at ep's bottom ==>
             ** overwrite ep and see if further list elements
             ** are covered also;
             */
            if (rmax > ep.get<RN_max>()) {
               /* r contains ep */
               ep.set<RN_max>(rmax);
            }
            ep.set<RN_min>(rmin);

            /* we're already sure we can free r */
            r.reset();
            const auto rr = ep;
            ep = ep.next();
            while (ep) {
               if (rmin < ep.get<RN_min>()) {

                  /* it also contains this one */
                  const auto covered = ep;
                  ep = ep.next();
                  list.erase(covered);

               } else if (rmin <= ep.get<RN_max>()) {

                  /* these overlap ==> glue them */
                  rr.set<RN_min>(ep.get<RN_min>());

                  const auto glued = ep;
                  ep = ep.next();
                  list.erase(glued);
                  break;

               } else {
                  /* they are non overlapping */
                  break;
               }

               ep = ep.next();
            }

            /* we're now sure we inserted it */
            break;
         } else if (rmax > ep.get<RN_max>()) {
            /*
             ** r and ep overlap and r starts above ep
             ** ==> glue them
             */
            ep.set<RN_max>(rmax);
            r.reset();
            break;
         }
      }
   } else {
      list.push_back(std::move(r));
   }

   DRETURN_VOID;
}

/**
 * @brief Correct end of a range element
 *
 * This function modifies the the 'end' id of the 'this_range'
 * element if it is not correct. After the modification the
 * 'end' id is the last valid id which is part of the range.
 *
 * @code
 * 1-6:2 (1,3,5) will be modified to 1-5:2
 * @endcode
 *
 * @param this_range the range (`RN`); an empty handle is a no-op
 *
 * @note 'this_range' will be modified
 */
void range_correct_end(const ocs::tom::Element<ocs::tom::RN> this_range) {
   DENTER(RANGE_LAYER);
   if (this_range) {
      uint32_t start, end, step;

      range_get_all_ids(this_range, &start, &end, &step);
      if (step > 0) {
         if ((end - start) % step) {
            const uint32_t factor = (end - start) / step;

            end = start + factor * step;
            range_set_all_ids(this_range, start, end, step);
         }
      } else {
         step = end - start;
      }
      range_set_all_ids(this_range, start, end, step);
   }
   DRETURN_VOID;
}

/**
 * @brief Do two ranges interleave?
 *
 * True will be returned when the given ranges interleave. This
 * does not necessaryly mean that certain ids exist in both ranges.
 *
 * @code
 * 1-5:3    4-10:7      => true
 * 1-5:3    5-10:6      => true
 * 1-5:3    6-10:4      => false
 * @endcode
 *
 * @param this_elem the first range (`RN`)
 * @param range the second range (`RN`)
 *
 * @return false or true; false if one of the handles is empty
 *
 * @note MT-NOTE: range_is_overlapping() is MT safe
 */
static bool range_is_overlapping(const ocs::tom::ConstElement<ocs::tom::RN> this_elem,
                                 const ocs::tom::ConstElement<ocs::tom::RN> range) {
   DENTER(RANGE_LAYER);

   bool ret = false;

   if (this_elem && range) {
      uint32_t start1, end1, step1;
      uint32_t start2, end2, step2;

      range_get_all_ids(this_elem, &start1, &end1, &step1);
      range_get_all_ids(range, &start2, &end2, &step2);
      if (end1 >= start2) {
         ret = true;
      }
   }
   DRETURN(ret);
}

/**
 * @brief (Re)initialize a range list
 *
 * 'this_list' will be created if it does not exist. If it already
 * exists all elements contained in this list will be removed.
 *
 * @param this_list in-out: the RN list; afterwards an empty list
 * @param answer_list Pointer to a AN-list or nullptr; unused since creating the list throws on a lack
 *                    of memory instead of failing
 */
void range_list_initialize(ocs::tom::ListPtr<ocs::tom::RN> &this_list,
                           [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(RANGE_LAYER);
   if (this_list) {
      const auto list = *this_list;
      auto next_range = list.front();

      while (next_range) {
         const auto range = next_range;

         next_range = range.next();
         list.erase(range);
      }
   } else {
      this_list = ocs::tom::ListPtr<ocs::tom::RN>::create("");
   }
   DRETURN_VOID;
}


/**
 * @brief Determines the number of ids
 *
 * This function determines the number of ids contained
 * in 'this_list'. If 'this_list' is nullptr then 0 will be returned.
 *
 * @code
 * 1-5:2, 7-10:3, 20-23:1 (1, 3, 5, 7, 10, 20, 21, 22, 23) => 9
 * @endcode
 *
 * @param this_list RN list, may be an empty handle
 *
 * @return number of ids
 *
 * @note MT-NOTE: range_list_get_number_of_ids() is MT safe
 */
uint32_t range_list_get_number_of_ids(const ocs::tom::ConstList<ocs::tom::RN> this_list) {
   DENTER(RANGE_LAYER);
   uint32_t ret = 0;

   for (const auto range : this_list) {
      ret += range_get_number_of_ids(range);
   }
   DRETURN(ret);
}


/**
 * @brief Count the distinct id values in a single RN range element.
 *
 * Computes @c 1 + (max - min) / step using unsigned integer division.
 * Integer division truncates towards zero, so a stored @c max that falls off
 * the step grid is silently ignored and the result is still correct.
 * Example: [1, 6, 2] → @c 1 + (6-1)/2 = 3  (ids: 1, 3, 5).
 *
 * @pre @p this_elem must have a non-zero step (i.e. it must have been
 *      initialised via range_set_all_ids()).  Calling this on a freshly
 *      created zeroed element (step == 0) causes division by zero.
 *
 * @param this_elem  The RN element to query.
 * @return           Number of distinct ids in the range.
 *
 * @see range_correct_end
 * @see range_list_get_number_of_ids
 */
uint32_t range_get_number_of_ids(const ocs::tom::ConstElement<ocs::tom::RN> this_elem) {
   DENTER(RANGE_LAYER);

   uint32_t start, end, step;

   range_get_all_ids(this_elem, &start, &end, &step);
   const uint32_t ret = 1 + (end - start) / step;
   DRETURN(ret);
}

/**
 * @brief Append a range list
 *
 * Appends all ranges given in @p this_list, separated by commas. For an empty handle the word `UNDEFINED` is
 * appended. If @p ignore_step is true, the step size of all ranges is suppressed. See ocs_range_append() for the
 * comma in front of the first range.
 *
 * @param out the string to append to; its content is kept
 * @param this_list RN list, may be an empty handle
 * @param ignore_step ignore step for printing
 * @param comma_as_separator use the format 1,2,3 instead of 1-2:
 * @param print_always_as_range even if the range has only one id
 * @return @p out
 *
 * @note MT-NOTE: ocs_range_list_append() is MT safe
 */
std::string &ocs_range_list_append(std::string &out, const ocs::tom::ConstList<ocs::tom::RN> this_list,
                                   const bool ignore_step, const bool comma_as_separator,
                                   const bool print_always_as_range) {
   DENTER(RANGE_LAYER);
   if (this_list) {
      for (const auto range : this_list) {
         uint32_t start, end, step;

         range_get_all_ids(range, &start, &end, &step);
         ocs_range_append(out, start, end, step, ignore_step, comma_as_separator, print_always_as_range);
      }
   } else {
      out.append("UNDEFINED");
   }
   DRETURN(out);
}

/**
 * @brief Render a range list, see ocs_range_list_append()
 *
 * @param this_list RN list, may be an empty handle
 * @param ignore_step ignore step for printing
 * @param comma_as_separator use the format 1,2,3 instead of 1-2:
 * @param print_always_as_range even if the range has only one id
 * @return the text; empty for a list without ranges
 *
 * @note MT-NOTE: ocs_range_list_text() is MT safe
 */
std::string ocs_range_list_text(const ocs::tom::ConstList<ocs::tom::RN> this_list, const bool ignore_step,
                                const bool comma_as_separator, const bool print_always_as_range) {
   std::string out;
   ocs_range_list_append(out, this_list, ignore_step, comma_as_separator, print_always_as_range);
   return out;
}

/**
 * @brief Append a range list to a dstring, a bridge over ocs_range_list_append()
 *
 * Goes with its last caller (CS-3463). A list without ranges appends nothing, so the text of an untouched
 * dynamic dstring stays nullptr, as before.
 *
 * @param this_list RN list, may be an empty handle
 * @param string dynamic string; nothing happens for nullptr
 * @param ignore_step ignore step for printing
 * @param comma_as_separator use the format 1,2,3 instead of 1-2:
 * @param print_always_as_range even if the range has only one id
 * @return nothing
 */
void range_list_print_to_string(const ocs::tom::ConstList<ocs::tom::RN> this_list, dstring *string,
                                const bool ignore_step, const bool comma_as_separator,
                                const bool print_always_as_range) {
   if (string != nullptr) {
      // ocs_range_append() puts a comma in front of a range when its string is not empty; a one character stand-in
      // for what the dstring holds already gives the first range the comma it got before, and is cut off again
      std::string text(string->length > 0 ? "-" : "");
      const size_t held = text.size();
      ocs_range_list_append(text, this_list, ignore_step, comma_as_separator, print_always_as_range);
      if (text.size() > held) {
         sge_dstring_append(string, text.c_str() + held);
      }
   }
}


/**
 * @brief First id contained in the list
 *
 * The first id of the first range element of the list will
 * be returned. If 'range_list' is nullptr or empty 0 will be
 * returned and 'answer_list' will be filled with an error
 * message.
 *
 * @param range_list RN list, may be an empty handle
 * @param answer_list Pointer to an AN list
 *
 * @return First id or 0
 *
 * @note MT-NOTE: range_list_get_first_id() is MT safe
 *
 * @see #range_list_get_last_id
 */
uint32_t range_list_get_first_id(const ocs::tom::ConstList<ocs::tom::RN> range_list,
                                 ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(RANGE_LAYER);

   uint32_t start = 0;
   const auto range = range_list.front();

   if (range) {
      uint32_t end, step;

      range_get_all_ids(range, &start, &end, &step);
   } else {
      answer_list_add(answer_list, "range_list containes no elements",
                      STATUS_ERROR1, ANSWER_QUALITY_ERROR);
   }
   DRETURN(start);
}


/**
 * @brief Returns last id contained in the list
 *
 * The last id of the last range element of the list will be
 * returned. If 'range_list' is nullptr or empty 0 will be
 * returned and 'answer_list' will be filled with an error
 * message.
 *
 * @param range_list RN list, may be an empty handle
 * @param answer_list Pointer to an AN list
 *
 * @return Last id or 0
 *
 * @see #range_list_get_first_id
 */
uint32_t range_list_get_last_id(const ocs::tom::ConstList<ocs::tom::RN> range_list,
                                ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(RANGE_LAYER);

   uint32_t end = 0;
   const auto range = range_list.back();

   if (range) {
      uint32_t start, step;
      range_get_all_ids(range, &start, &end, &step);
   } else {
      answer_list_add(answer_list, "range_list containes no elements",
                      STATUS_ERROR1, ANSWER_QUALITY_ERROR);
   }
   DRETURN(end);
}


/**
 * @brief Return average of all numbers in range
 *
 * The average of all numbers in the range is returned. For an empty
 * range 0 is returned.
 *
 * @param this_list RN list, may be an empty handle
 * @param upperbound This is used as range upperbound if non-0
 *
 * @return the average
 *
 * @note MT-NOTES: range_list_get_average() is MT safe
 */
double range_list_get_average(const ocs::tom::ConstList<ocs::tom::RN> this_list, const uint32_t upperbound) {
   double sum = 0.0;
   int n = 0;

   for (const auto range : this_list) {
      uint32_t min, max, step;

      range_get_all_ids(range, &min, &max, &step);
      if (upperbound != 0) {
         max = std::min(max, upperbound);
      }
      for (uint32_t id = min; id <= max; id += step) {
         sum += id;
         n++;
      }
   }
   return (n > 0) ? (sum / n) : 0;
}


/**
 * @brief Makes lists fit as a fiddle
 *
 * After a call to this function 'range_list' fulfills
 * following conditions:
 *    (1) all ids are in ascending order
 *    (2) each id is contained in the list only once
 *    (3) ids are grouped so that a min of range elements exist
 *
 * @code
 * 12-12:7,1-7:1,3-5:2,14-16:2   => 1-7:1,12-16:2
 * @endcode
 *
 * @param range_list RN list; nothing happens for an empty handle
 * @param answer_list Pointer to an AN list
 * @param correct_end if true, range_list is treated as id enumeration
 *
 * @note range_list will be modified
 *
 * @note MT-NOTE: range_list_sort_uniq_compress() is MT safe
 */
void range_list_sort_uniq_compress(const ocs::tom::List<ocs::tom::RN> range_list,
                                   ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const bool correct_end) {
   DENTER(RANGE_LAYER);
   if (range_list) {
      /*
       * Sort the incomming stuff
       */
      range_list.sort<ocs::tom::asc<RN_min>>();

      /*
       * Remove overlapping ranges
       */
      auto tmp_list = ocs::tom::ListPtr<ocs::tom::RN>::create("");
      if (tmp_list) {
         for (auto range1 = range_list.front(); range1; range1 = range1.next()) {
            auto next_range2 = range1.next();

            if (correct_end) {
               range_correct_end(range1);
            }
            while (next_range2) {
               const auto range2 = next_range2;

               next_range2 = range2.next();
               if (correct_end) {
                  range_correct_end(range2);
               }
               if (range_is_overlapping(range1, range2)) {
                  tmp_list->push_back(range_list.extract(range2));
               } else {
                  break;
               }
            }
         }

         /*
          * Insert all removed entries at the correct position
          */
         for (const auto range1 : *tmp_list) {
            uint32_t start1, end1, step1;

            range_get_all_ids(range1, &start1, &end1, &step1);
            for (; start1 <= end1; start1 += step1) {
               ocs_range_list_insert_id(range_list, start1);
            }
         }

         tmp_list.reset();

         /*
          * Join sequenced ranges
          */
         range_list_compress(range_list);
      } else {
         answer_list_add(answer_list, "unable to create range list",
                         STATUS_ERROR1, ANSWER_QUALITY_ERROR);
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Joins sequenced ranges within a list
 *
 * Consecutive ranges within the list will be joined by this
 * function. Following pre-conditions have to be fulfilled, so
 * that this function works correctly:
 *    (1) ids have to be in ascending order
 *    (2) Only the first/last id of a range may be contained
 *        in the predecessor/successor range
 *
 * @code
 * 1-3:1,4-5:1,6-8:2,8-10:2   => 1-5:1,6-10:2
 * @endcode
 *
 * @param range_list RN list; nothing happens for an empty handle
 *
 * @note 'range_list' will be modified
 *
 * @note MT-NOTE: range_list_compress() is MT safe
 */
void range_list_compress(const ocs::tom::List<ocs::tom::RN> range_list) {
   DENTER(RANGE_LAYER);
   if (range_list) {
      auto next_range1 = range_list.front();
      auto next_range2 = next_range1.next();

      while (next_range1 && next_range2) {
         const auto range1 = next_range1;
         const auto range2 = next_range2;
         uint32_t start1, end1, step1;
         uint32_t start2, end2, step2;

         range_get_all_ids(range1, &start1, &end1, &step1);
         range_get_all_ids(range2, &start2, &end2, &step2);
         if (end1 + step1 == start2 && step1 == step2) {
            end1 = end2;
            step1 = step2;
            range_set_all_ids(range1, start1, end1, step1);
            range_list.erase(range2);
            next_range1 = range1;
         } else if (start1 == end1 && step1 == 1 && end1 == start2 - step2) {
            end1 = end2;
            step1 = step2;
            range_set_all_ids(range1, start1, end1, step1);
            range_list.erase(range2);
            next_range1 = range1;
         } else if (start2 == end2 && step2 == 1 && end1 + step1 == end2) {
            end1 = end2;
            range_set_all_ids(range1, start1, end1, step1);
            range_list.erase(range2);
            next_range1 = range1;
         } else if (start1 == end1 && start2 == end2 && step1 == step2 &&
                    step1 == 1) {
            end1 = start2;
            step1 = end1 - start1;
            range_set_all_ids(range1, start1, end1, step1);
            range_list.erase(range2);
            next_range1 = range1;
         } else {
            next_range1 = range1.next();
         }
         next_range2 = next_range1.next();
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Is id contained in range list?
 *
 * True is returned by this function if 'id' is part of at least
 * one range element of 'range_list'
 *
 * @param range_list RN list, may be an empty handle
 * @param id id
 *
 * @return true or false
 *
 * @note MT-NOTE: range_list_is_id_within() is MT safe
 */
bool range_list_is_id_within(const ocs::tom::ConstList<ocs::tom::RN> range_list, const uint32_t id) {
   DENTER(RANGE_LAYER);
   bool ret = false;

   for (const auto range : range_list) {
      if (range_is_id_within(range, id)) {
         ret = true;
         break;
      }
   }
   DRETURN(ret);
}


/**
 * @brief Has id less than x
 *
 * Is at least one id in the "range_list" less than "id"
 *
 * @param range_list RN list, may be an empty handle
 * @param id number
 *
 * @return true or false
 */
bool range_list_containes_id_less_than(const ocs::tom::ConstList<ocs::tom::RN> range_list, const uint32_t id) {
   DENTER(RANGE_LAYER);

   bool ret = false;

   for (const auto range : range_list) {
      if (range_containes_id_less_than(range, id)) {
         ret = true;
         break;
      }
   }
   DRETURN(ret);
}


/**
 * @brief Check if id lists containes ids
 *
 * Returns true if "range_list" containes no ids.
 *
 * @param range_list RN list, may be an empty handle
 *
 * @return true or false
 */
bool range_list_is_empty(const ocs::tom::ConstList<ocs::tom::RN> range_list) {
   return range_list_get_number_of_ids(range_list) == 0;
}


/**
 * @brief Test whether the range contains any id strictly less than @p id.
 *
 * The check is equivalent to @c range.min < id — it operates on the stored
 * start value only and does **not** traverse the step grid.  In particular:
 * - Returns @c true even when @p id is greater than @c range.max (only the
 *   start is compared).
 * - Returns @c false when @p id == @c range.min (strictly less than, not <=).
 *
 * @note This is a start-only comparison.  It does NOT test whether @p id
 *       itself is within the range.  Use range_is_id_within() for that.
 *
 * @param range  RN element.  An empty handle returns false.
 * @param id     The exclusive lower-bound threshold.
 * @return       true when @c range.min < @p id, false otherwise.
 *
 * @see range_is_id_within
 * @see range_list_containes_id_less_than
 */
bool range_containes_id_less_than(const ocs::tom::ConstElement<ocs::tom::RN> range, const uint32_t id) {
   DENTER(RANGE_LAYER);

   bool ret = false;

   if (range) {
      uint32_t start, end, step;

      range_get_all_ids(range, &start, &end, &step);
      if (start < id) {
         ret = true;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Test whether @p id is a member of the range @p range.
 *
 * A value is a member when all three conditions hold:
 * @code
 *   id >= min  &&  id <= max  &&  (id - min) % step == 0
 * @endcode
 *
 * @note The stored @c max field is an inclusive upper bound at the field
 *       level only — it is **not** a guarantee that @c max itself lies on
 *       the step grid.  For example, [1, 6, 2] contains {1, 3, 5};
 *       @c range_is_id_within(r, 6) returns @c false because (6-1)%2 == 1.
 *       Call range_correct_end() first if canonical @c max values are required.
 *
 * @param range  RN element.  An empty handle returns false.
 * @param id     The id to test for membership.
 * @return       true if @p id is a member of @p range, false otherwise.
 *
 * @see range_correct_end
 * @see range_list_is_id_within
 */
bool range_is_id_within(const ocs::tom::ConstElement<ocs::tom::RN> range, const uint32_t id) {
   DENTER(RANGE_LAYER);

   bool ret = false;

   if (range) {
      uint32_t start, end, step;

      range_get_all_ids(range, &start, &end, &step);
      if (id >= start && id <= end && ((id - start) % step) == 0) {
         ret = true;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Remove an id from a range list
 *
 * 'id' will be removed from 'range_list'. A list that becomes empty is
 * freed and the handle emptied.
 *
 * @param range_list in-out: the RN list; nothing happens for an empty handle
 * @param answer_list pointer to a AN list
 * @param id the id to remove
 *
 * @note range_list and answer_list may be modified
 */
void range_list_remove_id(ocs::tom::ListPtr<ocs::tom::RN> &range_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                          const uint32_t id) {
   DENTER(RANGE_LAYER);

   if (range_list) {
      const auto list = *range_list;
      auto next_range = list.front();

      while (next_range) {
         const auto range = next_range;
         uint32_t start, end, step;

         next_range = range.next();
         range_get_all_ids(range, &start, &end, &step);
         if (id >= start && id <= end && ((id - start) % step) == 0) {
            if ((id == start) && ((id == end) || (id + step > end))) {
               list.erase(range);
               break;
            } else if (id == start) {
               start += step;
               range_set_all_ids(range, start, end, step);
               break;
            } else if (id == end) {
               end -= step;
               range_set_all_ids(range, start, end, step);
               break;
            } else {
               auto new_range = ocs::tom::ElementPtr<ocs::tom::RN>::create();

               if (new_range) {
                  range_set_all_ids(range, start, id - step, step);
                  range_set_all_ids(*new_range, id + step, end, step);
                  list.insert_after(range, std::move(new_range));
               } else {
                  answer_list_add(answer_list, "unable to split range element",
                                  STATUS_ERROR1, ANSWER_QUALITY_ERROR);
               }
               break;
            }
         }
      }
      if (list.empty()) {
         range_list.reset();
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Split a range list
 *
 * The first 'n' ids within 'range_list' will be moved into
 * 'range_list2'. Error messages may be found in 'answer_list'
 *
 * The destination may be created and the source freed when it becomes empty.
 *
 * @param range_list in-out: the RN list (source); nothing happens for an empty handle
 * @param answer_list pointer to an AN list
 * @param range_list2 in-out: the RN list (destination), created if the handle is empty
 * @param n number of ids
 *
 * @note range_list, range_list2, answer_list may be modified. With n == 0
 *       nothing is moved, with n larger than the number of ids all ids are moved.
 */
void range_list_move_first_n_ids(ocs::tom::ListPtr<ocs::tom::RN> &range_list,
                                 ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                 ocs::tom::ListPtr<ocs::tom::RN> &range_list2, uint32_t n) {
   DENTER(RANGE_LAYER);
   if (range_list && n > 0) {
      // the count ends both loops: the ids of the following ranges stay where they are (CS-3108)
      for (const auto range : *range_list) {
         for (uint32_t id = range.get<RN_min>();
              n > 0 && id <= range.get<RN_max>();
              id += range.get<RN_step>()) {
            range_list_insert_id(range_list2, answer_list, id);
            range_list_compress(*range_list2);
            n--;
         }
         if (n == 0) {
            break;
         }
      }
      for (const auto range : *range_list2) {
         for (uint32_t id = range.get<RN_min>();
              id <= range.get<RN_max>();
              id += range.get<RN_step>()) {
            range_list_remove_id(range_list, answer_list, id);
         }
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Insert an id into a range list
 *
 * 'id' will be inserted into 'range_list'. The list is created if
 * the handle is empty.
 *
 * @param range_list in-out: the RN list
 * @param answer_list pointer to a AN list; unused since creating the list throws on a lack of memory
 *                    instead of failing
 * @param id new id
 *
 * @note range_list may be modified
 *
 * @note It may be possible that 'id' is multiply contained in 'range_list'
 *       after using this function. Use range_list_compress() or
 *       range_list_sort_uniq_compress() to eliminate them.
 *
 *       MT-NOTE: range_list_insert_id() is MT safe
 *
 * @see #range_list_compress, range_list_sort_uniq_compress()
 */
void range_list_insert_id(ocs::tom::ListPtr<ocs::tom::RN> &range_list,
                          [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t id) {
   DENTER(RANGE_LAYER);
   if (!range_list) {
      range_list = ocs::tom::ListPtr<ocs::tom::RN>::create("task_id_range");
   }
   ocs_range_list_insert_id(*range_list, id);
   DRETURN_VOID;
}


/**
 * @brief Insert an id into an existing range list
 *
 * The core of range_list_insert_id(), for a list that exists already.
 *
 * @param list the RN list; must not be an empty handle
 * @param id new id
 */
static void ocs_range_list_insert_id(const ocs::tom::List<ocs::tom::RN> list, const uint32_t id) {
   DENTER(RANGE_LAYER);

   bool inserted = false;

   list.sort<ocs::tom::asc<RN_min>>();

   ocs::tom::Element<ocs::tom::RN> range = nullptr;
   ocs::tom::Element<ocs::tom::RN> next_range = nullptr;
   auto prev_range = list.back();
   while (true) {
      next_range = range;
      range = prev_range;
      if (!range) {
         break;
      }

      uint32_t start, end, step;
      uint32_t prev_start, prev_end, prev_step;
      uint32_t next_start, next_end, next_step;

      prev_range = range.prev();
      range_get_all_ids(range, &start, &end, &step);

      /* 1 */
      if (id < end) {
         if (prev_range) {
            continue;
         } else {
            next_range = range;
            range = prev_range;
            prev_range = nullptr;
         }
      }

      if (next_range) {
         range_get_all_ids(next_range, &next_start, &next_end, &next_step);
      }
      if (prev_range) {
         range_get_all_ids(prev_range, &prev_start, &prev_end, &prev_step);
      }

      /* 2 */
      if (next_range && id > next_start) {
         if (((id - next_start) % next_step == 0)) {
            /* id is already part of the range */
            inserted = true;
         } else {
            const uint32_t factor = ((id - next_start) / next_step);
            const uint32_t prev_id = next_start + factor * next_step;
            const uint32_t next_id = next_start + (factor + 1) * next_step;

            range_set_all_ids(next_range, next_start, prev_id, next_step);
            auto new_range1 = ocs::tom::ElementPtr<ocs::tom::RN>::create();
            range_set_all_ids(*new_range1, id, id, 1);
            const auto range1 = list.insert_after(next_range, std::move(new_range1));
            auto new_range2 = ocs::tom::ElementPtr<ocs::tom::RN>::create();
            range_set_all_ids(*new_range2, next_id, next_end, next_step);
            list.insert_after(range1, std::move(new_range2));
            inserted = true;
         }
      } else {
         if ((range && (end == id)) || (next_range && (next_start == id))) {
            /* id is already part of the range */
            inserted = true;
         } else if (range && (end + step == id)) {
            /* 3 */
            end = id;
            range_set_all_ids(range, start, end, step);
            inserted = true;
         } else if (next_range && (next_start - next_step == id)) {
            /* 4 */
            next_start = id;
            range_set_all_ids(next_range, next_start, next_end, next_step);
            inserted = true;
         } else {

            /* 5 */
            auto new_range = ocs::tom::ElementPtr<ocs::tom::RN>::create();
            range_set_all_ids(*new_range, id, id, 1);
            if (range) {
               list.insert_after(range, std::move(new_range));
            } else {
               list.push_front(std::move(new_range));
            }
            inserted = true;
         }
      }
      if (inserted) {
         break;
      }
   }
   if (!inserted) {
      auto new_range = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*new_range, id, id, 1);
      list.push_back(std::move(new_range));
   }
   DRETURN_VOID;
}

/**
 * @brief Read the (min, max, step) triple from an RN range element.
 *
 * If @p range is an empty handle all three output parameters are set to 0.
 * If any output parameter pointer is nullptr the function returns without
 * writing anything — all three must be non-null for any write to occur.
 *
 * @param range  The RN element to read.  May be an empty handle.
 * @param min    Receives the start of the range; set to 0 for an empty handle.
 * @param max    Receives the end of the range (field value, may be off the step grid);
 *               set to 0 for an empty handle.
 * @param step   Receives the step size; set to 0 for an empty handle.
 *
 * @see range_set_all_ids
 * @see range_correct_end
 */
void range_get_all_ids(const ocs::tom::ConstElement<ocs::tom::RN> range, uint32_t *min, uint32_t *max,
                       uint32_t *step) {
   DENTER(RANGE_LAYER);
   if (min != nullptr && max != nullptr && step != nullptr) {
      if (range) {
         *min = range.get<RN_min>();
         *max = range.get<RN_max>();
         *step = range.get<RN_step>();
      } else {
         *min = *max = *step = 0;
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Write (min, max, step) into an RN range element.
 *
 * An empty @p range handle is a silent no-op.
 *
 * @note Step normalisation: when @p min == @p max the step is always stored
 *       as 1, regardless of the @p step argument.  This keeps single-element
 *       ranges in canonical form (e.g. 5-5:3 becomes 5-5:1).
 *
 * @param range  The RN element to modify.  May be an empty handle (no-op).
 * @param min    Start of the range.
 * @param max    End of the range (field value; may be off the step grid —
 *               call range_correct_end() afterwards if canonical storage is needed).
 * @param step   Step size.  Overridden to 1 when @p min == @p max.
 *
 * @see range_get_all_ids
 * @see range_correct_end
 */
void range_set_all_ids(const ocs::tom::Element<ocs::tom::RN> range, const uint32_t min, const uint32_t max,
                       const uint32_t step) {
   DENTER(RANGE_LAYER);
   if (range) {
      range.set<RN_min>(min);
      range.set<RN_max>(max);
      if (min != max) {
         range.set<RN_step>(step);
      } else {
         range.set<RN_step>(1);
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Union set of two range lists
 *
 * All ids contained in 'range_list1' and 'range_list2' will be
 * contained in 'range_list' after a call of this function.
 * Nothing happens if both sources are empty handles.
 *
 * @param range_list in-out: the union set RN list; a list it held before is freed
 * @param answer_list pointer to AN list
 * @param range_list1 first source RN list, may be an empty handle
 * @param range_list2 second source RN list, may be an empty handle
 *
 * @note range_list and answer_list may be modified
 */
void range_list_calculate_union_set(ocs::tom::ListPtr<ocs::tom::RN> &range_list,
                                    ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                    const ocs::tom::ConstList<ocs::tom::RN> range_list1,
                                    const ocs::tom::ConstList<ocs::tom::RN> range_list2) {
   DENTER(RANGE_LAYER);
   if (range_list1 || range_list2) {
      range_list.reset();

      if (range_list1) {
         range_list = range_list1.clone("");
      } else {
         range_list = range_list2.clone("");
      }

      range_list_sort_uniq_compress(*range_list, answer_list, true);
      if (answer_list_has_error(answer_list)) {
         DTRACE;
         range_list.reset();
         answer_list_add(answer_list, "unable to calculate union set",
                         STATUS_ERROR1, ANSWER_QUALITY_ERROR);
         DRETURN_VOID;
      }

      if (range_list1 && range_list2) {
         for (const auto range2 : range_list2) {
            uint32_t start2, end2, step2;

            range_get_all_ids(range2, &start2, &end2, &step2);
            for (; start2 <= end2; start2 += step2) {
               range_list_insert_id(range_list, answer_list, start2);
            }
         }
         range_list_compress(*range_list);
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Difference set list
 *
 * 'range_list' will contain all ids part of 'range_list1' but not
 * contained in 'range_list2'. Nothing happens if 'range_list1' is an
 * empty handle.
 *
 * @param range_list in-out: the result RN list; a list it held before is freed
 * @param answer_list pointer to AN list
 * @param range_list1 first source RN list, may be an empty handle
 * @param range_list2 second source RN list, may be an empty handle
 */
void range_list_calculate_difference_set(ocs::tom::ListPtr<ocs::tom::RN> &range_list,
                                         ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                         const ocs::tom::ConstList<ocs::tom::RN> range_list1,
                                         const ocs::tom::ConstList<ocs::tom::RN> range_list2) {
   DENTER(RANGE_LAYER);
   if (range_list1) {
      range_list = range_list1.clone("difference_set range list");

      range_list_sort_uniq_compress(*range_list, answer_list, true);
      if (answer_list_has_error(answer_list)) {
         goto error;
      }

      if (range_list2) {
         for (const auto range2 : range_list2) {
            uint32_t start2, end2, step2;

            range_get_all_ids(range2, &start2, &end2, &step2);
            for (; start2 <= end2; start2 += step2) {
               range_list_remove_id(range_list, answer_list, start2);
               if (answer_list_has_error(answer_list)) {
                  goto error;
               }
            }
         }
         range_list_compress(*range_list);
      }
   }
   DRETURN_VOID;

   error:
   range_list.reset();
   answer_list_add(answer_list, "unable to calculate union set",
                   STATUS_ERROR1, ANSWER_QUALITY_ERROR);
   DRETURN_VOID;
}


/**
 * @brief Intersection set
 *
 * 'range_list' will contain all ids which are contained in
 * 'range_list1' and also in 'range_list2'.
 *
 * @param range_list in-out: the result RN list; a list it held before is freed, an empty handle if
 *                   the intersection is empty
 * @param answer_list pointer to AN list; unused since creating lists and elements throws on a lack of
 *                    memory instead of failing
 * @param range_list1 first source RN list, may be an empty handle
 * @param range_list2 second source RN list, may be an empty handle
 */
void range_list_calculate_intersection_set(ocs::tom::ListPtr<ocs::tom::RN> &range_list,
                                           [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                           const ocs::tom::ConstList<ocs::tom::RN> range_list1,
                                           const ocs::tom::ConstList<ocs::tom::RN> range_list2) {
   DENTER(RANGE_LAYER);
   range_list.reset();
   if (range_list1 && range_list2) {
      for (const auto range : range_list1) {
         uint32_t start, end, step;

         range_get_all_ids(range, &start, &end, &step);
         for (; start <= end; start += step) {
            if (range_list_is_id_within(range_list2, start)) {
               if (!range_list) {
                  range_list = ocs::tom::ListPtr<ocs::tom::RN>::create("");
               }
               auto new_range = ocs::tom::ElementPtr<ocs::tom::RN>::create();
               range_set_all_ids(*new_range, start, start, 1);
               range_list->push_back(std::move(new_range));
            }
         }
      }
      range_list_compress(*range_list);
   }
   DRETURN_VOID;
}


/**
 * @brief Append a range
 *
 * When @p out is not empty, a comma is appended first. This looks at the whole content of @p out, not only at
 * what an enclosing ocs_range_list_append() wrote, as range_to_dstring() always did.
 *
 * @param out the string to append to; its content is kept
 * @param start min id
 * @param end max id
 * @param step step size
 * @param ignore_step ignore step for output
 * @param use_comma_as_separator use a comma instead of '-' and ':' for separation
 * @param print_always_as_range even if the range has only one id
 * @return @p out
 *
 * @note MT-NOTE: ocs_range_append() is MT safe
 */
std::string &ocs_range_append(std::string &out, const uint32_t start, const uint32_t end, const int step,
                              const bool ignore_step, const bool use_comma_as_separator,
                              const bool print_always_as_range) {
   char to_char = '-';
   char step_char = ':';

   if (use_comma_as_separator) {
      to_char = ',';
      step_char = ',';
   }
   if (!out.empty()) {
      out.push_back(',');
   }

   if (start == end && !print_always_as_range) {
      ocs::uti::append_number(out, start);
   } else if (start == end && print_always_as_range) {
      ocs::uti::append_number(out, start).push_back(to_char);
      ocs::uti::append_number(out, end);
   } else if (start + step == end) {
      ocs::uti::append_number(out, start).push_back(',');
      ocs::uti::append_number(out, end);
   } else {
      ocs::uti::append_number(out, start).push_back(to_char);
      ocs::uti::append_number(out, end);
      if (!ignore_step) {
         out.push_back(step_char);
         ocs::uti::append_number(out, step);
      }
   }
   return out;
}

/**
 * @brief Append a range to a dstring, a bridge over ocs_range_append()
 *
 * Goes with its last caller in libs/japi (CS-3463).
 *
 * @param start min id
 * @param end max id
 * @param step step size
 * @param dyn_taskrange_str dynamic string, a comma is appended first if it is not empty
 * @param ignore_step ignore step for output
 * @param use_comma_as_separator use a comma instead of '-' and ':' for separation
 * @param print_always_as_range even if the range has only one id
 * @return nothing
 */
void range_to_dstring(const uint32_t start, const uint32_t end, const int step, dstring *dyn_taskrange_str,
                      const int ignore_step, const bool use_comma_as_separator, const bool print_always_as_range) {
   // a one character stand-in for what the dstring holds already gives the range the comma it got before
   std::string text(dyn_taskrange_str->length > 0 ? "-" : "");
   const size_t held = text.size();
   ocs_range_append(text, start, end, step, ignore_step != 0, use_comma_as_separator, print_always_as_range);
   sge_dstring_append(dyn_taskrange_str, text.c_str() + held);
}

/**
 * @brief Reads the decimal number at the start of one part of a range specifier
 *
 * Whitespace in front of the number is skipped, as strtol() did. The number is the run of decimal digits that
 * follows; a sign, a point or an exponent is not part of it and is left for the caller to judge as separator.
 *
 * @param[out] answer_list receives the error; may be nullptr
 * @param[in]  spec        the whole range specifier, named in the error message
 * @param[in]  text        the part, starting at the number
 * @param[out] value       receives the number
 * @param[out] end         receives the first character after the digits
 * @return true if a number from 0 to 4294967295 starts the part, false (with an error in @p answer_list) if no
 *         digit starts it or the number is larger
 */
static bool
ocs_range_parse_bound(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *const spec, const char *text,
                      uint32_t &value, const char *&end) {
   while (std::isspace(static_cast<unsigned char>(*text)) != 0) {
      text++;
   }
   const char *digits_end = text;
   while (std::isdigit(static_cast<unsigned char>(*digits_end)) != 0) {
      digits_end++;
   }
   if (digits_end == text) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_GDI_INITIALPORTIONSTRINGNODECIMAL_S, text);
      return false;
   }
   const std::string_view number(text, digits_end - text);
   if (!ocs::uti::parse_number(number, value)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_GDI_RANGENUMBERTOOLARGE_SS, spec,
                              std::string(number).c_str());
      return false;
   }
   end = digits_end;
   return true;
}

/**
 * @brief Parse one range out of its textual form
 *
 * Accepts `n`, `min-max`, `min-max:step` and the open forms `-n` (meaning
 * `1-n`) and `n-` (meaning `n-`#RANGE_INFINITY). The literal `UNDEFINED`
 * yields no element at all. Whitespace around the specifier and in front of
 * a number is ignored.
 *
 * Every number is a decimal number from 0 to 4294967295, the step one from 1
 * on. Only `-` may follow the first number and only `:` the second one
 * (CS-3464): `5x6`, `5x`, `1.5`, `1--5`, `+5` and `5:2` are errors.
 *
 * @param[out] answer_list receives the syntax error; may be nullptr
 * @param rstr the text to parse
 * @param step_allowed whether a `:step` suffix may appear
 * @param inf_allowed whether an open upper bound may appear
 * @return the new range (`RN`), or an empty handle for `UNDEFINED`, for an
 *         open bound that is not allowed and on a parse error
 *
 * @note MT-NOTE: range_parse_from_string() is MT safe
 */
ocs::tom::ElementPtr<ocs::tom::RN>
range_parse_from_string(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *rstr, const int step_allowed,
                        const int inf_allowed) {
   DENTER(TOP_LAYER);

   if (!strcasecmp(rstr, "UNDEFINED")) {
      DRETURN(nullptr);
   }

   // strict (CS-3464): strtol() read each number as a prefix and the separators were checked loosely: "5x6" was
   // 5-6, "5x" 5-infinity, "1.5" 1-5, "5:2" 2-5, "1--5" 1-4294967291 and a number beyond 32 bit was cut -> every
   // number is a run of decimal digits up to 4294967295, only "-" may follow the first and only ":" the second
   const std::string spec(ocs::uti::trim_whitespace(rstr));
   const char *const old_str = spec.c_str();
   const char *cur = old_str;
   const char *end = nullptr;
   uint32_t rmin = 0;
   uint32_t rmax = 0;
   uint32_t step = 1;
   uint32_t value = 0;

   auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();

   if (*cur == '-') {
      /* rstr e.g. is "-<n>" ==> min=1 */
      rmin = 1;
      cur++;
      if (*cur == '\0') {
         if (inf_allowed) {
            /* rstr is just "-" <==> "1-inf" */
            r->set<RN_min>(rmin);
            r->set<RN_max>(RANGE_INFINITY);
            DRETURN(r);
         } else {
            DRETURN(nullptr);
         }
      }
   }

   /* cur should point to a decimal now */
   if (!ocs_range_parse_bound(answer_list, old_str, cur, value, end)) {
      DRETURN(nullptr);
   }

   if (rmin != 0) {
      // cur is "<n>" of "-<n>", which is the max-value; as before, the form takes no step and is refused
      // where a step is allowed
      if (*end != '\0' || step_allowed) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_GDI_RANGESPECIFIERWITHUNKNOWNTRAILER_SS, old_str, cur);
         DRETURN(nullptr);
      }
      rmax = value;
   } else if (*end == '\0') {
      /* rstr is just "<n>" */
      rmin = value;
      rmax = value;
   } else if (*end != '-') {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_GDI_RANGESPECIFIERWITHUNKNOWNTRAILER_SS, old_str, end);
      DRETURN(nullptr);
   } else {
      /* rstr is "<n>-...": set min to the number, now what's after the - */
      rmin = value;
      cur = end + 1;
      if (*cur == '\0') {
         /* the range string was "<n>-" <==> "<n>-inf" */
         if (!inf_allowed) {
            DRETURN(nullptr);
         }
         rmax = RANGE_INFINITY;
      } else {
         /* the trailer should contain a decimal - go for it */
         if (!ocs_range_parse_bound(answer_list, old_str, cur, value, end)) {
            DRETURN(nullptr);
         }
         if (!(*end == '\0' || (step_allowed && *end == ':'))) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_GDI_RANGESPECIFIERWITHUNKNOWNTRAILER_SS, cur, end);
            DRETURN(nullptr);
         }
         /* finally, we got the max-value */
         rmax = value;

         if (*end == ':') {
            // strict (CS-3464): the step was read with strtod(), so "1e10" overflowed the cast and "2.0" or "0x2"
            // were taken -> it is a decimal number from 1 to 4294967295
            cur = end + 1;
            while (std::isspace(static_cast<unsigned char>(*cur)) != 0) {
               cur++;
            }
            if (*cur == '-') {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, SFNMAX, MSG_GDI_NEGATIVSTEP);
               DRETURN(nullptr);
            }
            if (!ocs_range_parse_bound(answer_list, old_str, cur, value, end)) {
               DRETURN(nullptr);
            }
            if (*end != '\0') {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                       MSG_GDI_RANGESPECIFIERWITHUNKNOWNTRAILER_SS, cur, end);
               DRETURN(nullptr);
            }
            if (value == 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, SFNMAX, MSG_GDI_NEGATIVSTEP);
               DRETURN(nullptr);
            }
            step = value;
         }
      }
   }

   /* We're ready? Not quite! We still have to check whether min<=max */
   if (rmin > rmax) {
      std::swap(rmin, rmax);
   }

   r->set<RN_min>(rmin);
   r->set<RN_max>(rmax);
   r->set<RN_step>(step);

   DRETURN(r);
}

/**
 * @brief parse range string and return counters
 *
 * @param[in] value        string containing range specification
 * @param[in] step_allowed may the range specification contain a step?
 * @param[out] start       range start
 * @param[out] end         range end
 * @param[out] step        range step size
 * @return true if the input string is a range, else false
 */
bool
range_parse_get_ids(const char *value, const int step_allowed, uint32_t &start, uint32_t &end, uint32_t &step) {
   bool ret = true;
   const auto range = range_parse_from_string(nullptr, value, step_allowed, 0);

   if (!range) {
      // string didn't contain a valid range
      ret = false;
   } else {
      start = range->get<RN_min>();
      end = range->get<RN_max>();
      step = range->get<RN_step>();
   }

   return ret;
}

/**
 * @brief Parse a comma separated list of ranges into a range list
 *
 * The literal `UNDEFINED` yields no list, and may not be followed by further
 * ranges. On a syntax error the part parsed so far is freed.
 *
 * @param[in,out] this_list receives the parsed list, merged into a list it holds already; an empty
 *                          handle on a syntax error
 * @param[out] answer_list receives the syntax error instead of the function
 *                         exiting; must point at a nullptr list
 * @param string the text to parse
 * @param just_parse true to validate only, without building a list
 * @param step_allowed whether a `:step` suffix may appear
 * @param inf_allowed whether an open upper bound may appear
 * @return true when the whole string was a valid range list
 *
 * @note MT-NOTE: range_list_parse_from_string() is MT safe
 */
bool
range_list_parse_from_string(ocs::tom::ListPtr<ocs::tom::RN> &this_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                             const char *string, const bool just_parse,
                             const bool step_allowed, const bool inf_allowed) {
   DENTER(TOP_LAYER);

   bool undefined = false, first = true;
   std::string token;

   for (const std::string_view token_view : ocs::uti::Tokens(string, RANGE_SEPARATOR_CHARS)) {
      if (!first && undefined) {
         /* first was undefined - no more ranges allowed */
         ERROR(SFNMAX, MSG_GDI_UNEXPECTEDRANGEFOLLOWINGUNDEFINED);
         answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX,
                         ANSWER_QUALITY_ERROR);
         this_list.reset();
         DRETURN(false);
      }

      token.assign(token_view);
      auto range = range_parse_from_string(answer_list, token.c_str(), step_allowed, inf_allowed);

      if (!range) {
         if (first) {
            undefined = true;
         } else {
            /* second range may not be undefined ! */
            ERROR(SFNMAX, MSG_GDI_UNEXPECTEDUNDEFINEDFOLLOWINGRANGE);
            answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX,
                            ANSWER_QUALITY_ERROR);
            this_list.reset();
            DRETURN(false);
         }
      } else if (!just_parse) {
         expand_range_list(std::move(range), this_list);
      }
      // a range that was only parsed is freed with its handle

      first = false;
   }

   DRETURN(true);
}

