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
 * @brief Usersets: access lists and departments
 *
 * The same object serves both purposes, told apart by `US_type`. An entry
 * names either a user or, with a leading `@`, a UNIX group.
 *
 * @see sge_userset.h
 */
#include <cstdio>
#include <fnmatch.h>
#include <string>

#include "uti/ocs_Bits.h"
#include "uti/ocs_Pattern.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/parse.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_ARA.h"
#include "sgeobj/tom/ocs_tom_UE.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "tom/ocs_List.h"

#include "msg_common.h"

#include <sge_str.h>

/**
 * @brief Create a new userset
 *
 * Returns a userset carrying nothing but its name and the type every userset
 * created through the configuration commands has had: both an access list and a
 * department. It is the template `qconf -mu` offers for a name that does not
 * exist yet, and the one qmaster builds for it (CS-2823).
 *
 * The two usersets qmaster creates for itself - the manager and the operator
 * list - are access lists only and are built where they are needed.
 *
 * @param answer_list AN list
 * @param name the name the userset carries
 *
 * @return US object, or an empty handle with the reason in the answer list
 */
ocs::tom::ElementPtr<ocs::tom::US>
userset_create(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name) {
   DENTER(TOP_LAYER);

   ocs::tom::ElementPtr<ocs::tom::US> ret;

   if (name != nullptr) {
      ret = ocs::tom::ElementPtr<ocs::tom::US>::create();
      ret->set<US_name>(name);
      ret->set<US_type>(US_ACL | US_DEPT);
   } else {
      answer_list_add_sprintf(answer_list, STATUS_ERROR1, ANSWER_QUALITY_ERROR, MSG_INAVLID_PARAMETER_IN_S, __func__);
   }

   DRETURN(ret);
}

/**
 * @brief Validate an acl list
 *
 * Checks if all entries of an acl list (e.g. user list of a pe)
 * are contained in the master userset list.
 *
 * @param acl_list the acl list to check (US), may be an empty handle
 * @param alpp answer list pointer
 * @param master_userset_list the defined usersets to check against (US)
 *
 * @return STATUS_OK, if everything is OK
 */
int userset_list_validate_acl_list(const ocs::tom::ConstList<ocs::tom::US> acl_list,
                                   ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                   const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);

   for (const auto usp : acl_list) {
      const char *name = usp.get<US_name>();
      if (!master_userset_list.find_first<US_name>(name)) {
         ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_CQUEUE_UNKNOWNUSERSET_S, name ? name : "<nullptr>");
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   DRETURN(STATUS_OK);
}



/**
 * @brief All user sets names in list must exist
 *
 * All the user set names in the acl_list must be defined in the qmaster
 * user set lists. The user set is diferentiated from user names by @ sign
 *
 * @param acl_list the acl list to check, e.g. AR_acl_list or AR_xacl_list; may be an empty handle
 * @param alpp answer list pointer
 * @param master_userset_list the defined usersets to check against (US)
 *
 * @return STATUS_OK if no error,  STATUS_EUNKNOWN otherwise
 *
 * @note MT-NOTE: userset_list_validate_access() is not MT safe
 */
int userset_list_validate_access(const ocs::tom::ConstList<ocs::tom::ARA> acl_list,
                                 ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                 const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);

   for (const auto usp : acl_list) {
      const char *user = usp.get<ARA_name>();
      if (ocs::is_hgroup_name(user)){
         user++;  /* jump ower the @ sign */
         if (!master_userset_list.find_first<US_name>(user)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_CQUEUE_UNKNOWNUSERSET_S, user ? user : "<nullptr>");
            DRETURN(STATUS_EUNKNOWN);
         }
      }
   }

   DRETURN(STATUS_OK);
}

/** @brief Check that the usersets in an access list of an advance reservation are of type ACL
 *
 * Only a userset whose type contains ACL can say who has access. A userset that is a department as well is fine.
 * A userset that does not exist is not reported here, see userset_list_validate_access().
 *
 * @param acl_list the access list to check, AR_acl_list or AR_xacl_list; may be an empty handle
 * @param alpp receives an error message for every userset of another type
 * @param master_userset_list the defined usersets
 * @return true if all usersets are of type ACL, else false
 *
 * @note MT-NOTE: ocs_userset_list_validate_acl_type() is MT safe
 */
bool ocs_userset_list_validate_acl_type(const ocs::tom::ConstList<ocs::tom::ARA> acl_list,
                                        ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                        const ocs::tom::ConstList<ocs::tom::US> master_userset_list) {
   DENTER(TOP_LAYER);

   bool ret = true;

   for (const auto entry : acl_list) {
      const char *name = entry.get<ARA_name>();
      if (!ocs::is_hgroup_name(name)) {
         continue;
      }
      name++; // skip the @ sign

      const auto userset = master_userset_list.find_first<US_name>(name);
      if (userset && !ocs::uti::has_all(userset.get<US_type>(), US_ACL)) {
         ERROR_ANSWER(alpp, STATUS_ESEMANTIC, MSG_AR_USERSETNOACL_S, name);
         ret = false;
      }
   }

   DRETURN(ret);
}


/**
 * @brief Verify entries of a user set
 *
 * Validates all entries of a userset.
 *
 * @param userset the userset to check (US)
 * @param alpp answer list pointer, if answer is expected. In any case, errors are output using the ERROR macro.
 *
 * @return STATUS_OK, if everything is OK
 */
int userset_validate_entries(const ocs::tom::ConstElement<ocs::tom::US> userset,
                             ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   for (const auto ep : userset.get<US_entries>()) {
      if (!ep.get<UE_name>()) {
         ERROR_ANSWER(alpp, STATUS_ESEMANTIC, SFNMAX, MSG_US_INVALIDUSERNAME);
         DRETURN(STATUS_ESEMANTIC);
      }
   }

   DRETURN(STATUS_OK);
}


/**
 * @brief Append the names of userset type bits
 *
 * Appends the names of the set bits, separated by blanks. Nothing is appended when no bit with a name is set;
 * the caller decides what stands for such a value (the spooled form is the plain number then).
 *
 * @param out the string to append to; its content is kept
 * @param type the bit field (`US_type`)
 * @return true if a name was appended, false if none was
 *
 * @note MT-NOTE: ocs_userset_type_append() is MT safe
 *
 * @see #ocs_userset_type_parse
 */
bool ocs_userset_type_append(std::string &out, const uint32_t type) {
   bool append = false;

   for (int i = 0; userset_types[i] != nullptr; i++) {
      if ((type & (1 << i)) != 0) {
         if (append) {
            out.push_back(' ');
         }
         out.append(userset_types[i]);
         append = true;
      }
   }
   return append;
}


/**
 * @brief Parse a userset type from its names
 *
 * A missing or empty value is an error, as is a name given twice or an
 * unknown name; the bits understood before such a name are stored all the
 * same, a missing value stores no bit.
 *
 * @param[out] answer_list errors will be reported here
 * @param value the type names, or nullptr
 * @return whether the value was understood, and the bits to store in either case
 *
 * @note MT-NOTE: ocs_userset_type_parse() is MT safe
 *
 * @see #ocs_userset_type_append
 */
std::pair<bool, uint32_t> ocs_userset_type_parse(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *value) {
   DENTER(TOP_LAYER);

   bool ret = true;
   uint32_t type = 0;

   if (value != nullptr && *value != 0) {
      if (!sge_parse_bitfield_str(value, userset_types, &type, "userset type", answer_list, false)) {
         ret = false;
      }
   } else { /* value == nullptr || *value == 0 */
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_GDI_READCONFIGFILEEMPTYSPEC_S, "userset type");
      ret = false;
   }

   DRETURN(std::make_pair(ret, type));
}


/**
 * @brief Append the names of a userset list, separated by a blank
 *
 * @param out the string to append to; its content is kept
 * @param this_list the usersets to render (US), may be an empty handle; `NONE` for no entries
 * @return @p out
 *
 * @note MT-NOTE: ocs_userset_list_append() is MT safe
 */
std::string &ocs_userset_list_append(std::string &out, const ocs::tom::ConstList<ocs::tom::US> this_list) {
   DENTER(BASIS_LAYER);

   bool printed = false;

   for (const auto elem : this_list) {
      if (const char *name = elem.get<US_name>(); name != nullptr) {
         out.append(name);
      }
      if (elem.next()) {
         out.push_back(' ');
      }
      printed = true;
   }
   if (!printed) {
      out.append(NONE_STR);
   }
   DRETURN(out);
}


/**
 * @brief Find a group name in a userset's entry list
 *
 * A userset entry naming a UNIX group is written with a leading `@`; the
 * caller strips it before calling this.
 *
 * @param group_name_without_prefix the group name, without the `@`
 * @param user_group_list the userset's entries (UE), may be an empty handle
 * @return true if an entry names the group or a pattern of an entry matches it
 */
static bool find_name_as_group(const char *group_name_without_prefix,
                               const ocs::tom::ConstList<ocs::tom::UE> user_group_list) {
   DENTER(TOP_LAYER);
   bool found = false;

   std::string group_entry;
   ocs::uti::sprintf_append(group_entry, "@%s", group_name_without_prefix);
   const char *group = group_entry.c_str();
   if (user_group_list.find_first<UE_name>(group)) {
      found = true;
   } else if (ocs::is_pattern(group_name_without_prefix)) {
      for (const auto acl_entry : user_group_list) {
         const char *entry_name = acl_entry.get<UE_name>();
         if (entry_name != nullptr && fnmatch(group, entry_name, 0) == 0) {
            found = true;
            break;
         }
      }
   }
   DRETURN(found);
}

/**
 * @brief Find a user name in a userset's entry list
 *
 * @param user_name the user to look for
 * @param user_group_list the userset's entries (UE), may be an empty handle
 * @return true if an entry names the user or a pattern of an entry matches it
 */
static bool find_name_as_user(const char *user_name, const ocs::tom::ConstList<ocs::tom::UE> user_group_list) {
   DENTER(TOP_LAYER);
   bool found = false;
   if (user_group_list.find_first<UE_name>(user_name)) {
      found = true;
   } else if (ocs::is_pattern(user_name)) {
      for (const auto acl_entry : user_group_list) {
         const char *entry_name = acl_entry.get<UE_name>();
         if (entry_name != nullptr && fnmatch(user_name, entry_name, 0) == 0) {
            found = true;
            break;
         }
      }
   }
   DRETURN(found);
}

/**
 * @brief Is a user covered by one access list?
 *
 * An entry matches either the user name or one of the user's groups, the
 * latter written with a leading `@`.
 *
 * The supplementary groups stay an untyped list: callers pass a bare nullptr
 * for them together with typed access lists.
 *
 * @param user the user name
 * @param group the user's primary group
 * @param grp_list the user's supplementary groups (ST), checked; may be nullptr
 * @param acl the access list to check (US)
 * @return 1 when the user is contained, 0 when not
 */
int sge_contained_in_access_list(const char *user, const char *group, const ocs::tom::ListData *grp_list,
                                 const ocs::tom::ConstElement<ocs::tom::US> acl) {
   DENTER(TOP_LAYER);
   bool found = false;
   const auto user_list = acl.get<US_entries>();

   // user name
   if (user != nullptr) {
      found = find_name_as_user(user, user_list);
   }

   // primary group name
   if (!found && group != nullptr) {
      found = find_name_as_group(group, user_list);
   }

   // supplementary groups
   if (!found && grp_list != nullptr && mconf_get_enable_sup_grp_eval()) {
      for (const auto grp_elem : ocs::tom::ConstList<ocs::tom::ST>(grp_list)) {
         found = find_name_as_group(grp_elem.get<ST_name>(), user_list);
         if (found) {
            break;
         }
      }
   }

   DRETURN(found ? 1 : 0);
}


/**
 * @brief Is a user covered by any of several access lists?
 *
 * @param user the user name; may be nullptr
 * @param group the user's primary group; may be nullptr
 * @param grp_list the user's supplementary groups (ST), checked; may be nullptr
 * @param acl the access lists to check, by name (US), may be an empty handle
 * @param acl_list the defined usersets the names resolve against (US)
 * @return 1 when the user is contained in at least one, 0 when not, -1 when
 *         both `user` and `group` were nullptr
 */
int sge_contained_in_access_list_(const char *user, const char *group, const ocs::tom::ListData *grp_list,
                                  const ocs::tom::ConstList<ocs::tom::US> acl,
                                  const ocs::tom::ConstList<ocs::tom::US> acl_list) {
   DENTER(TOP_LAYER);

   for (const auto acl_search : acl) {
      const auto acl_found = acl_list.find_first<US_name>(acl_search.get<US_name>());
      if (acl_found) {
         /* ok - there is such an access list */
         if (sge_contained_in_access_list(user, group, grp_list, acl_found)) {
            DRETURN(1);
         }
      } else {
         DPRINTF("cannot find userset list entry \"%s\"\n", acl_search.get<US_name>());
      }
   }
   DRETURN(0);
}


/**
 * @brief Check if a user has access to a queue
 *
 * @param user The user name
 * @param group The primary group name
 * @param grp_list The supplementary group list (ST), checked; may be nullptr
 * @param q The queue instance (QU)
 * @param acl_list The list of ACLs (US)
 * @return 1 if the user has access, 0 otherwise
 */
int sge_has_access(const char *user, const char *group, const ocs::tom::ListData *grp_list,
                   const ocs::tom::ConstElement<ocs::tom::QU> q, const ocs::tom::ConstList<ocs::tom::US> acl_list) {
   return sge_has_access_(user, group, grp_list, q.get<QU_acl>(), q.get<QU_xacl>(), acl_list);
}


/**
 * @brief Check if a user has access to an object
 *
 * The supplementary groups stay an untyped list: callers pass a bare nullptr
 * for them together with typed access lists.
 *
 * @param user The user name
 * @param group The primary group name
 * @param grp_list The supplementary group list (ST), checked; may be nullptr
 * @param q_acl The ACL (US), may be an empty handle
 * @param q_xacl The XACL (US), may be an empty handle
 * @param acl_list The list of ACLs (US)
 * @return 1 if the user has access, 0 otherwise
 */
int sge_has_access_(const char *user, const char *group, const ocs::tom::ListData *grp_list,
                    const ocs::tom::ConstList<ocs::tom::US> q_acl, const ocs::tom::ConstList<ocs::tom::US> q_xacl,
                    const ocs::tom::ConstList<ocs::tom::US> acl_list) {
   DENTER(TOP_LAYER);

   // deny access when a xacl entry was not found in acl_list
   int ret = sge_contained_in_access_list_(user, group, grp_list, q_xacl, acl_list);
   if (ret < 0 || ret == 1) {
      DRETURN(0);
   }

   // no entry in allowance list - ok everyone
   if (!q_acl) {
       DRETURN(1);
   }

   ret = sge_contained_in_access_list_(user, group, grp_list, q_acl, acl_list);
   if (ret < 0) {
      DRETURN(0);
   }
   // we're explicitly allowed to access
   if (ret) {
      DRETURN(1);
   }

   // there is an allowance list but the owner isn't there -> denied
   DRETURN(0);
}


