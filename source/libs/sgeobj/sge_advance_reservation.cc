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
 * @brief Advance reservations: resources held for a time window
 *
 * A reservation is granted once and then moves through the states in
 * @ref ar_state_t as its start and end times pass; jobs submitted into it run
 * against the resources it already holds.
 *
 * @see sge_advance_reservation.h
 */

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string_view>

#include "uti/ocs_Bits.h"
#include "uti/ocs_Pattern.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_qref.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_ARA.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_QR.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_US.h"

#include "msg_qmaster.h"
#include "uti/sge.h"

/** @brief Log a warning for every userset of a reservation that cannot tell who has access
 *
 * Such a userset is missing or not of type ACL. The scheduler refuses the jobs in question, see
 * ocs_ar_user_has_access().
 *
 * @param ar_id the id of the reservation
 * @param acl_list its allowed or its excluded users; may be an empty handle
 * @param master_userset_list the defined usersets
 *
 * @note MT-NOTE: ocs_ar_warn_unusable_usersets() is MT safe
 */
static void
ocs_ar_warn_unusable_usersets(const uint32_t ar_id, const ocs::tom::ConstList<ocs::tom::ARA> acl_list,
                              const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);

   for (const auto entry : acl_list) {
      const char *name = entry.get<ARA_name>();
      if (!ocs::is_hgroup_name(name)) {
         continue;
      }
      name++; // skip the @ sign

      const auto userset = master_userset_list.find_first<US_name>(name);
      if (!userset || !ocs::uti::has_all(userset.get<US_type>(), US_ACL)) {
         WARNING(MSG_AR_USERSETMISSING_US, ar_id, name);
      }
   }

   DRETURN_VOID;
}

/** @brief Log a warning for every complex the requests of a reservation need and that does not exist
 *
 * That is the requested complex itself or a characteristic named in a resource map request.
 *
 * To be called after centry_list_fill_request() failed. It clears the type of every request it cannot fill in, and
 * the scheduler refuses jobs with such a request.
 *
 * @param ar_id the id of the reservation
 * @param request_list its requests
 * @param master_centry_list the defined complex entries
 * @return true if a missing complex is the only reason of the failure
 *
 * @note MT-NOTE: ocs_ar_warn_missing_complexes() is MT safe
 */
static bool
ocs_ar_warn_missing_complexes(const uint32_t ar_id, const ocs::tom::ConstList<ocs::tom::CE> request_list,
                              const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(TOP_LAYER);

   bool only_missing = true;
   for (const auto request : request_list) {
      const std::vector<std::string> missing = ocs_centry_request_missing_complexes(request, master_centry_list);
      for (const std::string &name : missing) {
         WARNING(MSG_AR_COMPLEXMISSING_US, ar_id, name.c_str());
      }
      if (missing.empty() && request.get<CE_valtype>() == 0) {
         only_missing = false;
      }
   }

   DRETURN(only_missing);
}

/**
 * @brief Validate a advance reservation
 *
 * Ensures a new ar has valid start and end times
 *
 * @param ar the ar to check
 * @param alpp answer list pointer
 * @param in_master are we in qmaster?
 * @param is_spool do we validate for spooling?
 * @param master_cqueue_list the cluster queues the reservation may name
 * @param master_hgroup_list the host groups it may name
 * @param master_centry_list the complex entries its requests may name
 * @param master_ckpt_list the checkpointing environments it may name
 * @param master_pe_list the parallel environments it may name
 * @param master_userset_list the usersets its access lists may name
 *
 * @return true if OK, else false
 *
 * @note MT-NOTE: ar_validate() is MT safe
 */
bool ar_validate(const ocs::tom::Element<ocs::tom::AR> ar, ocs::tom::ListPtr<ocs::tom::AN> *alpp, const bool in_master,
                 const bool is_spool, const ocs::tom::ConstList<ocs::tom::CQ> master_cqueue_list,
                 const ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list,
                 const ocs::tom::ConstList<ocs::tom::CE> master_centry_list,
                 const ocs::tom::ConstList<ocs::tom::CK> master_ckpt_list,
                 const ocs::tom::ConstList<ocs::tom::PE> master_pe_list,
                 const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);

   uint64_t start_time;
   uint64_t end_time;
   uint64_t duration;
   uint64_t now64 = sge_get_gmt64();

   /*   AR_start_time, SGE_ULONG        */
   if ((start_time = ar.get<AR_start_time>()) == 0) {
      start_time = now64;
      ar.set<AR_start_time>(start_time);
   }

   /*   AR_end_time, SGE_ULONG        */
   end_time = ar.get<AR_end_time>();
   duration = ar.get<AR_duration>();
   
   if (end_time == 0 && duration == 0) {
      answer_list_add_sprintf(alpp, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              MSG_AR_MISSING_VALUE_S, "end time or duration");
      goto ERROR;
   } else if (end_time == 0) {
      end_time = duration_add_offset(start_time, duration);
      duration = end_time  - start_time;
      ar.set<AR_end_time>(end_time);
      ar.set<AR_duration>(duration);
   } else if (duration == 0) {
      duration = end_time - start_time;
      ar.set<AR_duration>(duration);
   }

   if ((end_time - start_time) != duration) {
      answer_list_add_sprintf(alpp, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              MSG_AR_START_END_DURATION_INVALID);
      goto ERROR;
   }

   if (start_time > end_time) {
      answer_list_add_sprintf(alpp, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              MSG_AR_START_LATER_THAN_END);
      goto ERROR;
   }
   
   if (!is_spool) {
      if (start_time < now64) {
         answer_list_add_sprintf(alpp, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                 MSG_AR_START_IN_PAST);
         goto ERROR;
      }
   }
   /*   AR_owner, SGE_STRING */
   
   if (in_master) {
      /*    AR_name, SGE_STRING */
      ocs_null_out_none<AR_name>(ar);
      if (object_verify_name<AR_name>(ar, alpp)) {
         goto ERROR;
      }
      /*   AR_account, SGE_STRING */
      ocs_null_out_none<AR_account>(ar);
      if (!ar.get<AR_account>()) {
         ar.set<AR_account>(DEFAULT_ACCOUNT);
      } else {
         if (verify_str_key(alpp, ar.get<AR_account>(), MAX_VERIFY_STRING,
         "account string", QSUB_TABLE) != STATUS_OK) {
            goto ERROR;
         }
      }
      /*   AR_project, SGE_STRING */
      ocs_null_out_none<AR_project>(ar);
      /*   AR_verify, SGE_ULONG              just verify the reservation or final case */
      /*   AR_error_handling, SGE_ULONG      how to deal with soft and hard exceptions */
      /*   AR_checkpoint_name, SGE_STRING    Named checkpoint */
      ocs_null_out_none<AR_checkpoint_name>(ar);
      {
         /* request for non existing ckpt object will be refused */
         const char *ckpt_name = nullptr;

         ckpt_name = ar.get<AR_checkpoint_name>();
         if (ckpt_name != nullptr) {
            const auto ckpt_ep = master_ckpt_list.find_first<CK_name>(ckpt_name);
            if (!ckpt_ep) {
               ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_JOB_CKPTUNKNOWN_S, ckpt_name);
               goto ERROR;
            }
          }
      }
      /*   AR_resource_list, SGE_LIST */
      {
         ocs::tom::ListPtr<ocs::tom::AN> fill_answers;
         if (centry_list_fill_request(ar.get<AR_resource_list>(),
                                      &fill_answers, master_centry_list, false, true, false)) {
            // CS-3789: a reservation read from the spool area is kept without the complex, it would be lost
            // together with its jobs; ar_initialize_resource_booking() puts it into state error
            if (!is_spool ||
                !ocs_ar_warn_missing_complexes(ar.get<AR_id>(), ar.get<AR_resource_list>(), master_centry_list)) {
               answer_list_append_list(alpp, &fill_answers);
               goto ERROR;
            }
            fill_answers.reset();
         }
         answer_list_append_list(alpp, &fill_answers);
         if (compress_ressources(alpp, ar.get<AR_resource_list>(), SGE_OBJ_AR)) {
            goto ERROR;
         }
         
         if (!centry_list_is_correct(ar.get<AR_resource_list>(), alpp)) {
            goto ERROR;
         }
      }
      /*   AR_queue_list, SGE_LIST */
      if (!qref_list_is_valid(ar.get<AR_queue_list>(), alpp, master_cqueue_list, master_hgroup_list,
                              master_centry_list)) {
         goto ERROR;
      }
      /*   AR_mail_options, SGE_ULONG   */
      /*   AR_mail_list, SGE_LIST */
      if (!ocs_mailrec_verify_list(ar.get<AR_mail_list>(), alpp)) {
         goto ERROR;
      }

      /*   AR_master_queue_list  -masterq wc_queue_list, SGE_LIST bind master task to queue(s) */
      if (!qref_list_is_valid(ar.get<AR_master_queue_list>(), alpp, master_cqueue_list, master_hgroup_list,
                              master_centry_list)) {
         goto ERROR;
      }
       
      
      /*   AR_pe, SGE_STRING,  AR_pe_range, SGE_LIST */
      ocs_null_out_none<AR_pe>(ar);
      {
         const char *pe_name = nullptr;
         ocs::tom::List<ocs::tom::RN> pe_range = nullptr;
         
         pe_name = ar.get<AR_pe>();
         if (pe_name) {
            const auto pep = pe_list_find_matching(master_pe_list, pe_name);
            if (!pep) {
               ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_JOB_PEUNKNOWN_S, pe_name);
               goto ERROR;
            }
            /* check pe_range */
            pe_range = ar.get<AR_pe_range>();
            if (object_verify_pe_range(alpp, pe_name, pe_range, SGE_OBJ_AR)!=STATUS_OK) {
               goto ERROR;
            }
         }
      }

      /*   AR_allocation_rule, SGE_STRING - from qrsub -par */
      {
         const char *allocation_rule = ar.get<AR_allocation_rule>();
         if (allocation_rule != nullptr) {
            /* The rule overrides the allocation_rule of the requested PE, so there has to be one.
             * Unlike a job, which can still be given a PE with qalter -pe, an AR keeps the PE it was
             * submitted with, and a rule which can never apply would only mislead the reader of
             * qrstat output. */
            if (ar.get<AR_pe>() == nullptr) {
               answer_list_add_sprintf(alpp, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, SFNMAX,
                                       MSG_AR_PAR_WITHOUT_PE);
               goto ERROR;
            }
            /* same check qsub -par gets, see sge_job_verify_adjust() */
            if (!pe_validate_allocation_rule(alpp, allocation_rule)) {
               goto ERROR;
            }
         }
      }

      /*   AR_acl_list, AR_xacl_list, SGE_LIST */
      // CS-3785: a reservation read from the spool area is kept, it would be lost together with its jobs; the
      // scheduler copes with a missing userset
      if (is_spool) {
         ocs_ar_warn_unusable_usersets(ar.get<AR_id>(), ar.get<AR_acl_list>(), master_userset_list);
         ocs_ar_warn_unusable_usersets(ar.get<AR_id>(), ar.get<AR_xacl_list>(), master_userset_list);
      } else {
         if (userset_list_validate_access(ar.get<AR_acl_list>(), alpp, master_userset_list) != STATUS_OK ||
             userset_list_validate_access(ar.get<AR_xacl_list>(), alpp, master_userset_list) != STATUS_OK) {
            goto ERROR;
         }

         const bool acl_ok = ocs_userset_list_validate_acl_type(ar.get<AR_acl_list>(), alpp, master_userset_list);
         const bool xacl_ok = ocs_userset_list_validate_acl_type(ar.get<AR_xacl_list>(), alpp, master_userset_list);
         if (!acl_ok || !xacl_ok) {
            goto ERROR;
         }
      }

      if (is_spool) {
         std::string cqueue_buffer;
         std::string hostname_buffer;
         for (ocs::tom::Element<ocs::tom::JG> jg : ar.get<AR_granted_slots>()){
            const char *qname = jg.get<JG_qname>();
            bool has_hostname = false;
            bool has_domain = false;

            ocs_cqueue_name_split(qname, cqueue_buffer, hostname_buffer, &has_hostname, &has_domain);
            // a name without a host part gives no host, as for the first entry; the reused sge_dstring buffer gave
            // "" for later ones (CS-3463)
            const char *hostname = hostname_buffer.empty() ? nullptr : hostname_buffer.c_str();
            jg.set<JG_qhostname>(ocs::tom::Host(hostname));
         }
      }
      /*   AR_type,  SGE_ULONG     */
      /*   AR_state, SGE_ULONG               state of the AR */
      if(ar.get<AR_state>() == ARL_UNKNOWN){
         ar.set<AR_state>(ARL_CREATION);  
      }
   }
   DRETURN(true);

ERROR:
   DRETURN(false);
}


/**
 * @brief Converts a string to a event id
 *
 * Converts a human readable event string to the corresponding
 * event if.
 *
 * @param string string
 *
 * @return the event id
 *
 * @note MT-NOTE: ar_get_event_from_string() is not MT safe
 */
ar_state_event_t
ar_get_event_from_string(const char *string) {
   DENTER(TOP_LAYER);

   ar_state_event_t ret = ARL_UNKNOWN;

   if (string != nullptr) {
      if (!strcmp(MSG_AR_EVENT_STATE_UNKNOWN, string)) {
         ret = ARL_UNKNOWN;
      } else if (!strcmp(MSG_AR_EVENT_STATE_CREATION, string)) {
         ret = ARL_CREATION;
      } else if (!strcmp(MSG_AR_EVENT_STATE_STARTIME_REACHED, string)) {
         ret = ARL_STARTTIME_REACHED;
      } else if (!strcmp(MSG_AR_EVENT_STATE_ENDTIME_REACHED, string)) {
         ret = ARL_ENDTIME_REACHED;
      } else if (!strcmp(MSG_AR_EVENT_STATE_UNSATISFIED, string)) {
         ret = ARL_UNSATISFIED;
      } else if (!strcmp(MSG_AR_EVENT_STATE_OK, string)) {
         ret = ARL_OK;
      } else if (!strcmp(MSG_AR_EVENT_STATE_TERMINATED, string)) {
         ret = ARL_TERMINATED;
      } 
   } 
   DRETURN(ret);
}

/**
 * @brief Converts a state event to a string
 *
 * Converts a state event id to a human readable string.
 *
 * @param event state event id
 *
 * @return string
 *
 * @note MT-NOTE: ar_get_string_from_event() is not MT safe
 */
const char *
ar_get_string_from_event(ar_state_event_t event) {
   DENTER(TOP_LAYER);

   const char *ret = MSG_AR_EVENT_STATE_UNKNOWN;
   switch(event) {
      case ARL_UNKNOWN:
         ret = MSG_AR_EVENT_STATE_UNKNOWN;
         break;
      case ARL_CREATION:
         ret = MSG_AR_EVENT_STATE_CREATION;
         break;
      case ARL_STARTTIME_REACHED:
         ret = MSG_AR_EVENT_STATE_STARTIME_REACHED;
         break;
      case ARL_ENDTIME_REACHED:
         ret = MSG_AR_EVENT_STATE_ENDTIME_REACHED;
         break;
      case ARL_UNSATISFIED:
         ret = MSG_AR_EVENT_STATE_UNSATISFIED;
         break;
      case ARL_OK:
         ret = MSG_AR_EVENT_STATE_OK;
         break;
      case ARL_TERMINATED:
         ret = MSG_AR_EVENT_STATE_TERMINATED;
         break;
      case ARL_DELETED:
         ret = MSG_AR_EVENT_STATE_DELETED;
         break;
      default:
         /* should never happen */
         DTRACE;
         break;
   }
   DRETURN(ret);
}

/**
 * @brief The letter qrstat and the reporting write for an AR state
 *
 * @param state ar state
 * @return the letter, `u` for an unknown state; a string literal, it lives as long as the program
 *
 * @note MT-NOTE: ocs_ar_state_letter() is MT safe
 */
const char *ocs_ar_state_letter(const ar_state_t state) {
   switch (state) {
      case AR_WAITING:
         return "w";
      case AR_RUNNING:
         return "r";
      case AR_EXITED:
         return "x";
      case AR_DELETED:
         return "d";
      case AR_ERROR:
         return "E";
      case AR_WARNING:
         return "W";
      default:
         return "u";
   }
}

/**
 * @brief Has AR errors?
 *
 * Check if one of the reserved queues is in state where jobs can not be
 * running
 *
 * @param ar advance reservation object (AR)
 *
 * @return true if has errors false if has no errors
 *
 * @note MT-NOTE: sge_ar_has_errors() is MT safe
 */
bool sge_ar_has_errors(const ocs::tom::ConstElement<ocs::tom::AR> ar) {
   DENTER(TOP_LAYER);

   bool ret = false;

   if (ar.get<AR_qi_errors>() != 0) {
      ret = true;
   }

   DRETURN(ret);
}

/**
 * @brief Tell whether the text of a `qrdel` argument is an advance reservation id or a name
 *
 * @param text the text, may be nullptr
 * @param[out] id receives the id if the text is one; unchanged otherwise
 * @return what the text is; ocs::ArIdText::Invalid for nullptr
 *
 * @note MT-NOTE: ocs_ar_id_parse() is MT safe
 */
ocs::ArIdText
ocs_ar_id_parse(const char *const text, uint32_t &id) {
   if (text == nullptr) {
      return ocs::ArIdText::Invalid;
   }
   // strict (CS-3466): decimal only, an overflow is an error; strtol(text, &end, 0) read "010" as 8, "0x10" as 16
   // and cut "4294967298" to 2
   if (ocs::uti::parse_number(text, id)) {
      return ocs::ArIdText::Id;
   }
   // a number with a sign: "+4294967298" is out of range, "-1" no id (before, it was 4294967295)
   std::string_view digits = ocs::uti::trim_whitespace(text);
   const bool negative = !digits.empty() && digits.front() == '-';
   if (!digits.empty() && (digits.front() == '+' || negative)) {
      digits.remove_prefix(1);
   }
   if (!digits.empty() && std::all_of(digits.begin(), digits.end(),
                                      [](const char c) { return isdigit(static_cast<unsigned char>(c)) != 0; })) {
      return negative ? ocs::ArIdText::Invalid : ocs::ArIdText::OutOfRange;
   }
   if (isdigit(static_cast<unsigned char>(text[0])) != 0) {
      return ocs::ArIdText::Invalid;
   }
   return ocs::ArIdText::Name;
}
