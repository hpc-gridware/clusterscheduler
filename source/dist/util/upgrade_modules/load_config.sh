#!/bin/sh
#
# SGE configuration script (Installation/Uninstallation/Upgrade/Downgrade)
# Scriptname: load_config.sh
# Module: common functions
#
#___INFO__MARK_BEGIN__
##########################################################################
#
#  The Contents of this file are made available subject to the terms of
#  the Sun Industry Standards Source License Version 1.2
#
#  Sun Microsystems Inc., March, 2001
#
#
#  Sun Industry Standards Source License Version 1.2
#  =================================================
#  The contents of this file are subject to the Sun Industry Standards
#  Source License Version 1.2 (the "License"); You may not use this file
#  except in compliance with the License. You may obtain a copy of the
#  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
#
#  Software provided under this License is provided on an "AS IS" basis,
#  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
#  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
#  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
#  See the License for the specific provisions governing your rights and
#  obligations concerning the Software.
#
#  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
#
#  Copyright: 2001 by Sun Microsystems, Inc.
#
#  All Rights Reserved.
#
##########################################################################
#___INFO__MARK_END__

INFOTEXT=echo

if [ -z "$SGE_ROOT" -o -z "$SGE_CELL" ]; then
   $INFOTEXT "Set your SGE_ROOT, SGE_CELL first!"
   exit 1
fi
cd $SGE_ROOT

ARCH=`$SGE_ROOT/util/arch`
CAT=cat
MKDIR=mkdir
LS=ls
QCONF=$SGE_ROOT/bin/$ARCH/qconf
HOST=`$SGE_ROOT/utilbin/$ARCH/gethostname -aname`
ON_ERROR="abort"

. "$SGE_ROOT/util/install_modules/inst_common.sh"
. "$SGE_ROOT/util/upgrade_modules/check_config.sh"
BasicSettings
GetAdminUser

SUCCEEDED_LOADLOC=""

Usage()
{
   myname=`basename $0`
   $INFOTEXT "Usage: $myname <dir> <log_file>\n" \
             "          [-log I|W|C]\n" \
             "          [-mode upgrade|copy]\n" \
             "          [-on_error abort|continue|cont_if_exist]\n" \
             "          [-newijs true|false]\n" \
             "          [-execd_spool_dir <value>]\n" \
             "          [-admin_mail <value>]\n" \
             "          [-gid_range <integer_range_value>]\n" \
             "          [-help]\n" \
             "\n" \
             "\nExample:\n" \
             "   $myname -log C -mode copy -newijs true -execd_spool_dir /sge/real_execd_spool -admin_mail user@host.com -gid_range 23000-24000\nLoads the configuration according to the following rules:\n" \
             "   Shows only critical errors\n" \
             "   Uses copy upgrade mode (local execd spool dirs will be changed)\n" \
             "   Enables new interactive job support\n" \
             "   Changes the global execution daemon spooling directory\n" \
             "   Sets the address to which to send mail\n" \
             "   Sets the group ID range"
}


#All logging is done by this functions
LogIt()
{
   urgency="${1:?Urgency is required [I,W,C]}"
   message="${2:?Message is required}"

   #log file contains all messages
   echo "${urgency} $message" >> $MESSAGE_FILE_NAME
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

#Resolve a result during Loading
ResolveResult()
{
   resOpt="${1:?Need an option to decide}"
   resFile="${2:?Need the file name to load}"
   resMsg="${3-""}"
   resRet="${4:?Need a return code to show the last result}"
   LogIt "I" "ResolveResult ret:$resRet,  opt:$resOpt, file:$resFile, msg:${resMsg}"

   obj=`echo ${resMsg} | awk -F'"' '{ print $2 }'`
   obj=${obj:-unknown}

   #we are expecting troubles, possitive match required
   ret=1
   case "$resOpt" in
      -ah|-ac|-as|-am|-ao)
         #We can ignore  (already exists)
         # CS-2394: -am/-ao now operate on the reserved manager/operator access
         # lists, so re-adding an existing entry reports "X is already in access
         # list Y" instead of the old "manager X already exists". Accept both.
         case "$resMsg" in
            *'already exists'|*'is already in access list'*)
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: $resOpt $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, accepted"
                  return 0
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
		;;
      -Acal)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: calendar $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mcal"
                  LoadConfigFile "$resFile" "-Mcal"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Aconf)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: configuration $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mconf"
                  LoadConfigFile "$resFile" "-Mconf"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
            *'will not be effective before sge_execd restart'*)
               #regular upgrade message
               return 0
            ;;
         esac
      ;;
      -Ackpt)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: ckpt. environment $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mckpt"
                  LoadConfigFile "$resFile" "-Mckpt"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Ae)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: execution host $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Me"
                  LoadConfigFile "$resFile" "-Me"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Ahgrp)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: host group $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mhgrp"
                  LoadConfigFile "$resFile" "-Mhgrp"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Aprj)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: project $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mprj"
                  LoadConfigFile "$resFile" "-Mprj"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Auser)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: user $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Muser"
                  LoadConfigFile "$resFile" "-Muser"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Au)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: userset $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mu"
                  LoadConfigFile "$resFile" "-Mu"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Ap)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: parallel object $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mp"
                  LoadConfigFile "$resFile" "-Mp"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Aq)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: queue $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mq"
                  LoadConfigFile "$resFile" "-Mq"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
            'Subordinated cluster queue'*)
               # is is no error case that would require an abort
               obj=`echo $resMsg | awk '{print $4}' | awk -F\" '{ print $2}'`
               LogIt "W" "Non-existing subordinated queue $obj encountered, creating dummy queue [REPEAT REQUIRED]"
               $QCONF -sq | sed "s/^qname.*/qname                    $obj/g" > ${DIR}/queue.tmp 2>/dev/null
               $QCONF -Aq ${DIR}/queue.tmp >/dev/null 2>&1
               rm -f ${DIR}/queue.tmp
               repeat=1
               return 1
            ;;
         esac
      ;;
      -Arqs)
         case "$resMsg" in
            *'already exists')
               if [ "$ON_ERROR" = "abort" ]; then
                  LogIt "C" "Aborting on error as requested: RQS $obj already exists"
                  EXIT 1
               elif [ "$ON_ERROR" = "continue" ]; then
                  LogIt "W" "$obj already exists, trying to modify -Mrqs"
                  LoadConfigFile "$resFile" "-Mrqs"
                  ret=$?
                  return $ret
               else
                  LogIt "I" "$obj already exists, accepted"
                  return 0
               fi
            ;;
         esac
      ;;
      -Mq)
         case "$resMsg" in
            # is is no error case that would require an abort
            'Subordinated cluster queue'*)
               obj=`echo $resMsg | awk '{print $4}' | awk -F\" '{ print $2}'`
               LogIt "W" "Non-existing subordinated queue $obj encountered, creating dummy queue [REPEAT REQUIRED]"
               $QCONF -sq | sed "s/^qname.*/qname                    $obj/g" > ${DIR}/queue.tmp 2>/dev/null
               $QCONF -Aq ${DIR}/queue.tmp >/dev/null 2>&1
               rm -f ${DIR}/queue.tmp
               repeat=1
               return 1
            ;;
         esac
      ;;
      -Mconf)
         case "$resMsg" in
            *'will not be effective before sge_execd restart'*)
               #regular upgrade message
               return 0
            ;;
         esac
      ;;
      -Mc)
         case "$resMsg" in
            *'to complex entry list'*)
               # success message for adding complex entries
               return 0
            ;;
            *'from complex list'*)
               # success message for removal of complex entries
               return 0
            ;;
            *'has not been changed'*)
               LogIt "I" "empty output from -Mc option accepted"
               return 0
            ;;
            *'kept built-in complex attribute'*)
               # CS-2523: a backup written before a built-in complex existed has
               # no row for it, so -Mc sees it as "delete this built-in". qconf
               # keeps it instead, exits 0 and says which ones it kept. That
               # notice is deliberately not silent - an administrator who removed
               # a built-in from the file by hand must learn that it stayed - so
               # it has to be matched here: this function defaults to ret=1, and
               # ANY message without a positive match counts as a failed load.
               LogIt "I" "$resMsg"
               return 0
            ;;
         esac
      ;;
   esac

   case "$resMsg" in
      *'unknown attribute name'*)
         if [ "$ON_ERROR" = "abort" ] || [ "$ON_ERROR" = "cont_if_exist" ]; then
            LogIt "C" "Aborting on error as requested: unknown attribute $obj"
            EXIT 1
         elif [ "$ON_ERROR" = "continue" ]; then
            RemoveLineWithMatch ${resFile} ${obj} ""
            LogIt "I" "$obj attribute was removed, trying again"
            LoadConfigFile "$resFile" "$resOpt"
            ret=$?
            return $ret
         fi
      ;;
      *'added'*)
         LogIt "I" "added $obj accepted"
         addedConf=1
         return 0
      ;;
      *'modified'*)
         LogIt "I" "modified $obj accepted"
         return 0
      ;;
      *'changed'*)
         LogIt "I" "changed $obj accepted"
         return 0
      ;;
      *'does not exist')
         #some object doesnot exists, must be reloaded
         LogIt "W" "$obj object does not exist. [REPEAT REQUIRED]"
         repeat=1
         return 1
      ;;
   esac
   return $ret
}

#Import item to file
LoadConfigFile()
{
   loadFile="${1:?Need the file name}"
   loadOpt="${2:?Need an option}"

   #do not load empty files
   if [ -f "$loadFile" -a ! -s "$loadFile" ]; then
      LogIt "I" "File $loadFile is empty. Skipping ..."
      return 0
   fi

   if [ "${configLevel:=1}" -gt 20 ]; then
   	LogIt "C" "Too deep in Load Config File"
	   EXIT 1
   fi

   configLevel=`expr ${configLevel} + 1`

   loadMsg=`$QCONF $loadOpt $loadFile 2>&1`

   ResolveResult "$loadOpt" "$loadFile" "$loadMsg" "$ret"
   ret=$?

   if [ "$ret" != "0" ]; then
      errorMsg="Load operation failed: qconf $loadOpt $loadFile -> $loadMsg"
      LogIt "W" "$errorMsg"
   fi

   configLevel=`expr ${configLevel} - 1`
   return $ret
}


#Import list of objects or directory of the objects
LoadListFromLocation()
{
   loadLoc="${1:?Need the location}"
   qconfOpt="${2:?Need an option}"

   failed=0

   for finished in `echo "$SUCCEEDED_LOADLOC" | awk '{for (i=1; i<=NF ; i++) print $i}'`; do
      if [ "$finished" = "$loadLoc" ]; then
         LogIt "I" "qconf $qconfOpt $loadLoc skipped because succeeded already in previous run"
         return 0
      fi
   done

   LogIt "I" "qconf $qconfOpt $loadLoc"

   #File list
   if [ -f "$loadLoc" ]; then
      list=`$CAT $loadLoc`
      if [ -z "$list" ]; then
	 return
      fi

      for item in $list; do
         LoadConfigFile $item $qconfOpt
         if [ $? -ne 0 ]; then
            failed=1
         fi
      done
   #Directory list is not empty
   elif [ -d "$loadLoc" ]; then
      llList=`ls -1 ${loadLoc}`
      if [ -z "$llList" ]; then
         return
      fi

      for item in ${loadLoc}/*; do
         #we prefer full file names
         full=`ls $item`
         LoadConfigFile $full $qconfOpt
         if [ $? -ne 0 ]; then
            failed=1
         fi
      done
   else
      #Not a file or directory (skip)
      #errorMsg="wrong directory or file: $loadLoc"
      #LogIt "W" "$errorMsg"
      :
   fi

   if [ $failed -eq  0 ]; then
      SUCCEEDED_LOADLOC="$SUCCEEDED_LOADLOC $loadLoc"
   fi

   return $ret
}


#All SGE objects
LoadConfigurations()
{
   dir=${1:?}
   # There are the add,Load oprtions
   #     -Aattr obj_spec fname obj_instance,...   <add to object attributes>
   #     -aattr obj_spec attr_name val obj_instance,...
   #     -astnode node_path=shares,... <add share tree node>

   # -ah hostname,... <add administrative host>
   LoadListFromLocation "$dir/admin_hosts" "-ah"

   # -as hostname,... <add submit hosts>
   LoadListFromLocation "$dir/submit_hosts" "-as"

   # -am user,... <add managers>
   LoadListFromLocation "$dir/managers" "-am"

   # -ao user,... <add operators>
   LoadListFromLocation "$dir/operators" "-ao"

   # -Mc fname <modify complex>
   LoadConfigFile "$dir/centry" "-Mc"

   # -Ae fname    <add execution host>
   LoadListFromLocation "$dir/execution" "-Ae"

   # -Acal fname <add calendar>
   LoadListFromLocation "$dir/calendars" "-Acal"

   # -Ackpt fname <add ckpt. environment>
   LoadListFromLocation "$dir/ckpt" "-Ackpt"

   # -Ahgrp file <add host group config>
   LoadListFromLocation "$dir/hostgroups" "-Ahgrp"

   # -Auser fname <add user>
   LoadListFromLocation "$dir/users" "-Auser"

   # -Au fname   <add an ACL>
   LoadListFromLocation "$dir/usersets" "-Au"

   # -Aprj fname <add new project>
   LoadListFromLocation "$dir/projects" "-Aprj"

   # -Ap fname <add PE configuration>
   LoadListFromLocation "$dir/pe" "-Ap"

   # -Aq fname  <add new queue>
   LoadListFromLocation "$dir/cqueues" "-Aq"

   # -Arqs fname <add RQS configuration>
   LoadListFromLocation "$dir/resource_quotas" "-Arqs"

   # -Aconf file_list  <add configurations>
   LoadListFromLocation "$dir/configurations" "-Aconf"

   # -Astree fname  <add share tree>
   LoadConfigFile "$dir/sharetree" "-Astree"

   # -Msconf  fname  <modify  scheduler   configuration
   LoadConfigFile "$dir/schedconf" "-Msconf"
}

## @brief Put the values of the new cluster into the configurations of the backup
#
# In copy mode inst_sge -upd passes the execd spool directory, the gid range and the
# administrator mail it asked for; in upgrade mode it passes empty values, and the backup
# keeps its own (CS-3547). A non-empty value replaces the one of the backup before anything
# is loaded: execd_spool_dir, gid_range and administrator_mail of the global configuration,
# and execd_spool_dir of every host configuration that sets one. A host gets the directory
# itself, as the execd installation writes it - the execd appends its host name. Without
# this a clone keeps the spool directories of the cluster it was copied from, and its execds
# run in the other cluster's spool.
#
# inst_sge loads a clone of the backup, so the files are changed in place.
#
# @param $1 the backup directory
# @return 0
ApplyNewClusterValues()
{
   anc_dir="${1:?Need the backup directory}"
   anc_global="$anc_dir/configurations/global"

   if [ -f "$anc_global" ]; then
      if [ -n "$EXECD_SPOOL_DIR" ]; then
         LogIt "I" "global configuration: execd_spool_dir $EXECD_SPOOL_DIR"
         ReplaceOrAddLine "$anc_global" '^execd_spool_dir[[:space:]].*' "execd_spool_dir $EXECD_SPOOL_DIR"
      fi
      if [ -n "$GID_RANGE" ]; then
         LogIt "I" "global configuration: gid_range $GID_RANGE"
         ReplaceOrAddLine "$anc_global" '^gid_range[[:space:]].*' "gid_range $GID_RANGE"
      fi
      if [ -n "$ADMIN_MAIL" ]; then
         LogIt "I" "global configuration: administrator_mail $ADMIN_MAIL"
         ReplaceOrAddLine "$anc_global" '^administrator_mail[[:space:]].*' "administrator_mail $ADMIN_MAIL"
      fi
   fi

   if [ -z "$EXECD_SPOOL_DIR" ]; then
      return 0
   fi
   for anc_file in "$anc_dir/configurations/"*; do
      if [ ! -f "$anc_file" ] || [ "$anc_file" = "$anc_global" ]; then
         continue
      fi
      if grep '^execd_spool_dir[[:space:]]' "$anc_file" > /dev/null 2>&1; then
         LogIt "I" "configuration of `basename "$anc_file"`: execd_spool_dir $EXECD_SPOOL_DIR"
         ReplaceLineWithMatch "$anc_file" '^execd_spool_dir[[:space:]].*' "execd_spool_dir $EXECD_SPOOL_DIR"
      fi
   done
   return 0
}


#Load one all the configurations
LoadOnce()
{
   dir=${1:?}

   #clean added new configuration
   addedConf=0
   #clean the error code
   errorMsg=''

   LoadConfigurations "$dir"

   # no added configuration, stop to repeat
   if [ $addedConf = 0 ]; then
      repeat=0
   fi
}


#Reload the configuration till there is nothing to add
IterativeLoad()
{
   dir=${1:?}
   repeat=0
   loadLevel=1
   errorMsg=''
   LoadOnce "$dir"
   while [ $repeat -eq  1 ]; do
      loadLevel=`expr ${loadLevel} + 1`
      if [ "${loadLevel}" -gt 10 ]; then
         LogIt "C" "Too deep in Load Level"
         EXIT 1
      fi
      LogIt "W" "[REPEAT LOAD]"
      LoadOnce "$dir"
   done

   if [ -n "$errorMsg" ]; then
      LogIt "C" "$errorMsg"
      EXIT 1
   fi
}

EXIT() {
   exit "$1"
}

## @brief Reset the functional share and the override tickets of pure access lists in the backup
#
# Only a department can have an fshare and an oticket other than 0, and an access list that is no
# department is refused with them. Older versions refused only to modify such a list, not to add it
# (CS-3751), so a backup of any version may contain one and its load would fail. The values never had
# an effect, the scheduler reads them from departments only, so they are set to 0 and each list is
# reported, independent of the log level.
#
# inst_sge loads a clone of the backup, so the files are changed in place.
#
# @param $1 the backup directory
# @return 0
ResetAccessListShares()
{
   ras_dir="${1:?Need the backup directory}"

   for ras_file in "$ras_dir/usersets/"*; do
      if [ ! -f "$ras_file" ]; then
         continue
      fi
      # a list without a type becomes an access list; the names of the types are not case sensitive
      case "`awk '$1 == "type"' "$ras_file"`" in
         *[Dd][Ee][Pp][Tt]*)
            continue
         ;;
      esac
      for ras_attr in fshare oticket; do
         ras_value=`awk -v attr="$ras_attr" '$1 == attr { print $2; exit }' "$ras_file"`
         if [ -z "$ras_value" ] || [ "$ras_value" = "0" ]; then
            continue
         fi
         ras_msg="access list \"`basename "$ras_file"`\" is no department: $ras_attr $ras_value has no effect and is set to 0"
         $INFOTEXT "$ras_msg"
         LogIt "I" "$ras_msg"
         ReplaceLineWithMatch "$ras_file" "^$ras_attr[[:space:]].*" "$ras_attr 0"
      done
   done
   return 0
}

########
# MAIN #
########
if [ "$1" = -help -o $# -eq 0 ]; then
   Usage
   exit 0
fi

DIR="${1:?The load directory is required}"
LOG_FILE_NAME="${2:?A log file path and name is required}"
shift 2

LOGGER_LEVEL="W"
mode=upgrade
newIJS=false
EXECD_SPOOL_DIR=""
ADMIN_MAIL=""
GID_RANGE=""

DATE=`date '+%Y-%m-%d_%H:%M:%S'`

MESSAGE_FILE_NAME="/tmp/load_config_${DATE}.log"

ARGC=$#
while [ $ARGC -gt 0 ]; do
   case $1 in
      -log)
         shift
         if [ "$1" != "C" -a "$1" != "W" -a "$1" != "I" ]; then
            LogIt "W" "LOAD invoked with invalid log level "$1" using W"
         else
            LOGGER_LEVEL="$1"
         fi
         ;;
      -mode)
         shift
	 if [ "$1" != "upgrade" -a "$1" != "copy" ]; then
            LogIt "W" "LOAD invoked with invalid mode "$1" using $mode"
         else
            LogIt "I" "LOAD invoked with -mode $1"
            mode="$1"
         fi
	 ;;
      -newijs)
         shift
         if [ "$1" != "true" -a "$1" != "false" ]; then
            LogIt "W" "LOAD invoked with invalid newijs "$1" using $newIJS"
         else
            LogIt "I" "LOAD invoked with -newijs true"
            newIJS="$1"
         fi
         ;;
      -execd_spool_dir)
         shift
         LogIt "I" "LOAD invoked with -execd_spool_dir $1"
         EXECD_SPOOL_DIR="$1"
         ;;
      -admin_mail)
         shift
         LogIt "I" "LOAD invoked with -admin_mail $1"
         ADMIN_MAIL="$1"
         ;;
      -gid_range)
         shift
         LogIt "I" "LOAD invoked with -gid_range $1"
         GID_RANGE="$1"
         ;;
      -on_error)
         shift
         if [ "$1" != "abort" -a "$1" != "continue" -a "$1" != "cont_if_exist" ]; then
            LogIt "C" "LOAD invoked with -on_error $1"
            EXIT 1
         else
            LogIt "I" "LOAD invoked with -on_error $1"
            ON_ERROR="$1"
         fi
         ON_ERROR="$1"
         ;;
      *)
         echo "Invalid argument \'$1\'"
         Usage
         exit 1
         ;;
   esac
   shift
   ARGC=`expr $ARGC - 2`
done

CURRENT_VERSION=`$QCONF -help | sed  -n '1,1 p'` 2>&1
ret=$?
if [ "$ret" != "0" ]; then
   $INFOTEXT "ERROR: qconf -help failed"
   LogIt "C" "qmaster is not installed"
   EXIT 1
fi
admin_hosts=`$QCONF -sh 2>/dev/null`
if [ -z "$admin_hosts" ]; then
   $INFOTEXT "ERROR: qconf -sh failed. Qmaster is probably not running?"
   LogIt "C" "qmaster is not running"
   EXIT 1
fi
tmp_adminhost=`$QCONF -sh | grep "^${HOST}$"`
if [ "$tmp_adminhost" != "$HOST" ]; then
   $INFOTEXT "ERROR: Load must be started on admin host (qmaster host recommended)."
   LogIt "C" "Can't start load_config.sh on $HOST: not an admin host"
   EXIT 1
fi

# Verify that we were pointed at a saved configuration at all. Without this the
# empty LOAD_VERSION below reaches LogIt(), whose "${2:?Message is required}"
# terminates the script mid-logging with a message that names neither the
# directory nor the problem (CS-2470).
if [ ! -d "$DIR" ]; then
   $INFOTEXT "ERROR: \"$DIR\" does not exist."
   LogIt "C" "Backup directory does not exist: $DIR"
   EXIT 1
fi
if [ ! -f "$DIR/version" ]; then
   $INFOTEXT "ERROR: \"$DIR\" is not a saved cluster configuration - the file \"version\" is missing."
   $INFOTEXT "Pass the directory that save_config.sh wrote."
   LogIt "C" "Not a saved cluster configuration, no version file: $DIR"
   EXIT 1
fi

LOAD_VERSION=`cat ${DIR}/version`
LogIt "I" "LOAD $DIR"
LogIt "I" "$CURRENT_VERSION"
LogIt "I" "$LOAD_VERSION"

# Refuse a backup that this version cannot load completely, before anything is loaded. inst_sge -upd
# and upgrade_config.sh did the same before; this one is for a call of this script alone (CS-3802).
if CheckSavedConfiguration "${DIR}" "${LOAD_VERSION}"; then
   :
else
   LogIt "C" "$CHECK_CONFIG_ERROR"
   EXIT 1
fi

ApplyNewClusterValues "${DIR}"

# CS-3751: a pure access list with shares or tickets would be refused
ResetAccessListShares "${DIR}"

$INFOTEXT "Loading saved cluster configuration from $DIR (log in $MESSAGE_FILE_NAME)..."

IterativeLoad "${DIR}"

LogIt "I" "LOADING FINISHED"
$INFOTEXT "Done"
EXIT 0
