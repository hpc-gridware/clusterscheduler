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
 * This code was generated from file source/libs/sgeobj/json/JTIX.json
 * DO NOT CHANGE
 */

/** @file
 * @brief Task Tickets: object type of the typed object model
 */

#include "tom/ocs_FieldTraits.h"
#include "sgeobj/tom/ocs_tom_boundaries.h"

/**
 * @brief The field numbers of JTIX, Task Tickets
 *
 * The enumeration is the type of every field number of JTIX, so a parameter
 * of this type takes the field numbers of JTIX only.
 */
enum JTIX_Field {
   /**
    * @brief Tickets
    *
    * Total number of tickets.
    */
   JTIX_tix = JTIX_LOWERBOUND,
   /**
    * @brief Override Tickets
    *
    * Override tickets.
    */
   JTIX_oticket,
   /**
    * @brief Functional Tickets
    *
    * Functional tickets.
    */
   JTIX_fticket,
   /**
    * @brief Sharetree Tickets
    *
    * Sharetree tickets.
    */
   JTIX_sticket,
   /**
    * @brief Share
    *
    * Job targeted proportion set by scheduler.
    */
   JTIX_share,
   /**
    * @brief Priority
    *
    * The priority derived from weighted normalized tickets and weighted normalized
    * static urgency. Changes with task due to GEEE ticket dependency.
    */
   JTIX_prio,
   /**
    * @brief Normalized Tickets
    *
    * Relative importance due to JTIX_tix amount in the range between 0.0 and 1.0.
    */
   JTIX_ntix,
   /**
    * @brief Queue Instance Name
    *
    * The granted queue instance (JG_qname) the tickets of an entry of JTIX_queues belong to.
    * Set only in the entries of JTIX_queues (CS-3330).
    */
   JTIX_qname,
   /**
    * @brief Granted Queue Instance Tickets
    *
    * The tickets of the granted queue instances of the task (JG_tickets), one entry per queue
    * instance that has them, keyed by JTIX_qname. Set only in the payload of sgeE_JOB_TICKETS_MOD,
    * where the receiver moves the entries into the granted queue instances of the task (CS-3330).
    */
   JTIX_queues,
};

namespace ocs::tom {

   /**
    * @brief Task Tickets
    *
    * The tickets and the priority the scheduler computes for an array task (JAT_tickets)
    * or for one of its granted queue instances (JG_tickets, OQ_tickets), and sends to qmaster
    * with the ticket orders. Not spooled.
    * A task or granted queue instance without this object has the values 0.
    * At queue instance level only the ticket values are used, the other fields stay 0.
    */
   struct JTIX {
      /** @brief The fields: number, name, type and flags, in the order of the field numbers */
      static constexpr FieldInfo fields[] = {
         {JTIX_tix, "JTIX_tix", FieldType::Double, Flag::None},
         {JTIX_oticket, "JTIX_oticket", FieldType::Double, Flag::None},
         {JTIX_fticket, "JTIX_fticket", FieldType::Double, Flag::None},
         {JTIX_sticket, "JTIX_sticket", FieldType::Double, Flag::None},
         {JTIX_share, "JTIX_share", FieldType::Double, Flag::None},
         {JTIX_prio, "JTIX_prio", FieldType::Double, Flag::None},
         {JTIX_ntix, "JTIX_ntix", FieldType::Double, Flag::None},
         {JTIX_qname, "JTIX_qname", FieldType::String, Flag::None},
         {JTIX_queues, "JTIX_queues", FieldType::List, Flag::None},
      };

      /** @brief The descriptor of the list library, derived from the field table */
      static constexpr auto descriptor = make_descriptor(fields);

      /** @brief The field names for the list library, derived from the field table */
      static constexpr auto names = field_names(fields);
   };

   /** @brief The field enumeration of JTIX belongs to JTIX */
   template <>
   struct TypeOf<JTIX_Field> {
      using type = JTIX;   ///< the object type
   };

   /** @brief JTIX_queues holds elements of JTIX */
   template <>
   struct SubType<JTIX_queues> {
      using type = JTIX;   ///< the sub-type
   };

} // namespace ocs::tom
