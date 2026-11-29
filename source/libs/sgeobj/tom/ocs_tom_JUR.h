#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2023-2026 HPC-Gridware GmbH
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

/*
 * This code was generated from file source/libs/sgeobj/json/JUR.json
 * DO NOT CHANGE
 */

/** @file
 * @brief Job Urgency: object type of the typed object model
 */

#include "tom/ocs_FieldTraits.h"
#include "sgeobj/tom/ocs_tom_boundaries.h"

/**
 * @brief The field numbers of JUR, Job Urgency
 *
 * The enumeration is the type of every field number of JUR, so a parameter
 * of this type takes the field numbers of JUR only.
 */
enum JUR_Field {
   /**
    * @brief Urgency
    *
    * SGEEE. Absolute static urgency importance. The admin can use arbitrary
    * weighting factors in the formula used to determine this number. So any
    * value is possible.
    */
   JUR_urg = JUR_LOWERBOUND,
   /**
    * @brief Normalised Urgency
    *
    * SGEEE. Relative importance due to static urgency in the range between 0.0
    * and 1.0. No need to make this a per task attribute as long as waiting time
    * and deadline remain job attributes.
    */
   JUR_nurg,
   /**
    * @brief Relative Resource Contribution
    *
    * SGEEE. Combined contribution to static urgency from all resources. This can
    * be any value. Actually this is a property of job category. This field is
    * needed only to provide it for diagnosis purposes it as per job information
    * via GDI.
    */
   JUR_rrcontr,
   /**
    * @brief Deadline Contribution
    *
    * SGEEE. Contribution to static urgency from the deadline. This can be any
    * value. No need to make this a per task attribute as long as the deadline
    * is a job attribute. Increases over time.
    */
   JUR_dlcontr,
   /**
    * @brief Waiting Time Contribution
    *
    * SGEEE. Contribution to static urgency from waiting time. This can be any
    * value. No need to make this a per task attribute as long as waiting time
    * is a job attribute. Increases over time.
    */
   JUR_wtcontr,
};

namespace ocs::tom {

   /**
    * @brief Job Urgency
    *
    * The urgency values the scheduler computes for a job (JB_urgency) and sends to qmaster
    * with the ticket orders. Needed only when scheduling code is run, not spooled.
    * A job without this object has the urgency values 0.
    */
   struct JUR {
      /** @brief The fields: number, name, type and flags, in the order of the field numbers */
      static constexpr FieldInfo fields[] = {
         {JUR_urg, "JUR_urg", FieldType::Double, Flag::None},
         {JUR_nurg, "JUR_nurg", FieldType::Double, Flag::None},
         {JUR_rrcontr, "JUR_rrcontr", FieldType::Double, Flag::None},
         {JUR_dlcontr, "JUR_dlcontr", FieldType::Double, Flag::None},
         {JUR_wtcontr, "JUR_wtcontr", FieldType::Double, Flag::None},
      };

      /** @brief The descriptor of the list library, derived from the field table */
      static constexpr auto descriptor = make_descriptor(fields);

      /** @brief The field names for the list library, derived from the field table */
      static constexpr auto names = field_names(fields);
   };

   /** @brief The field enumeration of JUR belongs to JUR */
   template <>
   struct TypeOf<JUR_Field> {
      using type = JUR;   ///< the object type
   };

} // namespace ocs::tom
