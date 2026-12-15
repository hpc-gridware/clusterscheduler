#!/bin/sh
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

INFOTEXT="echo"

if [ -z "$SGE_ROOT" ] || [ -z "$SGE_CELL" ]; then
   $INFOTEXT "Set your SGE_ROOT, SGE_CELL first!"
   exit 1
fi
cd "$SGE_ROOT" || exit

ROOTDIR=$SGE_ROOT
ARCH=$("$ROOTDIR"/util/arch)
QCONF=$ROOTDIR/bin/$ARCH/qconf
QCONF_NAME="qconf"
QMASTER_NAME="qmaster"
PRODUCT_SHORTCUT="sge"

HOST=$("$ROOTDIR"/utilbin/"$ARCH"/gethostname -aname)

# arch_variables defines Translate (used by ExecuteAsAdmin's error path);
# without it any failure inside ExecuteAsAdmin would log "Translate: not
# found" instead of the intended message (CS-2370).
. "$ROOTDIR"/util/arch_variables
. "$ROOTDIR"/util/install_modules/inst_common.sh
BasicSettings
# Switch $INFOTEXT from the bare "echo" set by BasicSettings to the real
# infotext binary; otherwise option flags like "-log" are printed literally
# and "%s" format placeholders are never expanded (CS-2370).
SetUpInfoText
GetAdminUser

###############################################################################
# Helper functions
###############################################################################

Usage()
{
   myname=$(basename "$0")
   $INFOTEXT "Usage: $myname <dir> <log_file> <date>\n" \
             "         [-admin_mail <value>]\n" \
             "         [-gid_range <integer_range_value>]\n" \
             "         [-help]\n" \
             "         [-execd_spool_dir <value>]\n" \
             "         [-mode upgrade|copy]\n" \
             "         [-log I|W|C]\n" \
             "         [-newijs true|false]\n" \
             "\n" \
             "   date      timestamp to be used by this script\n" \
             "   dir       location of copy of the cluster configuration backup\n" \
             "   log_file  log_file to store the log messages\n" \
             "\n"
}

EXIT() {
   exit "$1"
}

# All logging is done by this functions
LogIt()
{
   urgency="${1:?Urgency is required [I,W,C]}"
   message="${2:?Message is required}"

   #log file contains all messages
   echo "${urgency} $message" >> "$LOG_FILE_NAME"

   #log when urgency and level is meet
   case "${urgency}${LOGGER_LEVEL}" in
      CC|CW|CI)
         $INFOTEXT "[CRITICAL] $message"
      ;;
      WW|WI)
         $INFOTEXT "[WARNING] $message"
      ;;
      II)
         $INFOTEXT "[INFO] $message"
      ;;
   esac
}

## @brief Report the attributes of a configuration whose value contains a tab (CS-3252)
#
# Up to 9.1 a tab ended the value of the attributes that take the rest of the line, e.g.
# qmaster_params, execd_params, reporting_params or prolog, and the words after it were
# dropped without a message. Since 9.2 a tab separates like a blank, so those words take
# effect once the configuration is loaded. Nothing is changed; each such attribute is logged.
# A backup written by save_config shows the values the qmaster kept, so normally only a
# file that was edited by hand still contains a tab.
#
# @param $1 a global or local configuration file
# @return 0
ReportTabsInConfiguration() {
   rtc_file="${1:?Missing configuration file}"
   rtc_obj=$(basename "$rtc_file")
   rtc_tab=$(printf '\t')
   rtc_ws="[ ${rtc_tab}]"
   rtc_word="[^ ${rtc_tab}]"

   for rtc_attr in user_lists xuser_lists projects xprojects prolog epilog starter_method suspend_method \
                   resume_method terminate_method qmaster_params execd_params reporting_params jsv_params \
                   qlogin_command rlogin_command rsh_command jsv_url jsv_allowed_mod gdi_request_limits \
                   qlogin_daemon rlogin_daemon rsh_daemon additional_jvm_args; do
      # the name, white space, and a value with a tab between two of its words
      if grep "^${rtc_attr}${rtc_ws}${rtc_ws}*${rtc_word}.*${rtc_tab}${rtc_ws}*${rtc_word}" "$rtc_file" \
            >/dev/null 2>&1; then
         rtc_msg="Configuration $rtc_obj: $rtc_attr contains a tab. Up to 9.1 the words after it had no effect,"
         LogIt "W" "$rtc_msg since 9.2 a tab separates like a blank and they take effect"
      fi
   done
   return 0
}

## @brief The jsv_threshold value of qmaster_params as the milliseconds the qmaster used
#
# Up to 9.1 the qmaster read jsv_threshold with its general number parser, which also took
# a time h:m:s (seconds summed up), a unit suffix k, K, m, M, g, G, an octal or hexadecimal
# number, true (1), false (0) and INFINITY. A value it could not read was 0, a plain number
# above 2147483647 was cut down to it, and a negative number as well as any other result
# beyond 2147483647 turned into a negative threshold, which the qmaster replaced by the
# default 5000. Since 9.2 the threshold
# of jsv_params is a plain decimal number of milliseconds (CS-1701), so the value that took
# effect is written as such. A notation this function does not know is reported and written
# as 0, which is what the parser made of a value it could not read.
#
# @param $1 the value after "jsv_threshold=", may be empty
# @return 0; prints the milliseconds
JsvThresholdToMilliseconds() {
   jtm_value="$1"
   jtm_ms=""

   case "$jtm_value" in
      '')
         jtm_ms=0
         ;;
      [Tt][Rr][Uu][Ee])
         jtm_ms=1
         ;;
      [Ff][Aa][Ll][Ss][Ee])
         jtm_ms=0
         ;;
      [Ii][Nn][Ff][Ii][Nn][Ii][Tt][Yy])
         jtm_ms=5000
         ;;
      -*)
         # strtod() read the negative number, the conversion to unsigned wrapped it around,
         # and the qmaster saw a negative threshold, which it replaced by 5000
         jtm_abs="${jtm_value#-}"
         case "$jtm_abs" in
            *[!0-9.kKmMgG]*|*[kKmMgG]*[0-9.kKmMgG]*|.|'') ;;
            *)
               # without a unit the fraction was cut off first, so -0.5 was 0
               case "$jtm_abs" in
                  *[kKmMgG]) jtm_int="$jtm_abs" ;;
                  *) jtm_int="${jtm_abs%%.*}" ;;
               esac
               case "$jtm_int" in
                  *[1-9]*)
                     LogIt "I" "jsv_threshold=$jtm_value was negative, the qmaster used the default 5000"
                     jtm_ms=5000
                     ;;
                  *) jtm_ms=0 ;;
               esac
               ;;
         esac
         ;;
      *:*:*)
         jtm_h="${jtm_value%%:*}"
         jtm_rest="${jtm_value#*:}"
         jtm_m="${jtm_rest%%:*}"
         jtm_s="${jtm_rest#*:}"
         case "$jtm_h$jtm_m$jtm_s" in
            ''|*[!0-9]*) ;;
            *)
               [ -z "$jtm_h" ] && jtm_h=0
               [ -z "$jtm_m" ] && jtm_m=0
               [ -z "$jtm_s" ] && jtm_s=0
               jtm_ms=$(( (jtm_h * 3600) + (jtm_m * 60) + jtm_s ))
               ;;
         esac
         ;;
      0[xX]*|0)
         case "${jtm_value#0[xX]}" in
            ''|*[!0-9a-fA-F]*) [ "$jtm_value" = 0 ] && jtm_ms=0 ;;
            *) jtm_ms=$(printf '%d' "$jtm_value") ;;
         esac
         ;;
      0*)
         case "$jtm_value" in
            *[!0-7]*) ;;
            *) jtm_ms=$(printf '%d' "$jtm_value") ;;
         esac
         ;;
      *[!0-9kKmMgG]*|*[kKmMgG]*[0-9kKmMgG]*)
         ;;
      *)
         jtm_digits="${jtm_value%[kKmMgG]}"
         case "$jtm_value" in
            *k) jtm_mult=1000 ;;
            *K) jtm_mult=1024 ;;
            *m) jtm_mult=1000000 ;;
            *M) jtm_mult=1048576 ;;
            *g) jtm_mult=1000000000 ;;
            *G) jtm_mult=1073741824 ;;
            *) jtm_mult=1 ;;
         esac
         # a plain number above 2147483647 was cut down to it, with a unit it overflowed
         if [ ${#jtm_digits} -gt 10 ]; then
            jtm_ms=2147483647
         else
            jtm_ms=$(( jtm_digits * jtm_mult ))
            [ "$jtm_mult" -eq 1 ] && [ "$jtm_ms" -gt 2147483647 ] && jtm_ms=2147483647
         fi
         ;;
   esac

   if [ -z "$jtm_ms" ]; then
      LogIt "W" "jsv_threshold=$jtm_value cannot be converted to milliseconds, writing threshold=0"
      jtm_ms=0
   elif [ "$jtm_ms" -gt 2147483647 ]; then
      jtm_ms=5000
   fi
   echo "$jtm_ms"
   return 0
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

## @brief The jsv_url attribute as the url of jsv_params (CS-2568)
#
# The url keeps its syntax [script:][user@]path. jsv_params separates its entries by commas
# and blanks, so a url with a blank, a tab or a comma cannot be taken over. Such a url makes
# the upgrade fail with a message that says what to do, before anything is changed, because
# switching the server JSV off without being asked is no option. A path with a blank never
# worked: the JSV is started with "sh -c <path>", which split it. A path with a comma did work
# before 9.2.
#
# @param $1 the value of jsv_url, may be empty when the attribute is missing
# @param $2 the configuration object, for the message
# @return 0 and prints the url for jsv_params, or 1 when the url cannot be taken over
JsvUrlToJsvParams() {
   jup_value="$1"
   jup_obj="${2:-global}"
   jup_tab=$(printf '\t')

   case "$jup_value" in
      ''|[Nn][Oo][Nn][Ee])
         jup_value=NONE
         ;;
      *" "*|*"$jup_tab"*|*,*)
         jup_msg="Configuration $jup_obj: jsv_url \"$jup_value\" contains a blank or a comma, which 9.2 does not"
         jup_msg="$jup_msg allow in the url of jsv_params. Move the JSV script to a path without blanks and commas,"
         LogIt "C" "$jup_msg set jsv_url to that path in the old cluster, save its configuration and repeat the upgrade"
         return 1
         ;;
   esac
   echo "$jup_value"
   return 0
}

## @brief The jsv_allowed_mod attribute as the allowed_mod of jsv_params (CS-2568)
#
# The switches were separated by commas or blanks; in jsv_params they are separated by ";",
# because jsv_params itself is separated by commas. A missing attribute is the default list,
# none stays NONE.
#
# @param $1 the value of jsv_allowed_mod, may be empty when the attribute is missing
# @return 0; prints the allowed switches for jsv_params
JsvAllowedModToJsvParams() {
   jap_value="$1"

   case "$jap_value" in
      '')
         echo "ac;h;i;e;o;j;M;N;p;w"
         ;;
      [Nn][Oo][Nn][Ee])
         echo "NONE"
         ;;
      *)
         echo "$jap_value" | tr -s ' \t,' ';;;' | sed -e 's/^;//' -e 's/;$//'
         ;;
   esac
   return 0
}

## @brief Move the JSV settings of qmaster_params into jsv_params (CS-2568)
#
# Up to 9.1 the JSV timeout and threshold were the tokens jsv_timeout and jsv_threshold of
# qmaster_params. Since 9.2 they are the keys timeout and threshold of jsv_params, and the
# tokens have no effect in qmaster_params any more. This takes their values over, or the
# built-in defaults when a token is not there, writes them explicitly into jsv_params and
# removes both tokens from qmaster_params. The token names are matched without regard to
# case, like the qmaster did. jsv_threshold is converted to the plain number of
# milliseconds that took effect, see JsvThresholdToMilliseconds(); without a value it meant
# 0, "log every job". jsv_timeout is read by the same parser as before and is taken over
# as written; without a value it was refused in favour of the default and becomes 10.
# The remaining tokens are joined with a comma, and qmaster_params becomes NONE when none
# remain. The attributes jsv_url and jsv_allowed_mod, which are the keys url and allowed_mod
# of jsv_params since 9.2 as well, are taken over and removed, see JsvUrlToJsvParams() and
# JsvAllowedModToJsvParams(). A former jsv_params value is replaced: it had no effect before 9.2.
#
# @param $1 the global configuration file
# @return 0, or 1 when jsv_url cannot be taken over (see JsvUrlToJsvParams())
MoveJsvSettingsToJsvParams() {
   mjs_file="${1:?Missing global configuration file}"

   # first, so that nothing is changed when the url cannot be taken over
   mjs_url=$(JsvUrlToJsvParams "$(ConfValueBeforeTab "${mjs_file}" 'jsv_url')" "$(basename "$mjs_file")") || return 1

   mjs_timeout=10
   mjs_threshold=5000
   mjs_qmaster_params=$(GetAttrValue "${mjs_file}" 'qmaster_params')
   mjs_new_qmaster_params=""
   mjs_removed=false

   # split at the PARAMS_DELIMITER of the product, without pathname expansion of the tokens
   mjs_saved_ifs=$IFS
   IFS=', '
   set -f
   for mjs_token in $mjs_qmaster_params; do
      [ -z "$mjs_token" ] && continue
      mjs_name=$(echo "${mjs_token%%=*}" | tr '[:upper:]' '[:lower:]')
      mjs_value=""
      case "$mjs_token" in
         *=*) mjs_value="${mjs_token#*=}" ;;
      esac
      case "$mjs_name" in
         jsv_timeout)
            [ -n "$mjs_value" ] && mjs_timeout="$mjs_value"
            mjs_removed=true
            ;;
         jsv_threshold)
            mjs_threshold=$(JsvThresholdToMilliseconds "$mjs_value")
            mjs_removed=true
            ;;
         *)
            if [ -z "$mjs_new_qmaster_params" ]; then
               mjs_new_qmaster_params="$mjs_token"
            else
               mjs_new_qmaster_params="$mjs_new_qmaster_params,$mjs_token"
            fi
            ;;
      esac
   done
   set +f
   IFS=$mjs_saved_ifs

   if [ "$mjs_removed" = true ]; then
      [ -z "$mjs_new_qmaster_params" ] && mjs_new_qmaster_params="NONE"
      ReplaceOrAddLine "${mjs_file}" '^qmaster_params.*' "qmaster_params $mjs_new_qmaster_params"
      LogIt "I" "Removed jsv_timeout and jsv_threshold from qmaster_params: $mjs_new_qmaster_params"
   fi

   mjs_allowed_mod=$(JsvAllowedModToJsvParams "$(ConfValueBeforeTab "${mjs_file}" 'jsv_allowed_mod')")
   RemoveLineWithMatch "${mjs_file}" '^jsv_url[[:space:]]' ""
   RemoveLineWithMatch "${mjs_file}" '^jsv_allowed_mod[[:space:]]' ""

   mjs_old_jsv_params=$(GetAttrValue "${mjs_file}" 'jsv_params')
   if [ -n "$mjs_old_jsv_params" ] && [ "$mjs_old_jsv_params" != "NONE" ] && [ "$mjs_old_jsv_params" != "none" ]; then
      LogIt "W" "Replacing jsv_params $mjs_old_jsv_params, which had no effect before 9.2"
   fi
   mjs_jsv_params="url=$mjs_url,allowed_mod=$mjs_allowed_mod,timeout=$mjs_timeout,threshold=$mjs_threshold"
   ReplaceOrAddLine "${mjs_file}" '^jsv_params.*' "jsv_params $mjs_jsv_params"
   LogIt "I" "Set jsv_params $mjs_jsv_params, removed jsv_url and jsv_allowed_mod"

   return 0
}

## @brief Remove the attributes of the AFS support from a configuration (CS-3326)
#
# set_token_cmd, pag_cmd and token_extend_time were removed together with the AFS support in 9.2;
# the 9.2 qmaster refuses a configuration that sets them. They are dropped from a global or local
# configuration, and a command that was configured is named in a warning, because the jobs no
# longer get an AFS token.
#
# @param $1 a global or local configuration file
# @return 0
RemoveAfsAttributes() {
   raa_file="${1:?Missing configuration file}"

   for raa_attr in set_token_cmd pag_cmd token_extend_time; do
      if grep "^${raa_attr}[[:space:]]" "$raa_file" >/dev/null 2>&1; then
         raa_value=$(ConfValueBeforeTab "$raa_file" "$raa_attr" quiet)
         case "$raa_attr:$raa_value" in
            token_extend_time:*|*:[Nn][Oo][Nn][Ee]|*:)
               LogIt "I" "Removed $raa_attr from $(basename "$raa_file"), the AFS support was removed in 9.2"
               ;;
            *)
               LogIt "W" "Removed $raa_attr $raa_value from $(basename "$raa_file"), the AFS support was removed in 9.2"
               ;;
         esac
         RemoveLineWithMatch "$raa_file" "^${raa_attr}[[:space:]]" ""
      fi
   done
   return 0
}

###################################################################################################
# Version comparison functions
###################################################################################################

## @brief Extract product name from version string
VersionString2Product() {
   version_string="${1:?Missing version string}"

   product=$(echo "$version_string" | sed -n 's/\([a-zA-Z]*\) \([0-9.]*\)\(.*\)/\1/p')
   echo "$product"
}

## @brief Extract version number from version string
VersionString2VersionNumber() {
   version_string="${1:?Missing version string}"

   version_number=$(echo "$version_string" | sed -n 's/\([a-zA-Z]*\) \([0-9.]*\)\(.*\)/\2/p')
   echo "$version_number"
}

## @brief Extract suffix from version string
VersionString2Suffix() {
   version_string="${1:?Missing version string}"

   suffix=$(echo "$version_string" | sed -n 's/\([a-zA-Z]*\) \([0-9.]*\)\(.*\)/\3/p')
   echo "$suffix"
}

## @brief Get value from upgrade table at given coordinates
TableCoordinates2Value() {
   table_name="${1:?Missing table name parameter}"
   line="${2:?Missing line parameter}"
   column="${3:?Missing column parameter}"

   # Normalize table name
   table_name=$(echo "$table_name" | tr '[:upper:]' '[:lower:]')
   if [ "$table_name" = "ocs" ]; then
      table_name="gcs"
   fi

   # Get field from table
   filename="$SGE_ROOT/util/upgrade_modules/upgrade_table_${table_name}.csv"
   field=$(grep -v '^#' "$filename" | sed -n "${line}p"  | cut -d";" -f "$column")
   echo "$field"
}

## @brief Get field from upgrade table for given version string
Table2Field() {
   table_name="${1:?Missing table name parameter}"
   version_string="${2:?Missing version string}"
   column="${3:?Missing column parameter}"

   version_number=$(VersionString2VersionNumber "$version_string")

   field=0
   do_loop="true"
   i=1
   while [ $do_loop = "true" ]; do
      version_name=$(TableCoordinates2Value "$table_name" "$i" 1)

      if [ -z "$version_name" ]; then
         do_loop="false"
         continue
      else
         table_version_number=$(VersionString2VersionNumber "$version_name")
         if [ "$version_number" = "$table_version_number" ]; then
            if [ "$column" -eq 0 ]; then
               # return the line number for column 0
               field=$i
            else
               field=$(TableCoordinates2Value "$table_name" "$i" "$column")
            fi
            do_loop="false"
         else
            i=$(($i + 1))
         fi
      fi
   done

   echo "$field"
}

## @brief Get version integer from upgrade table for given version string
Table2VersionInteger() {
   table_name="${1:?Missing table name parameter}"
   version_string="${2:?Missing version string}"

   version_integer=$(Table2Field "$table_name" "$version_string" 2)
   echo "$version_integer"
}

## @brief Get line number from upgrade table for given version string
Table2LineNumber() {
   table_name="${1:?Missing table name parameter}"
   version_string="${2:?Missing version string}"

   line_number=$(Table2Field "$table_name" "$version_string" 0)
   echo "$line_number"
}

## @brief Determine if an upgrade or downgrade is necessary
#
# @param[in] $1   current_version: current version string, e.g. "GCS 9.1.0alpha1"
# @param[in] $2   target_version: target version string
# @param[in] $3   value_type_to_return:
#                    0=return upgrade/downgrade code,
#                    1=return next version string
# @return   0 if both versions are equal
#           1 if an upgrade is necessary
#           2 if a downgrade is necessary
#          10 if products do not match
#          11 if current version is unknown
#          12 if target version is unknown
#
VersionString2Next() {
   current_version="${1:?Missing current version string}"
   target_version="${2:?Missing target version string}"
   value_type_to_return="${3:?Missing value type}"

   # Find current version details
   current_product=$(VersionString2Product "$current_version")
   current_integer=$(Table2VersionInteger "$current_product" "$current_version")
   current_line_number=$(Table2LineNumber "$current_product" "$current_version")

   # Find target version details
   target_product=$(VersionString2Product "$target_version")
   target_integer=$(Table2VersionInteger "$target_product" "$target_version")

   # Initialize return values with defaults
   next_version=0
   next_version_integer=0
   do_upgrade_downgrade_ret=0

   # Find product mismatch
   if [ "$current_product" != "$target_product" ]; then
      if [ "$current_product" = "OCS" ] && [ "$target_product" = "GCS" ]; then
         # Transition from OCS to GCS detected
         :
      else
         # Cannot upgrade/downgrade between different products
         do_upgrade_downgrade_ret=10
      fi
   fi

   # Find unknown product versions or skip if already an error
   if [ $do_upgrade_downgrade_ret -eq 0 ]; then
      if [ -z "$current_integer" ] || [ "$current_integer" -eq 0 ]; then
         # Current version not found in the list of known versions
         do_upgrade_downgrade_ret=11
      fi
      if [ -z "$target_integer" ] || [ "$target_integer" -eq 0 ]; then
         # Target version not found in the list of known versions
         do_upgrade_downgrade_ret=12
      fi
   fi

   # Determine upgrade or downgrade or no action or skip if already an error
   if [ $do_upgrade_downgrade_ret -eq 0 ]; then
      current_int=$(($current_integer + 0))
      target_int=$(($target_integer + 0))
      if [ $current_int -lt $target_int ]; then
         # Performing upgrade from '$current_version' to next version '$next_version'
         do_upgrade_downgrade_ret=1
         line_number=$(($current_line_number + 1))
         next_version=$(TableCoordinates2Value "$current_product" "$line_number" 1)
         next_version_integer=$(TableCoordinates2Value "$current_product" "$line_number" 2)
      elif [ $current_int -gt $target_int ]; then
         # Performing upgrade from '$current_version' to previous version '$next_version'
         do_upgrade_downgrade_ret=2
         line_number=$(($current_line_number - 1))
         next_version=$(TableCoordinates2Value "$current_product" "$line_number" 1)
         next_version_integer=$(TableCoordinates2Value "$current_product" "$line_number" 2)
      else
         do_upgrade_downgrade_ret=0
      fi
   fi

   if [ "$value_type_to_return" -eq 0 ]; then
      return "$do_upgrade_downgrade_ret"
   elif [ "$value_type_to_return" -eq 1 ]; then
      echo "$next_version"
      return "$do_upgrade_downgrade_ret"
   else
      echo "$next_version_integer"
      return "$do_upgrade_downgrade_ret"
   fi
}

## @brief Run the upgrade or downgrade function of the next version step
#
# The function of a step is named UpOrDowngradeTo<version integer> after the version the step
# leads to. A step without such a function changes nothing in the backup.
#
# @param $1 current version string, e.g. "GCS 9.1.0"
# @param $2 target version string
# @param $3 1 for an upgrade, 0 for a downgrade
# @param $4 directory of the backup that is changed
# @return 0 on success, 1 if the function of the step failed
TriggerUpOrDowngradeFunc() {
   current_version="${1:?Missing current version string}"
   target_version="${2:?Missing target version string}"
   do_upgrade="${3:?Missing upgrade/downgrade parameter}"
   step_dir="${4:?Missing working dir parameter}"

   next_version=$(VersionString2Next "$current_version" "$target_version" 1)
   next_version_integer=$(VersionString2Next "$current_version" "$target_version" 2)
   function_name="UpOrDowngradeTo${next_version_integer}"
   if type "$function_name" >/dev/null 2>&1; then
      LogIt "I" "Starting $function_name to change '$current_version' to '$next_version'."
      if $function_name "$do_upgrade" "$step_dir"; then
         echo "$next_version" > "${step_dir}/version"
      else
         LogIt "C" "Upgrade step failed in function '$function_name'."
         return 1
      fi
   else
      LogIt "I" "No function '$function_name' found for change from '$current_version' to '$next_version'."
   fi
}

## @brief Perform one version step from the current version towards the target version
#
# Exits the script if no step leads from the current to the target version.
#
# @param $1 current version string
# @param $2 target version string
# @param $3 directory of the backup that is changed
# @return 0 after a step, 99 if the current version is the target version already (both have the
#         same version number, e.g. "GCS 9.2.0" and "GCS 9.2.0prealpha (141226-2125)"),
#         1 if the step failed
TriggerUpOrDowngradeStep() {
   current_version="${1:?Missing current version string}"
   target_version="${2:?Missing target version string}"
   step_dir="${3:?Missing working dir parameter}"

   VersionString2Next "$current_version" "$target_version" 0
   do_upgrade_downgrade_ret=$?
   if [ $do_upgrade_downgrade_ret -eq 0 ]; then
      LogIt "I" "Final target version '$target_version' reached."
      return 99
   elif [ $do_upgrade_downgrade_ret -eq 1 ]; then
      TriggerUpOrDowngradeFunc "$current_version" "$target_version" 1 "$step_dir"
      return $?
   elif [ $do_upgrade_downgrade_ret -eq 2 ]; then
      TriggerUpOrDowngradeFunc "$current_version" "$target_version" 0 "$step_dir"
      return $?
   else
      LogIt "C" "No upgrade step available from '$current_version' to version '$target_version'."
      EXIT 1
   fi
}

## @brief Change a backup from its version to the target version
#
# Performs one version step after the other until the target version is reached, then the
# general step, which runs for every change of version and also for a backup of the target
# version itself (CS-3551). The version strings of a backup and of the installed product
# usually differ in their suffix even for the same version, so the end is normally reached
# through result 99 of TriggerUpOrDowngradeStep, not through the loop condition.
#
# @param $1 version string of the backup
# @param $2 target version string
# @param $3 directory of the backup that is changed
# @return 0 on success, not 0 if a step failed
TriggerUpOrDowngrade() {
   current_version="${1:?Missing current version string}"
   target_version="${2:?Missing target version string}"
   working_dir="${3:?Missing working dir parameter}"

   while [ "$target_version" != "$current_version" ]; do
      next_version=$(VersionString2Next "$current_version" "$target_version" 1)
      TriggerUpOrDowngradeStep "$current_version" "$target_version" "$working_dir"
      result=$?
      if [ $result -eq 99 ]; then
         break
      elif [ $result -ne 0 ]; then
         return $result
      fi
      current_version="$next_version"
   done
   UpOrDowngradeGeneral "$working_dir"
   return $?
}

###################################################################################################
# Upgrade/Downgrade functions
###################################################################################################

## @brief General upgrade/downgrade tasks to be performed for all version changes
#
# Applies the choices of the installer that are given as options: -newijs true sets the builtin
# interactive job support globally and removes the local IJS settings, -mode copy moves the
# local execd spool directories to directories of the new cluster, -execd_spool_dir, -gid_range
# and -admin_mail replace the global values. Removes the dynamic attributes of the execution
# hosts, which cannot be loaded, and adds max_advance_reservations if the global configuration
# has none; an existing value is the administrator's and is kept. Attributes are matched by
# their name at the start of a line, so that e.g. a complex_values with num_processors=4 is
# not taken for processors.
#
# @param $1 directory of the backup that is changed
# @return 0
UpOrDowngradeGeneral()
{
   general_dir="${1:?Missing working dir parameter}"

   LogIt "I" "Performing general tasks"

   # EXECUTION HOST CONFIG
   # files contain attributes that cannot be set during upgrade.
   # These attributes are dynamic and get their values from the execution daemon at runtime.
   for file in "$general_dir/execution/"*; do
      [ -f "$file" ] || continue
      RemoveLineWithMatch "${file}" '^load_values[[:space:]].*' ""
      RemoveLineWithMatch "${file}" '^processors[[:space:]].*' ""
   done

   # CONFIGURATION OBJECTS
   for file in "$general_dir/configurations/"*; do
      [ -f "$file" ] || continue
      obj_name=$(basename "$file")

      if [ "$obj_name" = "global" ]; then
         # Enable interactive job support (builtin)
         if [ "$newIJS" = true ]; then
            ReplaceOrAddLine "${file}" '^qlogin_command[[:space:]].*' "qlogin_command builtin"
            ReplaceOrAddLine "${file}" '^qlogin_daemon[[:space:]].*'  "qlogin_daemon builtin"
            ReplaceOrAddLine "${file}" '^rlogin_command[[:space:]].*' "rlogin_command builtin"
            ReplaceOrAddLine "${file}" '^rlogin_daemon[[:space:]].*'  "rlogin_daemon builtin"
            ReplaceOrAddLine "${file}" '^rsh_command[[:space:]].*'    "rsh_command builtin"
            ReplaceOrAddLine "${file}" '^rsh_daemon[[:space:]].*'     "rsh_daemon builtin"
         fi

         # Set new execd spool dir if provided
         if [ -n "$EXECD_SPOOL_DIR" ]; then
            ReplaceOrAddLine "${file}" '^execd_spool_dir[[:space:]].*' "execd_spool_dir $EXECD_SPOOL_DIR"
         fi

         # Set gid_range if provided
         if [ -n "$GID_RANGE" ]; then
            ReplaceOrAddLine "${file}" '^gid_range[[:space:]].*' "gid_range $GID_RANGE"
         fi

         # Set administrator_mail if provided
         if [ -n "$ADMIN_MAIL" ]; then
            ReplaceOrAddLine "${file}" '^administrator_mail[[:space:]].*' "administrator_mail $ADMIN_MAIL"
         fi

         # A global configuration without the attribute gets the default
         if [ -z "$(GetAttrValue "${file}" 'max_advance_reservations')" ]; then
            ReplaceOrAddLine "${file}" '^max_advance_reservations[[:space:]].*' "max_advance_reservations 0"
         fi
      else
         # Remove local settings for interactive job support
         if [ "$newIJS" = true ]; then
            RemoveLineWithMatch "${file}" '^qlogin_command[[:space:]].*' ""
            RemoveLineWithMatch "${file}" '^qlogin_daemon[[:space:]].*' ""
            RemoveLineWithMatch "${file}" '^rlogin_command[[:space:]].*' ""
            RemoveLineWithMatch "${file}" '^rlogin_daemon[[:space:]].*' ""
            RemoveLineWithMatch "${file}" '^rsh_command[[:space:]].*' ""
            RemoveLineWithMatch "${file}" '^rsh_daemon[[:space:]].*' ""
         fi

         # Change local execd-spool dirs to unique names in the new cluster
         if [ "$mode" = copy ]; then
            local_dir=$(grep '^execd_spool_dir[[:space:]]' "$file" 2>/dev/null | awk '{print $2}')
            if [ -n "$local_dir" ]; then
               local_dir=$(dirname "$local_dir" 2>/dev/null)
               if [ -n "$local_dir" ]; then
                  if [ -n "$SGE_CLUSTER_NAME" ]; then
                     local_dir="${local_dir}/${SGE_CLUSTER_NAME}"
                  elif [ -n "$SGE_QMASTER_PORT" ]; then
                     local_dir="${local_dir}/${SGE_QMASTER_PORT}"
                  else
                     local_dir="${local_dir}/${SGE_CELL}"
                  fi
                  ReplaceOrAddLine "${file}" '^execd_spool_dir[[:space:]].*' "execd_spool_dir $local_dir"
               fi
            fi
         fi
      fi
   done

   return 0
}

## @brief switch between 8.x.x -> 9.0.0 or vice versa (both not implemented)
# shellcheck disable=SC2317
UpOrDowngradeTo900000()
{
   do_upgrade="${1:?Missing upgrade/downgrade parameter}"
   working_dir="${2:?Missing working dir parameter}"

   if [ "$do_upgrade" -eq 1 ]; then
      # NA - First version of OCS/GCS
      :
   else
      LogIt "E" "Downgrade to 9.0.x not supported"
      return 1
   fi

   return 0
}

## @brief switch between 9.0.x -> 9.1.0 or vice versa
#
# Attributes are matched by their name at the start of a line, so that e.g. a complex_values
# with num_processors=4 is not taken for processors (CS-3551).
#
# @param $1 1 for an upgrade, 0 for a downgrade (not supported)
# @param $2 directory of the backup that is changed
# @return 0 on success, 1 for a downgrade
# shellcheck disable=SC2317
UpOrDowngradeTo901000() {
   do_upgrade="${1:?Missing upgrade/downgrade parameter}"; # 1=upgrade, 0=downgrade
   working_dir="${2:?Missing working dir parameter}"; # directory containing the backup files

   if [ "$do_upgrade" -eq 1 ]; then
      LogIt "I" "Upgrade to 9.1.x (901000) started"

      # Upgrade Step 1: Execution Host Objects
      LogIt "I" "Modifying execution host objects to remove deprecated attributes and add new ones"
      for file in "$working_dir/execution/"*; do
         # Release 9.0.0 till 9.0.11 had a bug in the save_config script that caused host objects to contain
         # attributes that cannot be set during upgrade. These attributes are dynamic and get their values
         # from the execution daemon at runtime (load_values and processors).
         RemoveLineWithMatch "${file}" '^load_values[[:space:]].*' ""
         RemoveLineWithMatch "${file}" '^processors[[:space:]].*' ""

         # Add slots=2147483647 to complex_values: 9.0.x had no slot limit on the host level.
         # sge_qmaster sets slots to the number of cores only for a host without slots, so an
         # upgraded host keeps this value until the administrator changes it.
         obj_name=$(basename "$file")
         if [ "$obj_name" != "global" ]; then
            complex_values=$(GetAttrValue "$file" 'complex_values')
            if [ -z "$complex_values" ] || [ "$complex_values" = "NONE" ]; then
               ReplaceOrAddLine "${file}" '^complex_values[[:space:]].*' "complex_values slots=2147483647"
            else
               ReplaceOrAddLine "${file}" '^complex_values[[:space:]].*' "complex_values $complex_values,slots=2147483647"
            fi
         fi
      done

      # Upgrade Step 2: Configuration Objects
      LogIt "I" "Modifying configuration objects to add new attributes and modify existing ones"
      for file in "$working_dir/configurations/"*; do
         obj_name=$(basename "$file")

         # In global configuration
         if [ "$obj_name" = "global" ]; then

            # Attributes where NONE is now uppercase. Lowercase are also supported for backward compatibility.
            if [ "$(GetAttrValue "${file}" 'auto_user_default_project')" = "none" ]; then
               ReplaceOrAddLine "${file}" 'auto_user_default_project.*' "auto_user_default_project NONE"
            fi
            if [ "$(GetAttrValue "${file}" 'jsv_url')" = "none" ]; then
               ReplaceOrAddLine "${file}" 'jsv_url.*' "jsv_url NONE"
            fi

            # Add new attributes with default values
            ReplaceOrAddLine "${file}" 'jsv_params.*' "jsv_params NONE"
            ReplaceOrAddLine "${file}" 'topology_file.*' "topology_file NONE"
            ReplaceOrAddLine "${file}" 'gdi_request_limits.*' "gdi_request_limits NONE"
            ReplaceOrAddLine "${file}" 'mail_tag.*' "mail_tag NONE"

            # Modify binding_params to enable C-binding but disable implicit binding by default
            ReplaceOrAddLine "${file}" 'binding_params.*' "binding_params enabled=true,implicit=false,mode=default,default_unit=C,on_any_host=true,filter=NONE"

            # Remove reprioritize attribute (deprecated and not used anymore)
            RemoveLineWithMatch "${file}" 'reprioritize.*' ""

            # Modify execd_params to enable hybrid mode for online usage collection
            execd_params=$(GetAttrValue "$file" 'execd_params')
            if [ -z "$execd_params" ] || [ "$execd_params" = "NONE" ]; then
               ReplaceOrAddLine "${file}" 'execd_params.*' "execd_params USAGE_COLLECTION=HYBRID"
            else
               ReplaceOrAddLine "${file}" 'execd_params.*' "execd_params $execd_params,USAGE_COLLECTION=HYBRID"
            fi
         fi
      done

      # Upgrade Step 3: Bootstrap File (reader (new) and worker threads increased to 4)
      LogIt "I" "Modifying bootstrap file to increase listener, reader and worker threads to 4"
      bootstrap_file="$working_dir/cell/bootstrap"
      ReplaceOrAddLine "${bootstrap_file}" 'listener_threads.*' "listener_threads 4"
      ReplaceOrAddLine "${bootstrap_file}" 'reader_threads.*' "reader_threads 4"
      ReplaceOrAddLine "${bootstrap_file}" 'worker_threads.*' "worker_threads 4"

      # Upgrade Step 4: Centry File (remove m_topology_in_use complex)
      LogIt "I" "Modifying centry file to remove deprecated m_topology_inuse complex"
      centry_file="$working_dir/centry"
      RemoveLineWithMatch "${centry_file}" 'm_topology_inuse.*' ""

      LogIt "I" "Upgrade to 9.1.x (901000) finished"
   else
      LogIt "E" "Downgrade to 9.1.x not supported"
      return 1
   fi

   return 0
}

## @brief switch between 9.1.x -> 9.2.0 (downgrade not supported)
# shellcheck disable=SC2317
UpOrDowngradeTo902000() {
   do_upgrade="${1:?Missing upgrade/downgrade parameter}"; # 1=upgrade, 0=downgrade
   working_dir="${2:?Missing working dir parameter}"; # directory containing the backup files

   if [ "$do_upgrade" -eq 1 ]; then
      # CS-2568: a jsv_url that cannot become the url of jsv_params stops the upgrade before anything is changed
      if [ -f "$working_dir/configurations/global" ]; then
         JsvUrlToJsvParams "$(ConfValueBeforeTab "$working_dir/configurations/global" 'jsv_url' quiet)" global \
            >/dev/null || return 1
      fi

      # Upgrade Step 1: Configuration Objects
      LogIt "I" "Modifying configuration objects to add/mod/del entries"
      for file in "$working_dir/configurations/"*; do
         obj_name=$(basename "$file")

         # CS-3252: in global and local configurations, words after a tab take effect now
         ReportTabsInConfiguration "$file"

         # CS-3326: the attributes of the AFS support are gone in global and local configurations
         RemoveAfsAttributes "$file"

         # In global configuration
         if [ "$obj_name" = "global" ]; then
            LogIt "I" "Modifying global configuration object $file"

            # CS-1908: the pre-9.2 zombie-jobs attribute finished_jobs is
            # replaced by the retention tunables finished_jobs_max (count
            # cap, same intent as the old attribute) and
            # finished_jobs_keep_time (age cap, new). If the operator had a
            # non-zero finished_jobs value we carry it forward as
            # finished_jobs_max so the cluster keeps the same visible-history
            # cap; retention still has to be enabled explicitly via
            # finished_jobs_keep_time (defaulted to 0 here). Anchor the
            # match so we do not accidentally pick up the new
            # finished_jobs_max / finished_jobs_keep_time lines that share
            # the finished_jobs prefix.
            old_finished_jobs=$(grep '^finished_jobs[[:space:]]' "${file}" 2>/dev/null | head -1 | tr -s ' ' | cut -f 2 -d ' ')
            case "${old_finished_jobs}" in
               ''|*[!0-9]*) old_finished_jobs=0 ;;
            esac
            RemoveLineWithMatch "${file}" '^finished_jobs[[:space:]]' ""
            ReplaceOrAddLine "${file}" 'finished_jobs_max.*' "finished_jobs_max ${old_finished_jobs}"
            ReplaceOrAddLine "${file}" 'finished_jobs_keep_time.*' "finished_jobs_keep_time 0"
            LogIt "I" "Mapped finished_jobs=${old_finished_jobs} to finished_jobs_max; added finished_jobs_keep_time=0 (retention off by default)"

            # CS-2568: jsv_timeout and jsv_threshold moved from qmaster_params to jsv_params
            MoveJsvSettingsToJsvParams "${file}" || return 1

            # Port range attribute added in 9.1.2 but might still be missing if customer did not add it manually
            port_range=$(GetAttrValue "${file}" "port_range")
            if [ -z "$port_range" ]; then
               ReplaceOrAddLine "${file}" 'port_range.*' "port_range NONE"
               LogIt "I" "Added port_range"
            fi

            # CS-2394: the gdi_request_limits object types MANAGER and OPERATOR were
            # removed in 9.2 - managers and operators are access lists now and are
            # limited via the USER_SET object.
            # CS-2438: AHOST and SHOST go the same way - admin and submit hosts are
            # the reserved host groups "@admin_hosts"/"@submit_hosts" now and are
            # limited via the HGRP object.
            # Drop any rule whose object filter is one of the four so the upgraded
            # qmaster does not reject the config. A rule is
            # "source:type:object:user:host=limit"; the object is the third
            # colon-separated field, and rules are separated by commas.
            gdi_limits=$(GetAttrValue "${file}" "gdi_request_limits")
            if [ -n "$gdi_limits" ] && [ "$gdi_limits" != "NONE" ]; then
               new_limits=""
               saved_ifs=$IFS
               IFS=','
               for rule in $gdi_limits; do
                  rule_object=$(echo "$rule" | cut -f 3 -d ':')
                  case "$rule_object" in
                     MANAGER|OPERATOR|AHOST|SHOST)
                        LogIt "I" "Dropping obsolete gdi_request_limits rule (object $rule_object): $rule"
                        ;;
                     *)
                        if [ -z "$new_limits" ]; then
                           new_limits="$rule"
                        else
                           new_limits="$new_limits,$rule"
                        fi
                        ;;
                  esac
               done
               IFS=$saved_ifs
               [ -z "$new_limits" ] && new_limits="NONE"
               if [ "$new_limits" != "$gdi_limits" ]; then
                  ReplaceOrAddLine "${file}" 'gdi_request_limits.*' "gdi_request_limits $new_limits"
                  LogIt "I" "Rewrote gdi_request_limits after removing MANAGER/OPERATOR/AHOST/SHOST rules: $new_limits"
               fi
            fi
         fi
      done

      # Upgrade Step 2: Bootstrap File
      # CS-2620: job_spooling was parsed from the bootstrap file but never had an
      # effect - there was no getter for it, and every spooling call passed the
      # flag as true. It is gone from the attribute table in 9.2, so drop the
      # line if an older installation still carries it. The match is anchored so
      # that a comment mentioning the name is left alone; the entry was optional,
      # so a file which never had it is unaffected.
      LogIt "I" "Checking the bootstrap file for the obsolete job_spooling attribute"
      bootstrap_file="$working_dir/cell/bootstrap"
      if grep '^job_spooling[[:space:]]' "${bootstrap_file}" >/dev/null 2>&1; then
         RemoveLineWithMatch "${bootstrap_file}" '^job_spooling[[:space:]]' ""
         LogIt "I" "Removed the obsolete job_spooling attribute from the bootstrap file"
      fi

      # CS-2609: communication_params is new in 9.2 and the installation writes it
      # for a new cluster, so an upgraded one gets it here. Only when it is not
      # there yet - an operator who has already set
      # trust_client_hostname by hand must keep that value, which is why this does
      # not use ReplaceOrAddLine unconditionally.
      communication_params=$(GetAttrValue "${bootstrap_file}" "communication_params")
      if [ -z "$communication_params" ]; then
         ReplaceOrAddLine "${bootstrap_file}" 'communication_params.*' "communication_params    none"
         LogIt "I" "Added communication_params to the bootstrap file"
      fi
   else
      LogIt "E" "Downgrade to 9.2.x not supported"
      return 1
   fi
}

###################################################################################################
# MAIN
###################################################################################################
if [ "$1" = -help ] || [ $# -eq 0 ]; then
   Usage
   exit 0
fi

DIR="${1:?The backup directory is required}"
LOG_FILE_NAME="${2:?A log file path and name is required}"
TARGET_VERSION=""
shift 2

ARGC=$#
while [ "$ARGC" -gt 0 ]; do
   case $1 in
      -target)
         shift
         LogIt "I" "UPGRADE invoked with -target_version $1"
         TARGET_VERSION="$1"
         ;;
      -log)
         shift
         if [ "$1" != "C" ] && [ "$1" != "W" ] && [ "$1" != "I" ]; then
            LogIt "W" "UPGRADE invoked with invalid log level $1 using W"
         else
            LOGGER_LEVEL="$1"
         fi
         ;;
      -mode)
         shift
         if [ "$1" != "upgrade" ] && [ "$1" != "copy" ]; then
            LogIt "W" "UPGRADE invoked with invalid mode $1 using $mode"
         else
            LogIt "I" "UPGRADE invoked with -mode $1"
            mode="$1"
         fi
         ;;
      -newijs)
         shift
         if [ "$1" != "true" ] && [ "$1" != "false" ]; then
            LogIt "W" "UPGRADE invoked with invalid newijs $1 using $newIJS"
         else
            LogIt "I" "UPGRADE invoked with -newijs true"
            newIJS="$1"
         fi
         ;;
      -execd_spool_dir)
         shift
         LogIt "I" "UPGRADE invoked with -execd_spool_dir $1"
         EXECD_SPOOL_DIR="$1"
         ;;
      -admin_mail)
         shift
         LogIt "I" "UPGRADE invoked with -admin_mail $1"
         ADMIN_MAIL="$1"
         ;;
      -gid_range)
         shift
         LogIt "I" "UPGRADE invoked with -gid_range $1"
         GID_RANGE="$1"
         ;;
   esac
   ARGC=$(($ARGC - 2))
   shift
done

# Find current version
CURRENT_VERSION=$(cat "${DIR}"/version)
product=$(VersionString2Product "$CURRENT_VERSION")
version=$(VersionString2VersionNumber "$CURRENT_VERSION")
suffix=$(VersionString2Suffix "$CURRENT_VERSION")
integer=$(Table2VersionInteger "$product" "$CURRENT_VERSION")
LogIt "I" "Current version: product='$product' version='$version' suffix='$suffix' integer='$integer'"

# Determine target version
if [ -z "$TARGET_VERSION" ]; then
   if ! TARGET_VERSION=$($QCONF -help | sed -n '1,1p'); then
      LogIt "C" "$QCONF_NAME -help failed"
      LogIt "C" "$QMASTER_NAME is not installed"
      EXIT 1
   fi
fi
product=$(VersionString2Product "$TARGET_VERSION")
version=$(VersionString2VersionNumber "$TARGET_VERSION")
suffix=$(VersionString2Suffix "$TARGET_VERSION")
integer=$(Table2VersionInteger "$product" "$TARGET_VERSION")
LogIt "I" "Target version: product='$product' version='$version' suffix='$suffix' integer='$integer'"

admin_hosts=$($QCONF -sh 2>/dev/null)
if [ -z "$admin_hosts" ]; then
   $INFOTEXT "ERROR: $QCONF_NAME -sh failed. Qmaster is probably not running?"
   LogIt "C" "$QMASTER_NAME is not running"
   EXIT 1
fi
tmp_adminhost=$($QCONF -sh | grep "^${HOST}$" 2>/dev/null)
if [ "$tmp_adminhost" != "$HOST" ]; then
   $INFOTEXT "ERROR: Load must be started on admin host ($QMASTER_NAME host recommended)."
   LogIt "C" "Can't start load_${PRODUCT_SHORTCUT}_config.sh on $HOST: not an admin host"
   EXIT 1
fi

# Start upgrade/downgrade process
if TriggerUpOrDowngrade "$CURRENT_VERSION" "$TARGET_VERSION" "$DIR"; then
   LogIt "I" "Finished upgrading"
   EXIT 0
else
   LogIt "C" "Upgrading failed"
   EXIT 1
fi
