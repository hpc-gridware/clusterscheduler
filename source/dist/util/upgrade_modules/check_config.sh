#!/bin/sh
#
# Checks of a saved configuration (save_config.sh) before an upgrade
# Scriptname: check_config.sh
# Module: upgrade functions
#
#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2026 HPC-Gridware GmbH
#
#  Licensed under the Apache License, Version 2.0 (the "License");
#  you may not use this file except in compliance with the License.
#  You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
#  Unless required by applicable law or agreed to in writing, software
#  distributed under the License is distributed on an "AS IS" BASIS,
#  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#  See the License for the specific language governing permissions and
#  limitations under the License.
#
###########################################################################
#___INFO__MARK_END_NEW__

# This file only defines functions. It is sourced by inst_sge -upd, upgrade_config.sh and load_config.sh,
# after util/install_modules/inst_common.sh. The checks only read the backup directory.

## @brief Is the saved configuration older than 9.2, or of an unknown version?
#
# @param $1 the version string of the backup, e.g. "GCS 9.1.0beta1 (210226-1224)"
# @return 0 for a version before 9.2 and for one that cannot be read, 1 for 9.2 and newer
IsSavedBefore92()
{
   isb_version=`echo "$1" | awk '{print $2}'`
   isb_major=`echo "$isb_version" | cut -d. -f1 | tr -cd '0-9'`
   isb_minor=`echo "$isb_version" | cut -d. -f2 | tr -cd '0-9'`
   if [ -n "$isb_major" ] && [ -n "$isb_minor" ]; then
      if [ "$isb_major" -gt 9 ] || { [ "$isb_major" -eq 9 ] && [ "$isb_minor" -ge 2 ]; }; then
         return 1
      fi
   fi
   return 0
}

## @brief Remember a reason to refuse the backup, for the log file of the caller
#
# @param $1 the reason in one line
# @return 0; the reason is appended to CHECK_CONFIG_ERROR
AddCheckConfigError()
{
   if [ -n "$CHECK_CONFIG_ERROR" ]; then
      CHECK_CONFIG_ERROR="$CHECK_CONFIG_ERROR; $1"
   else
      CHECK_CONFIG_ERROR="$1"
   fi
   return 0
}

## @brief Refuse a user-defined access list named manager or operator (CS-2394)
#
# Since 9.2 the access list (userset) names "manager" and "operator" are reserved - they hold the
# manager and operator lists of the cluster. A cluster older than 9.2 may contain a user-defined
# access list of that name. It cannot be carried over automatically: everything that references it
# (user_lists/xuser_lists of queues, hosts, parallel environments and the cluster configuration,
# acl/xacl of projects, resource quota sets) would silently resolve to the reserved list after the
# upgrade, and its members would become managers or operators. Renaming it here would additionally
# be ambiguous, because user names and access list names share one namespace and user names take
# precedence.
#
# In a backup of 9.2 or newer these lists ARE the reserved lists.
#
# @param $1 the backup directory (as saved by save_config.sh)
# @param $2 the version string of the backup
# @return 0 if there is no such access list, 1 after a message if there is one
CheckReservedAccessListNames()
{
   if IsSavedBefore92 "$2"; then
      :
   else
      return 0
   fi

   cra_found=""
   for cra_acl in manager operator; do
      if [ -f "$1/usersets/$cra_acl" ]; then
         cra_found="$cra_found \"$cra_acl\""
      fi
   done
   if [ -z "$cra_found" ]; then
      return 0
   fi

   echo ""
   $INFOTEXT "[CRITICAL] The saved configuration contains a user-defined access list"
   echo "named$cra_found (saved from version: $2)."
   echo ""
   $INFOTEXT "Beginning with version 9.2 the access list names \"manager\" and \"operator\""
   $INFOTEXT "are reserved: they hold the manager and operator lists of the cluster."
   echo ""
   $INFOTEXT "Rename the access list in the old cluster and adapt everything that"
   $INFOTEXT "references it (user_lists/xuser_lists of queues, hosts, parallel environments"
   $INFOTEXT "and the cluster configuration, acl/xacl of projects, resource quota sets),"
   $INFOTEXT "save the configuration again, then repeat the upgrade."
   AddCheckConfigError "Backup contains a user-defined access list named$cra_found - name is reserved since 9.2"
   return 1
}

## @brief Refuse a user-defined host group named @admin_hosts, @submit_hosts or @exec_hosts (CS-2438)
#
# Since 9.2 those three names are reserved: they hold the admin and submit host lists of the
# cluster, and @exec_hosts mirrors the execution host list. Loading such a group would silently
# hand a security-relevant list to whatever the administrator happened to put in it - every
# reference to the group (queue host lists, "qconf -mhgrp" nesting, resource quota scopes) keeps
# resolving, but now to the reserved group, and the qmaster adds itself to @admin_hosts on top.
#
# The names of host groups are compared without regard to case, as the qmaster does (CS-2763):
# @Admin_Hosts is @admin_hosts. The message shows the name as it was saved.
#
# In a backup of 9.2 or newer these host groups ARE the reserved groups.
#
# @param $1 the backup directory (as saved by save_config.sh)
# @param $2 the version string of the backup
# @return 0 if there is no such host group, 1 after a message if there is one
CheckReservedHostGroupNames()
{
   if IsSavedBefore92 "$2"; then
      :
   else
      return 0
   fi

   crh_found=""
   # a name with wildcard characters must not be expanded
   set -f
   for crh_hgrp in `ls -A -- "$1/hostgroups" 2>/dev/null`; do
      case "`echo "$crh_hgrp" | tr '[A-Z]' '[a-z]'`" in
         @admin_hosts|@submit_hosts|@exec_hosts)
            crh_found="$crh_found \"$crh_hgrp\""
            ;;
      esac
   done
   set +f
   if [ -z "$crh_found" ]; then
      return 0
   fi

   echo ""
   $INFOTEXT "[CRITICAL] The saved configuration contains a user-defined host group"
   echo "named$crh_found (saved from version: $2)."
   echo ""
   $INFOTEXT "Beginning with version 9.2 the host group names \"@admin_hosts\","
   $INFOTEXT "\"@submit_hosts\" and \"@exec_hosts\" are reserved: they hold the admin and"
   $INFOTEXT "submit host lists of the cluster, and @exec_hosts mirrors the execution host"
   $INFOTEXT "list. Upper and lower case letters are not distinguished in these names."
   echo ""
   $INFOTEXT "Rename the host group in the old cluster and adapt everything that"
   $INFOTEXT "references it (host lists of queues, nested host groups, resource quota"
   $INFOTEXT "scopes), save the configuration again, then repeat the upgrade."
   AddCheckConfigError "Backup contains a user-defined host group named$crh_found - name is reserved since 9.2"
   return 1
}

## @brief Refuse object names with wildcard expression characters (CS-2450)
#
# The primary name of a configuration object must not contain any of the characters that make up a
# wildcard expression - * ? [ ] & | ! ( ). Object names and the references pointing at them share
# one namespace, and wildcards are a legal means of *referencing* objects (resource quota scopes,
# "-q" queue patterns, "qsub -pe"), so an object whose name carries such a character cannot be
# addressed unambiguously - it resolves to different host/object sets depending on which code path
# does the resolution.
#
# Since 9.2 such a name is rejected when the object is added, so a backup taken from an older
# cluster may still contain one. Loading it would fail somewhere in the middle of the run with a
# message that does not explain the cause, leaving the new cluster half populated. Every offender
# is reported.
#
# Unlike the reserved names this is deliberately NOT gated on the saved version: a 9.2 cluster
# installed before that change can contain such names too.
#
# @param $1 the backup directory (as saved by save_config.sh)
# @param $2 the version string of the backup
# @return 0 if there is no such name, 1 after a message if there is one
CheckPatternObjectNames()
{
   cpo_found=""

   # An object name IS the file name in the backup (see DumpItemToFile() in
   # save_config.sh), and the characters searched for here are exactly the ones the
   # shell expands. Switch pathname expansion off for the whole scan so that no name
   # can ever be interpreted as a glob.
   set -f

   # "<directory written by save_config.sh>:<what the object is called for a human>"
   for cpo_entry in \
      hostgroups:"host group" \
      cqueues:"cluster queue" \
      pe:"parallel environment" \
      usersets:"access list" \
      users:"user" \
      projects:"project" \
      calendars:"calendar" \
      ckpt:"checkpointing interface" \
      resource_quotas:"resource quota set"
   do
      cpo_subdir=`expr "$cpo_entry" : '\([^:]*\)'`
      cpo_label=`expr "$cpo_entry" : '[^:]*:\(.*\)'`

      if [ ! -d "$1/$cpo_subdir" ]; then
         continue
      fi

      # An object name cannot contain whitespace - it is rejected on creation - so
      # splitting the listing on whitespace is safe here.
      for cpo_name in `ls -A -- "$1/$cpo_subdir" 2>/dev/null | grep '[][*?&|!()]'`; do
         if [ -z "$cpo_found" ]; then
            echo ""
            $INFOTEXT "[CRITICAL] The saved configuration contains object names with wildcard"
            echo "expression characters (saved from version: $2):"
            echo ""
            cpo_found="$cpo_label \"$cpo_name\""
         else
            cpo_found="$cpo_found, $cpo_label \"$cpo_name\""
         fi
         echo "   $cpo_label \"$cpo_name\""
      done
   done

   set +f

   if [ -z "$cpo_found" ]; then
      return 0
   fi

   echo ""
   $INFOTEXT "Beginning with version 9.2 the characters * ? [ ] & | ! ( ) are not allowed in"
   $INFOTEXT "the name of a configuration object. They are reserved for referencing objects:"
   $INFOTEXT "resource quota scopes, \"-q\" queue patterns and \"qsub -pe\" keep accepting"
   $INFOTEXT "wildcards, so a name containing one of them cannot be addressed unambiguously"
   $INFOTEXT "and does not resolve consistently."
   echo ""
   $INFOTEXT "Rename the objects listed above in the old cluster and adapt everything that"
   $INFOTEXT "references them, save the configuration again, then repeat the upgrade."
   AddCheckConfigError "Backup contains object names with wildcard expression characters: $cpo_found"
   return 1
}

## @brief Refuse names of cluster queues with more than 252 characters (CS-2677)
#
# Since 9.2 a cluster queue owns the host group "@@<queue>", whose name has to fit the length of a
# spool file name, so the name of a queue is limited to 252 bytes (MAX_CQUEUE_NAME). The qmaster
# refuses a longer one when the queue is loaded.
#
# @param $1 the backup directory (as saved by save_config.sh)
# @return 0 if there is no such queue, 1 after a message if there is one
CheckQueueNameLength()
{
   if [ ! -d "$1/cqueues" ]; then
      return 0
   fi
   # the limit counts bytes, not characters
   cqn_found=`ls -A -- "$1/cqueues" 2>/dev/null | LC_ALL=C awk 'length($0) > 252'`
   if [ -z "$cqn_found" ]; then
      return 0
   fi

   echo ""
   $INFOTEXT "[CRITICAL] The saved configuration contains cluster queues with a name of more than"
   $INFOTEXT "252 characters:"
   echo ""
   echo "$cqn_found" | sed 's/^/   /'
   echo ""
   $INFOTEXT "Beginning with version 9.2 the name of a cluster queue is limited to 252"
   $INFOTEXT "characters. Rename these queues in the old cluster and adapt everything that"
   $INFOTEXT "references them, save the configuration again, then repeat the upgrade."
   AddCheckConfigError "Backup contains cluster queue names with more than 252 characters"
   return 1
}

## @brief The value of a configuration attribute as it took effect up to 9.1 (CS-2568, CS-3252)
#
# Up to 9.1 a tab ended the value of the attributes that take the rest of the line, and the
# words after it had no effect. This prints the value up to the first tab, without the white
# space around it, and logs what the tab cut off unless asked to be quiet.
#
# @param $1 the configuration file
# @param $2 the attribute name
# @param $3 "quiet" to log nothing
# @return 0; prints the value, empty when the attribute is missing
ConfValueBeforeTab() {
   cvt_file="${1:?Missing configuration file}"
   cvt_attr="${2:?Missing attribute name}"
   cvt_quiet="$3"
   cvt_tab=$(printf '\t')

   cvt_line=$(grep "^${cvt_attr}[ ${cvt_tab}]" "$cvt_file" 2>/dev/null | head -1)
   # the value after the name and the white space behind it
   cvt_all=$(echo "$cvt_line" | sed -e "s/^${cvt_attr}[ ${cvt_tab}]*//")
   cvt_value=$(echo "$cvt_all" | cut -f 1 | sed -e 's/[ ]*$//')
   cvt_rest=$(echo "$cvt_all" | cut -s -f 2- | sed -e "s/^[ ${cvt_tab}]*//" -e "s/[ ${cvt_tab}]*$//")
   if [ -n "$cvt_rest" ] && [ "$cvt_quiet" != quiet ]; then
      LogIt "W" "$cvt_attr: \"$cvt_rest\" after a tab had no effect up to 9.1 and is not taken over"
   fi
   echo "$cvt_value"
   return 0
}

## @brief Can a value of jsv_url become the url of jsv_params (CS-2568)?
#
# jsv_params separates its entries by commas and blanks, so a url with a blank, a tab or a comma
# cannot be taken over.
#
# @param $1 the value of jsv_url, may be empty
# @return 0 if it can be taken over, 1 if not
IsJsvUrlUsable()
{
   iju_tab=`printf '\t'`
   case "$1" in
      *" "*|*"$iju_tab"*|*,*)
         return 1
         ;;
   esac
   return 0
}

## @brief Refuse a server JSV whose url cannot become the url of jsv_params (CS-2568)
#
# A configuration of 9.2 or newer has no jsv_url and passes.
#
# @param $1 the backup directory (as saved by save_config.sh)
# @return 0 if the url can be taken over, 1 after a message if not
CheckJsvUrl()
{
   if [ ! -f "$1/configurations/global" ]; then
      return 0
   fi
   cju_url=`ConfValueBeforeTab "$1/configurations/global" jsv_url quiet`
   if IsJsvUrlUsable "$cju_url"; then
      return 0
   fi

   echo ""
   $INFOTEXT "[CRITICAL] The jsv_url of the saved global configuration contains a blank or a comma:"
   echo ""
   echo "   $cju_url"
   echo ""
   $INFOTEXT "Beginning with version 9.2 the url is part of jsv_params, which does not allow"
   $INFOTEXT "these characters. Move the JSV script to a path without blanks and commas, set"
   $INFOTEXT "jsv_url to that path in the old cluster, save the configuration again, then"
   $INFOTEXT "repeat the upgrade."
   AddCheckConfigError "Backup contains jsv_url \"$cju_url\" with a blank or a comma"
   return 1
}

## @brief Refuse a saved configuration that cannot be carried over to this version (CS-3802)
#
# Runs all checks, so that everything that has to be changed in the old cluster is reported at once.
# Nothing is changed. The version has to be the one of the saved cluster: upgrade_config.sh writes
# the new version into the backup, after that the reserved names cannot be told from user-defined ones.
#
# @param $1 the backup directory (as saved by save_config.sh)
# @param $2 the version string of the backup, the content of its file version
# @return 0 if the configuration can be carried over, 1 after a message if not; the reasons are in
#         CHECK_CONFIG_ERROR then
CheckSavedConfiguration()
{
   CHECK_CONFIG_ERROR=""

   CheckReservedAccessListNames "$1" "$2"
   CheckReservedHostGroupNames "$1" "$2"
   CheckPatternObjectNames "$1" "$2"
   CheckQueueNameLength "$1"
   CheckJsvUrl "$1"

   if [ -z "$CHECK_CONFIG_ERROR" ]; then
      return 0
   fi
   echo ""
   $INFOTEXT "Nothing has been changed. The upgrade is aborted."
   return 1
}
