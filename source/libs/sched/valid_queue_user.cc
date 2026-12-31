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
 * @brief Access checks of the scheduler against user and project lists
 */
#include <cstring>
#include <string>

#include "uti/ocs_Bits.h"
#include "uti/ocs_Pattern.h"
#include "uti/sge_hostname.h"
#include "uti/sge_rmon_macros.h"

#include "tom/ocs_Types.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_advance_reservation.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_ARA.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_US.h"

#include "valid_queue_user.h"
#include "msg_qmaster.h"



/**
 * @brief Verify that all users of an AR have access
 *
 * Iterates over the AR_acl_list and proves that every entry has queue access.
 * If only one has no access the function returns false
 *
 * @param[out] alpp                answer list
 * @param[in]  ar                  advance reservation object
 * @param[in]  name                name of the object access is checked for,
 *                                 used in the message written to `alpp`
 * @param[in]  acl_list            the access lists of the object
 * @param[in]  xacl_list           the deny lists of the object
 * @param[in]  master_userset_list master userset list
 *
 * @return true if all have access false if only one has no access
 *
 * @note MT-NOTE: sge_ar_have_users_access() is MT safe
 */
bool sge_ar_have_users_access(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::ConstElement<ocs::tom::AR> ar,
                              const char *name, const ocs::tom::ConstList<ocs::tom::US> acl_list,
                              const ocs::tom::ConstList<ocs::tom::US> xacl_list,
                              const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);

   bool ret = true;

   for (auto acl_entry : ar.get<AR_acl_list>()) {
      auto user = acl_entry.get<ARA_name>();

      DPRINTF("check permissions for user %s\n", user);
      if (!ocs::is_hgroup_name(user)) {
         if (sge_has_access_(user, acl_entry.get<ARA_group>(), nullptr,
                             acl_list, xacl_list,master_userset_list) == 0) {
             answer_list_add_sprintf(alpp, STATUS_OK, ANSWER_QUALITY_INFO, MSG_AR_QUEUEDNOPERMISSIONS, name); 
            ret = false;
            break;
         }
      } else {
         /* skip preattached \@ sign */
         const char *acl_name = ++user;

         DPRINTF("acl :%s", acl_name);

         /* at first xacl */
         if (xacl_list && xacl_list.find_first<US_name>(acl_name)) {
            ret = false;
            break;
         }

         /* at second acl */
         if (acl_list && !acl_list.find_first<US_name>(acl_name)) {
            answer_list_add_sprintf(alpp, STATUS_OK, ANSWER_QUALITY_INFO, MSG_AR_QUEUEDNOPERMISSIONS, name); 
            ret = false;
            break;
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Is a user covered by one of the two user lists of an advance reservation?
 *
 * An entry is a user name, or the name of an access list with a leading `@`. A userset that does not exist or is not
 * of type ACL covers nobody; the first one is reported, because the caller has to decide what its absence means. The
 * scheduler gets the usersets of type ACL only, a job verification all of them: the check of the type gives both the
 * same result.
 *
 * @param[in]  ar_list             the allowed or the excluded users of the reservation, may be an empty handle
 * @param[in]  user                the user name
 * @param[in]  group               the user's primary group
 * @param[in]  grp_list            the user's supplementary groups, may be an empty handle
 * @param[in]  master_userset_list the defined usersets
 * @param[out] missing_list        name of the first userset that is missing or not of type ACL, unchanged if none is
 *
 * @return true if an entry covers the user, else false
 *
 * @note MT-NOTE: ocs_ar_list_contains_user() is MT safe
 */
static bool
ocs_ar_list_contains_user(const ocs::tom::ConstList<ocs::tom::ARA> ar_list, const char *user, const char *group,
                          const ocs::tom::ConstList<ocs::tom::ST> grp_list,
                          const ocs::tom::ConstList<ocs::tom::US> master_userset_list, std::string &missing_list) {
   DENTER(TOP_LAYER);

   for (const auto entry : ar_list) {
      const char *name = entry.get<ARA_name>();

      if (!ocs::is_hgroup_name(name)) {
         if (strcmp(user, name) == 0) {
            DRETURN(true);
         }
         continue;
      }

      // the name of the access list follows the @ sign
      const char *acl_name = name + 1;
      const auto userset = master_userset_list.find_first<US_name>(acl_name);
      if (!userset || !ocs::uti::has_all(userset.get<US_type>(), US_ACL)) {
         DPRINTF("userset " SFQ " of the advance reservation is missing or not of type ACL\n", acl_name);
         if (missing_list.empty()) {
            missing_list = acl_name;
         }
         continue;
      }
      if (sge_contained_in_access_list(user, group, grp_list, userset) == 1) {
         DRETURN(true);
      }
   }

   DRETURN(false);
}

/**
 * @brief May a user run jobs in an advance reservation?
 *
 * The excluded users of the reservation are checked first, then the allowed ones. A reservation can name a userset
 * that does not exist any more, or one that is only a department and no access list (CS-3785). Both count as missing:
 *    - without a list of excluded users nobody has access, as it is unknown who was excluded
 *    - a missing list of allowed users allows nobody; the other entries still do
 *
 * @param[in]  ar                  the advance reservation
 * @param[in]  user                the user name
 * @param[in]  group               the user's primary group
 * @param[in]  grp_list            the user's supplementary groups, may be an empty handle
 * @param[in]  master_userset_list the defined usersets
 * @param[out] missing_list        name of the access list whose absence is the reason for the refusal, else empty
 *
 * @return true if the user has access, else false
 *
 * @note MT-NOTE: ocs_ar_user_has_access() is MT safe
 */
bool
ocs_ar_user_has_access(const ocs::tom::ConstElement<ocs::tom::AR> ar, const char *user, const char *group,
                       const ocs::tom::ConstList<ocs::tom::ST> grp_list,
                       const ocs::tom::ConstList<ocs::tom::US> master_userset_list, std::string &missing_list) {
   DENTER(TOP_LAYER);

   missing_list.clear();

   // excluded users
   if (ocs_ar_list_contains_user(ar.get<AR_xacl_list>(), user, group, grp_list, master_userset_list, missing_list)) {
      // the user is excluded, whether or not another list is missing
      missing_list.clear();
      DRETURN(false);
   }
   if (!missing_list.empty()) {
      DRETURN(false);
   }

   // allowed users, everybody if there is no such list
   const auto acl_list = ar.get<AR_acl_list>();
   if (acl_list && !ocs_ar_list_contains_user(acl_list, user, group, grp_list, master_userset_list, missing_list)) {
      DRETURN(false);
   }

   // access is granted, a missing list did not matter
   missing_list.clear();
   DRETURN(true);
}
