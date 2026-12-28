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
 * @brief Reading and writing the per-instance characteristics of an RSMAP
 */

#include <algorithm>
#include <cctype>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"


#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_centry_rsmap.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/ocs_CEntry.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_RESL.h"

#include "msg_spoollib_flatfile.h"
#include "sge_flatfile_obj_rsmap.h"

/**
 * @brief Whether two RESL_properties lists carry identical characteristics
 *
 * The same set of {CE_name, CE_stringval} pairs, order-independent. Empty (or
 * both nullptr) lists count as identical. Without DENTER, as the other
 * helpers of the field reader.
 *
 * @param a the one property list, may be an empty handle
 * @param b the other property list, may be an empty handle
 * @return true if both carry the same characteristics
 */
static bool
properties_equal(const ocs::tom::ConstList<ocs::tom::CE> a, const ocs::tom::ConstList<ocs::tom::CE> b) {
   const std::size_t na = a.size();
   const std::size_t nb = b.size();
   if (na != nb) return false;
   if (na == 0) return true;

   for (const ocs::tom::ConstElement<ocs::tom::CE> ep : a) {
      const char *name = ep.get<CE_name>();
      const auto match = b.find_first<CE_name>(name);
      if (!match) return false;
      const char *va = ep.get<CE_stringval>();
      const char *vb = match.get<CE_stringval>();
      if (va == nullptr || vb == nullptr) {
         if (va != vb) return false;  // one nullptr, one not
      } else if (strcmp(va, vb) != 0) {
         return false;
      }
   }
   return true;
}

/**
 * @brief Add an RSMAP id to a CE element, optionally attaching per-instance
 * properties.
 *
 * Duplicate-id semantics (see CS-1338): the same id may appear multiple
 * times in the input to model N-way sharing of one physical resource. In
 * that case every occurrence must carry identical characteristics (or all
 * be bare); the reader stores the property list once and increments
 * RESL_amount to record the multiplicity. A mismatch — including
 * bare-vs-annotated — is a syntax error, reported via `alpp` with the
 * enclosing `rsmap_name` for context.
 *
 * The property list is consumed: it is attached to the RESL for a new id,
 * and freed for a matching duplicate id and on failure. Without DENTER, as
 * the other helpers of the field reader.
 *
 * An id stored before is found through the hash table of RESL_value (CS-3486): a hashable list of at least
 * TOM_HASH_MIN_ELEMS (16) ids gets it on its first lookup and keeps it up to date as ids are appended, so a range of
 * n ids is read in O(n) instead of O(n^2) string comparisons. RESL_value is not unique; for an id held twice in a
 * list the complex entry holds already, the first element in list order is found, as by searching the list.
 *
 * An id given with shared=N is stored once with the count N, which is what N repetitions of the
 * id store. Such an id must not appear a second time, neither with nor without shared=: the count
 * would then be the sum of two statements about the same id.
 *
 * @param centry      the complex entry whose CE_resource_map_list is being built
 * @param id          the RSMAP id to add
 * @param properties  the property list (CE) to attach to the RESL; an
 *                    empty handle means "no properties"; consumed
 * @param shared      the value of shared= given with the id, 0 if none was given
 * @param shared_ids  the ids given with shared= so far; the id is added if shared is not 0
 * @param alpp        answer list for conflict messages
 * @param rsmap_name  the enclosing RSMAP complex name, used only for error text
 * @return            true on success (id added or matched); false on
 *                    duplicate-id characteristic conflict or on a repeated id given with shared=
 */
static bool
store_resl(const ocs::tom::Element<ocs::tom::CE> centry, const char *id, ocs::tom::ListPtr<ocs::tom::CE> &&properties,
           const uint32_t shared, std::set<std::string> &shared_ids,
           ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *rsmap_name) {
   auto incoming = std::move(properties);
   const auto resl = centry.find_first_in_rw<CE_resource_map_list, RESL_value>(id);
   if (!resl) {
      const auto added = centry.emplace_back_in<CE_resource_map_list, RESL_value>(id);
      if (!added) {
         return true;  // allocation failure is not this function's error to report
      }
      added.add<RESL_amount>(shared > 0 ? shared : 1);
      if (incoming) {
         added.set<RESL_properties>(std::move(incoming));
      }
      if (shared > 0) {
         shared_ids.insert(id);
      }
      return true;
   }

   // a repeated id: refused if it was given with shared= at either occurrence
   if (shared > 0 || (!shared_ids.empty() && shared_ids.count(id) > 0)) {
      answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_RSMAP_SHARED_REPEATED_SS, rsmap_name, id);
      return false;
   }

   // duplicate id: incoming characteristics (if any) must match stored ones
   if (!properties_equal(resl.get<RESL_properties>(), *incoming)) {
      answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_RSMAP_CHARACTERISTIC_CONFLICT_SS,
                              rsmap_name, id);
      return false;
   }

   resl.add<RESL_amount>(1);
   return true;   // the stored copy wins, the incoming list is freed
}

/**
 * Split an RSMAP id token into its id and characteristics list. A token like
 *    gpu0[device=/dev/nvidia0,memory=80G]
 * yields id="gpu0" and a CE list with two elements carrying CE_name and
 * CE_stringval verbatim; typing and centry-list resolution happen later
 * during validation. Tokens without a '[' are stored as-is with an empty
 * property list. Without DENTER, as the other helpers of the field reader.
 *
 * @param token             the raw id token cut out of the value, e.g.
 *                          "gpu0" or "gpu0[device=/dev/nvidia0,memory=80G]"
 * @param id_out            filled in with the id portion (before '[')
 * @param alpp              answer list for parse-error messages
 * @param rsmap_name        the enclosing RSMAP complex name, used only for
 *                          error text
 * @return                  on success the property list holding
 *                          {CE_name, CE_stringval} pairs, an empty handle if
 *                          the token has no characteristics block; nullopt on
 *                          a syntax error (answer_list is populated)
 */
static std::optional<ocs::tom::ListPtr<ocs::tom::CE>>
parse_id_characteristics(const char *token, std::string &id_out, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                         const char *rsmap_name) {
   const char *bracket = strchr(token, RSMAP_CHARACTERISTICS_OPEN);
   if (bracket == nullptr) {
      id_out.assign(token);
      return ocs::tom::ListPtr<ocs::tom::CE>();
   }

   // CS-1338: per-instance characteristics are a GCS-only feature. This is the
   // single point where they enter the system from a configuration, so
   // rejecting here keeps every downstream consumer (writer, validator,
   // scheduler booking, execd device isolation) unreachable in an OCS build
   // without needing its own guard.
#if !defined(WITH_EXTENSIONS)
   {
      std::string id_only(token, bracket - token);
      answer_list_add_sprintf(alpp, STATUS_ENOTAVAILABLE, ANSWER_QUALITY_ERROR,
                              MSG_RSMAP_CHARACTERISTIC_NOT_AVAILABLE_SS,
                              rsmap_name, id_only.c_str());
      return std::nullopt;
   }
#endif

   const size_t token_len = strlen(token);
   if (token_len == 0 || token[token_len - 1] != RSMAP_CHARACTERISTICS_CLOSE) {
      answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_RSMAP_CHARACTERISTIC_UNCLOSED_SS,
                              rsmap_name, token);
      return std::nullopt;
   }

   id_out.assign(token, bracket - token);
   const size_t chars_len = token_len - (bracket - token) - 2;
   std::string chars_buf(bracket + 1, chars_len);

   ocs::tom::ListPtr<ocs::tom::CE> props;
   // a characteristic is split at its '=' in place, therefore in a copy
   std::string characteristic;
   for (const std::string_view ctok_view : ocs::uti::Tokens(chars_buf, RSMAP_CHARACTERISTIC_SEPARATOR_STR)) {
      characteristic.assign(ctok_view);
      char *const ctok = characteristic.data();
      char *eq = strchr(ctok, '=');
      if (eq == nullptr) {
         answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_RSMAP_CHARACTERISTIC_NO_EQ_SSS,
                                 rsmap_name, id_out.c_str(), ctok);
         return std::nullopt;
      }
      *eq = '\0';
      const char *name = ctok;
      const char *value = eq + 1;
      if (!props) {
         props = ocs::tom::ListPtr<ocs::tom::CE>::create("properties");
      } else if (props->find_first<CE_name>(name)) {
         // CE_name is a unique key of the list, a second element of the name would throw
         answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_RSMAP_CHARACTERISTIC_DUPLICATE_SSS,
                                 rsmap_name, id_out.c_str(), name);
         return std::nullopt;
      }
      auto cep = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      cep->set<CE_name>(name);
      cep->set<CE_stringval>(value);
      props->push_back(std::move(cep));
   }

   return std::optional<ocs::tom::ListPtr<ocs::tom::CE>>(std::move(props));
}

/**
 * @brief take the shared= keyword out of the characteristics of an id
 *
 * shared=N says how many jobs or tasks can share the id. It is not a characteristic: it is
 * removed from the list and returned, and the reader stores it as the count of the id. The list
 * is freed when nothing else is left in it. Without DENTER, as the other helpers of the field
 * reader.
 *
 * @param properties  in/out characteristics parsed from the brackets of the id, may be an empty
 *                    handle
 * @param id          the id, used only for error text
 * @param shared      out: the value of shared=, 0 if the brackets hold none
 * @param alpp        answer list for error messages
 * @param rsmap_name  the enclosing RSMAP complex name, used only for error text
 * @return            false if shared= is given more than once or its value is not a number
 *                    between 1 and 4294967295
 */
static bool
take_shared(ocs::tom::ListPtr<ocs::tom::CE> &properties, const std::string &id, uint32_t &shared,
            ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *rsmap_name) {
   shared = 0;
   if (!properties) {
      return true;
   }

   while (const auto prop = properties->find_first<CE_name>(RSMAP_PARAM_SHARED)) {
      if (shared > 0) {
         answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_RSMAP_CHARACTERISTIC_DUPLICATE_SSS, rsmap_name, id.c_str(),
                                 RSMAP_PARAM_SHARED);
         return false;
      }
      const char *value = prop.get<CE_stringval>();
      const bool digits = value != nullptr && *value != '\0' && strlen(value) <= 10 &&
                          strspn(value, "0123456789") == strlen(value);
      const unsigned long long n = digits ? strtoull(value, nullptr, 10) : 0;
      if (n == 0 || n > UINT32_MAX) {
         answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_RSMAP_SHARED_BAD_VALUE_SSS, rsmap_name, id.c_str(),
                                 value != nullptr ? value : "");
         return false;
      }
      shared = static_cast<uint32_t>(n);
      properties->erase(prop);
   }
   if (properties->empty()) {
      properties = ocs::tom::ListPtr<ocs::tom::CE>();
   }
   return true;
}

/**
 * @brief parse an entry of complex_values
 *
 * The field reader of CE_stringval in the host level complex values.
 *
 * @param centry    the complex entry which will store the complex_value
 * @param buf       string buffer with the complex value
 * @param alpp      for returning errors
 * @return          true in case of success, else false
 */
bool
read_CE_stringval_host(const ocs::tom::Element<ocs::tom::CE> centry, const char *buf,
                       ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   int ret = 1;

   /*
    * The following code reads both ordinary complex_values (name=value)
    * and RSMAPs (name=amount(ids) like
    *    gpu=2
    *    gpu=2(A B)
    *    gpu=2(1-2)
    *    gpu=4(A B 1-2)
    * and ids with per-instance characteristics, e.g.
    *    gpu=2(gpu0[device=/dev/nvidia0,memory=80G] gpu1[device=/dev/nvidia1,memory=80G])
    * Characteristics are stored verbatim as CE_name/CE_stringval on the
    * RESL_properties list; the centry-list lookup and type-checking happen
    * later, on the qmaster side, in centry_check_rsmap / centry_elem_validate.
    * Characteristics on a range (e.g. 1-3[foo=bar]) are rejected.
    * The keyword shared=N in the brackets says that N jobs or tasks can share an id, e.g.
    *    gpu=8(0[shared=4] 1[shared=4])
    *    gpu=8(0-1[shared=4])
    * It is stored as the count of the id, as the repeated ids "0 0 0 0 1 1 1 1" are, and the
    * amount counts the shared instances. Unlike characteristics, it is allowed on a range.
    *
    * Any whitespace inside a [...] block is stripped up front. The flatfile
    * scanner turns a '\\' + <newline> line-continuation into a single space,
    * which lets an admin split a long characteristics block across lines:
    *   gpu=1(gpu0[device=/dev/nvidia0;\
    *         memory=80G])
    * The bracket-depth-aware preprocessing below preserves the useful spaces
    * between id-specs (outside brackets) and removes the line-continuation
    * residue (inside brackets) before the value is cut into tokens.
    */
   const char *rsmap_name = centry.get<CE_name>();
   std::string cleaned;
   cleaned.reserve(strlen(buf));
   {
      int depth = 0;
      for (const char *p = buf; *p != '\0'; ++p) {
         if (*p == RSMAP_CHARACTERISTICS_OPEN) {
            ++depth;
            cleaned += *p;
         } else if (*p == RSMAP_CHARACTERISTICS_CLOSE) {
            if (depth > 0) --depth;
            cleaned += *p;
         } else if (depth > 0 && isspace(static_cast<unsigned char>(*p))) {
            // strip whitespace inside [...] (line-continuation friendly)
            continue;
         } else {
            cleaned += *p;
         }
      }
   }

   ocs::uti::Tokenizer tok{cleaned, " ("};
   // the current token as a C string
   std::string token_buffer;
   if (const auto amount_token = tok.next()) {
      // first token is the amount
      token_buffer.assign(*amount_token);
      const char *token = token_buffer.c_str();
      centry.set<CE_stringval>(token);

      // the following tokens are individual ids or ranges
      if (auto id_token = tok.next(" )")) {
         // strict (CS-3464): the amount of a resource map with ids is a whole number from 0 to UINT32_MAX, also
         // written as "2.0", which the complex value validator accepts; strtoul() took "2x(A B)" as 2 and cut an
         // overflow. A complex value without ids ("mem=2G") is no amount and is not parsed here.
         uint32_t amount = 0;
         if (double parsed = 0; ocs::uti::parse_number(token, parsed) && parsed >= 0 &&
                                parsed <= static_cast<double>(UINT32_MAX) &&
                                parsed == static_cast<double>(static_cast<uint32_t>(parsed))) {
            amount = static_cast<uint32_t>(parsed);
         } else {
            answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_FLATFILE_INVALIDNUMBER_SS, token,
                                    rsmap_name != nullptr ? rsmap_name : "");
            centry.set<CE_resource_map_list>(nullptr);
            DRETURN(false);
         }
         // CS-3480: every instance costs memory in the exec host, so the instances listed are bounded like the
         // implicit ids of the short form, by the upper bound of MAX_RSMAP_IDS. The amount has to match the number
         // of instances and a range is expanded only within the amount, so this bounds the ids stored; the time is
         // linear in them, as store_resl() looks an id up through the TOM hash on RESL_value (CS-3486).
         if (constexpr uint32_t max_ids = LIMIT_MAX_RSMAP_IDS; amount > max_ids) {
            answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_RSMAP_TOOMANYIDS_SSUU,
                                    rsmap_name != nullptr ? rsmap_name : "", buf, amount, max_ids);
            centry.set<CE_resource_map_list>(nullptr);
            DRETURN(false);
         }
         // 64 bit (CS-3478): a range up to 4294967295 alone holds more ids than a uint32_t counts
         uint64_t num_ids = 0;
         // the ids given with shared=, they must not be repeated
         std::set<std::string> shared_ids;
         do {
            token_buffer.assign(*id_token);
            token = token_buffer.c_str();
            uint32_t range_start = 0;
            uint32_t range_end = 0;
            uint32_t range_step = 0;
            const bool has_characteristics =
                  (strchr(token, RSMAP_CHARACTERISTICS_OPEN) != nullptr);

            if (!has_characteristics &&
                range_parse_get_ids(token, 0, range_start, range_end, range_step)) {
               // bare range
               // CS-3478: the ids of the range are counted before they are stored. A range holding more ids than
               // are left of the amount is only counted, the consistency check below refuses the value; expanding
               // "0-4294967295" first would store four billion ids. The loop stops at the last id instead of
               // stepping past range_end, which wrapped around at 4294967295 and never ended.
               const uint64_t range_ids = (uint64_t{range_end} - range_start) / range_step + 1;
               // CS-3481: an id of the range that is defined before with characteristics is a conflict, as it is
               // for a single id, e.g. "3(1[a=b] 1-2)"
               bool stored = true;
               if (num_ids + range_ids <= amount) {
                  for (uint32_t id = range_start;; id += range_step) {
                     std::string id_str{std::to_string(id)};
                     if (!store_resl(centry, id_str.c_str(), ocs::tom::ListPtr<ocs::tom::CE>(), 0,
                                     shared_ids, alpp, rsmap_name)) {
                        stored = false;
                        break;
                     }
                     if (range_end - id < range_step) {
                        break;
                     }
                  }
               }
               if (!stored) {
                  ret = 0;
                  break;
               }
               num_ids += range_ids;
            } else {
               // individual id, possibly with characteristics
               std::string id_str;
               auto parsed = parse_id_characteristics(token, id_str, alpp, rsmap_name);
               if (!parsed) {
                  ret = 0;
                  break;
               }
               auto properties = std::move(*parsed);
               uint32_t shared = 0;
               if (!take_shared(properties, id_str, shared, alpp, rsmap_name)) {
                  ret = 0;
                  break;
               }
               // Reject characteristics attached to a range which covers more than one id,
               // like "1-3[foo=bar]": the block would have to belong to all three instances
               // and there is no sense in which it does.
               //
               // A bare number is a range of one - "0" parses as 0 to 0 - and there it names a
               // single instance, so it takes a block like any other identifier. Refusing it
               // was an accident of asking the range parser rather than a rule: numeric
               // identifiers are the natural ones for GPUs, since that is what
               // CUDA_VISIBLE_DEVICES takes, and the short form "gpu=4" creates exactly those.
               // The writer already emits an identifier carrying characteristics on its own
               // instead of folding it into a range, see write_CE_stringval_host().
               //
               // A range with only shared= is allowed: every id of the range can be shared, e.g.
               // "0-7[shared=4]". It is stored and counted like the bare range above, every id
               // with the count given by shared=.
               if (has_characteristics &&
                   range_parse_get_ids(id_str.c_str(), 0, range_start, range_end, range_step)) {
                  if (range_start != range_end && (properties || shared == 0)) {
                     answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                             MSG_RSMAP_CHARACTERISTIC_ON_RANGE_SS,
                                             rsmap_name, token);
                     ret = 0;
                     break;
                  }
                  if (range_start != range_end) {
                     // at most 4294967296 ids times at most 4294967295 fits in 64 bit
                     const uint64_t range_ids =
                           (uint64_t{range_end} - range_start) / range_step + 1;
                     const uint64_t instances = range_ids * shared;
                     bool stored = true;
                     if (num_ids + instances <= amount) {
                        for (uint32_t id = range_start;; id += range_step) {
                           const std::string range_id{std::to_string(id)};
                           if (!store_resl(centry, range_id.c_str(),
                                           ocs::tom::ListPtr<ocs::tom::CE>(), shared, shared_ids,
                                           alpp, rsmap_name)) {
                              stored = false;
                              break;
                           }
                           if (range_end - id < range_step) {
                              break;
                           }
                        }
                     }
                     if (!stored) {
                        ret = 0;
                        break;
                     }
                     // two such ranges could exceed 64 bit, the count stops at the maximum
                     num_ids = (UINT64_MAX - num_ids < instances) ? UINT64_MAX
                                                                  : num_ids + instances;
                     continue;
                  }
                  // Store it under the identifier the range expands to rather than under the
                  // text which was written, so that "3-3[...]" and "3[...]" are one instance
                  // and not two. A bare "0" expands to itself and is unaffected.
                  id_str = std::to_string(range_start);
               }
               if (!store_resl(centry, id_str.c_str(), std::move(properties), shared, shared_ids,
                               alpp, rsmap_name)) {
                  ret = 0;
                  break;
               }
               num_ids += (shared > 0) ? shared : 1;
            }
         } while ((id_token = tok.next(" )")));

         // check if data is consistent
         if (ret == 1 && amount != num_ids) {
            // the message takes a 32 bit count, more ids are reported as 4294967295 - with an amount of 4294967295
            // the two numbers then read the same although the value has more ids than the amount
            answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_RSMAP_INCONSISTENTAMOUNT_SSUU, rsmap_name,
                                    buf, amount, static_cast<uint32_t>(std::min<uint64_t>(num_ids, UINT32_MAX)));
            ret = 0;
         }
         if (ret == 0) {
            centry.set<CE_resource_map_list>(nullptr);
         }
      }
   }

   DRETURN(ret == 1);
}

/**
 * @brief Whether an RSMAP id can be written as part of a range: a number that is written exactly as it reads
 *
 * The writer renders the ids of a range from their numbers, so an id joins one only when that gives back its text.
 *
 * @param id the id
 * @param[out] number receives the number of the id; unchanged if it is none
 * @return true if @p id is a decimal number from 0 to LONG_MAX in its canonical form ("0", "7", not "07", "+7"
 *         or "7.0")
 */
static bool
ocs_rsmap_id_is_number(const char *const id, long &number) {
   // strict (CS-3464): sge_str_is_number() and strtol() took "1.5" and "1e3" for numbers, and the writer then
   // wrote them as the id 1 into the range; such an id is written as it is now. Such ids do not come from the
   // reader, whose range parser reads "1.5" as the range 1-5.
   if (long parsed = 0; id != nullptr && ocs::uti::parse_number(id, parsed) && parsed >= 0 &&
                        std::to_string(parsed) == id) {
      number = parsed;
      return true;
   }
   return false;
}

/**
 * @brief append the shared= keyword with its value to a string
 *
 * @param str     the string to append to
 * @param amount  how many jobs or tasks can share the id
 */
static void
append_shared(std::string &str, const uint32_t amount) {
   str += RSMAP_PARAM_SHARED;
   str += '=';
   str += std::to_string(amount);
}

/**
 * @brief write an id or a range of ids which is held amount times
 *
 * The repeated form writes it amount times, the compact form once with shared=amount, e.g.
 * "0 0 0 0" or "0[shared=4]".
 *
 * @param str_out  the output string, entries are separated by a blank
 * @param str_new  the id or range to write
 * @param amount   how often the id is held
 * @param compact  true for the compact form
 */
static void
store_item(std::string &str_out, const std::string_view &str_new, const uint32_t amount,
           const bool compact) {
   if (compact && amount > 1) {
      if (!str_out.empty()) {
         str_out += ' ';
      }
      str_out += str_new;
      str_out += RSMAP_CHARACTERISTICS_OPEN;
      append_shared(str_out, amount);
      str_out += RSMAP_CHARACTERISTICS_CLOSE;
      return;
   }
   for (uint32_t i = 0; i < amount; i++) {
      if (!str_out.empty()) {
         str_out += ' ';
      }
      str_out += str_new;
   }
}

/**
 * @brief write a pending range of numeric ids and start a new one
 *
 * A range of at least 3 ids is written as a range, fewer ids are written one by one. In the
 * compact form a range of shared ids is written as a range from 2 ids on, "0-1[shared=4]" being
 * shorter than "0[shared=4] 1[shared=4]".
 *
 * @param str_out      the output string
 * @param range_start  in/out: first id of the range, set to range_new
 * @param range_last   in/out: last id of the range, set to range_new
 * @param amount       how often every id of the range is held
 * @param range_new    first id of the next range, -1 if none
 * @param compact      true for the compact form
 */
static void
store_range(std::string &str_out, long &range_start, long &range_last, uint32_t amount,
            const long range_new, const bool compact) {
   const long min_distance = (compact && amount > 1) ? 1 : 2;
   if (range_last - range_start >= min_distance) {
      std::string str_range{};
      str_range += std::to_string(range_start);
      str_range += '-';
      str_range += std::to_string(range_last);
      store_item(str_out, str_range, amount, compact);
   } else {
      // write it as individual entries
      for (long i = range_start; i <= range_last; ++i) {
         store_item(str_out, std::to_string(i), amount, compact);
      }
   }
   range_start = range_last = range_new;
}

/**
 * @brief write an entry of complex_values
 *
 * The field writer of CE_stringval in the host level complex values.
 *
 * @param centry    the complex entry representing a complex_value
 * @param buffer    receives the text, appended
 * @param compact   write an id held more than once as id[shared=N] instead of repeating it
 * @return          #OCS_SPOOL_WRITE_DONE, the field always has a text
 */
static ocs_spool_write_result
write_CE_stringval_host_form(const ocs::tom::ConstElement<ocs::tom::CE> centry, std::string &buffer,
                             const bool compact) {
   DENTER(TOP_LAYER);

   std::string str_out{};

   // add the value of the complex_value to the output buffer
   const char *str_value = centry.get<CE_stringval>();
   if (str_value != nullptr) {
      str_out += str_value;
   } else {
      // should never happen - but you never know...
      double dbl_value = centry.get<CE_doubleval>();
      str_out += std::to_string(dbl_value);
   }
   buffer.append(str_out);
   str_out.clear();

   if (static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>()) == ocs::CEntry::Type::RSMAP) {
      /*
       * fill in the IDs from the CE_resource_map_list
       * we can have individual ids or a range or a combination of both
       *    gpu=2
       *    gpu=2(A B)
       *    gpu=2(1-2)
       *    gpu=4(A B 1-2)
       * and ids with per-instance characteristics, e.g.
       *    gpu=2(gpu0[device=/dev/nvidia0,memory=80G] gpu1[device=/dev/nvidia1,memory=80G])
       * we cannot use range functions from sgeobj lib as:
       *       - there is only the special case of ranges with step size 1
       *       - multiple occurrences of one entry are possible (0 0 0 1 1 1)
       * Range compaction only fires for consecutive numeric ids whose
       * RESL_properties list is empty; as soon as an id carries characteristics
       * the pending range is flushed and the characteristic-bearing id is
       * emitted individually. Characteristics themselves are sorted ascending
       * by CE_name (same convention as centry_list_sort) before emission; the
       * stored element order is not modified.
       * In the compact form an id held N > 1 times is written once with shared=N after the
       * characteristics, e.g. "0 0 0 0 1 1 1 1" as "0-1[shared=4]".
       */
      const auto resource_map = centry.get<CE_resource_map_list>();
      if (!resource_map.empty()) {
         long range_start = -1, range_last = -1, range_current;
         // How often the identifiers of the range being built occur. A range is written once
         // per occurrence, so it can only hold identifiers which occur equally often.
         uint32_t range_amount = 0;

         for (const ocs::tom::ConstElement<ocs::tom::RESL> resource : resource_map) {
            str_value = resource.get<RESL_value>();
            const uint32_t amount = resource.get<RESL_amount>();
            const auto props = resource.get<RESL_properties>();
            const bool has_props = !props.empty();

            if (has_props) {
               // flush any pending range before emitting a characteristic-bearing id
               if (range_start != -1) {
                  store_range(str_out, range_start, range_last, range_amount, -1, compact);
               }

               // build "id[k1=v1;k2=v2;...]" with characteristics sorted asc by CE_name
               std::vector<std::pair<std::string, std::string>> pairs;
               pairs.reserve(props.size());
               for (const ocs::tom::ConstElement<ocs::tom::CE> prop : props) {
                  const char *pname = prop.get<CE_name>();
                  const char *pval = prop.get<CE_stringval>();
                  pairs.emplace_back(pname != nullptr ? pname : "",
                                     pval != nullptr ? pval : "");
               }
               std::sort(pairs.begin(), pairs.end(),
                         [](const auto &a, const auto &b) { return a.first < b.first; });

               std::string decorated{str_value != nullptr ? str_value : ""};
               decorated += RSMAP_CHARACTERISTICS_OPEN;
               for (size_t i = 0; i < pairs.size(); ++i) {
                  if (i > 0) decorated += RSMAP_CHARACTERISTIC_SEPARATOR;
                  decorated += pairs[i].first;
                  decorated += '=';
                  decorated += pairs[i].second;
               }
               if (compact && amount > 1) {
                  decorated += RSMAP_CHARACTERISTIC_SEPARATOR;
                  append_shared(decorated, amount);
               }
               decorated += RSMAP_CHARACTERISTICS_CLOSE;
               store_item(str_out, decorated, compact ? 1 : amount, compact);
            } else if (ocs_rsmap_id_is_number(str_value, range_current)) {
               // can belong to a range
               if (range_start == -1) {
                  // a new potential range started
                  range_start = range_last = range_current;
                  range_amount = amount;
               } else {
                  // additional number in range
                  // An identifier joins the range only when it occurs as often as the ones
                  // already in it. "0 0 0 1" holds 0 three times and 1 once, and writing that
                  // as the range 0-1 would say that both occur equally often.
                  if (range_current == range_last + 1 && amount == range_amount) {
                     // we only support step = 1
                     // continue the range
                     range_last = range_current;
                  } else {
                     // store and start a new range
                     store_range(str_out, range_start, range_last, range_amount, range_current,
                                 compact);
                     range_amount = amount;
                  }
               }
            } else {
               // it is a name
               // if we have stored range values, then add the range to our output list
               if (range_start != -1) {
                  store_range(str_out, range_start, range_last, range_amount, -1, compact);
               }

               // add the non number value to our output list
               store_item(str_out, str_value, amount, compact);
            }
         }
         // we might end up having stored range values, add the range to our output list
         if (range_start != -1) {
            store_range(str_out, range_start, range_last, range_amount, -1, compact);
         }

         // add the RSMAP entries to the output buffer
         buffer.push_back('(');
         buffer.append(str_out);
         buffer.push_back(')');
      }
   }

   DRETURN(OCS_SPOOL_WRITE_DONE);
}

/**
 * @brief write an entry of complex_values for qconf
 *
 * With the per-instance characteristics (GCS) an id held more than once is written in the compact
 * form id[shared=N]. Without them the brackets are not available and the ids are repeated.
 *
 * @param centry    the complex entry representing a complex_value
 * @param buffer    receives the text, appended
 * @param alp       for returning errors, unused
 * @return          #OCS_SPOOL_WRITE_DONE, the field always has a text
 */
ocs_spool_write_result
write_CE_stringval_host(const ocs::tom::ConstElement<ocs::tom::CE> centry, std::string &buffer,
                        [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alp) {
#if defined(WITH_EXTENSIONS)
   return write_CE_stringval_host_form(centry, buffer, true);
#else
   return write_CE_stringval_host_form(centry, buffer, false);
#endif
}

/**
 * @brief write an entry of complex_values for classic spooling
 *
 * An id held more than once is repeated, as in the releases before shared=N, so that the spool
 * files stay readable for them.
 *
 * @param centry    the complex entry representing a complex_value
 * @param buffer    receives the text, appended
 * @param alp       for returning errors, unused
 * @return          #OCS_SPOOL_WRITE_DONE, the field always has a text
 */
ocs_spool_write_result
write_CE_stringval_host_spool(const ocs::tom::ConstElement<ocs::tom::CE> centry,
                              std::string &buffer,
                              [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alp) {
   return write_CE_stringval_host_form(centry, buffer, false);
}
