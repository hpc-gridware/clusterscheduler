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
#  Copyright: 2008 by Sun Microsystems, Inc.
#
#  All Rights Reserved.
#
#  Portions of this software are Copyright (c) 2025-2026 HPC-Gridware GmbH
#
##########################################################################
#___INFO__MARK_END__

set logging_enabled "false"
set logfile "/tmp/jsv_[pid].log"

# Current state of the script
# Might be "initialized", "started" or "verifying"
set state "initialized"

set jsv_cli_params [list a ar A b ckpt cwd display dl e h hold_jid \
                         hold_jid_ad i inherit j js m M masterq notify \
                         now N noshell nostdin o ot P p pty R r shell suspend_remote sync S \
                         tc terse u w wd]

set jsv_mod_params [list ac \
                         binding_strategy binding_type binding_amount binding_socket binding_core binding_step binding_exp_n \
                         c_interval c_occasion \
                         global_l_hard master_l_hard slave_l_hard l_hard \
                         global_q_hard master_q_hard slave_q_hard q_hard \
                         global_l_soft l_soft \
                         global_q_soft q_soft \
                         pe_min pe_max pe_name \
                         t_min t_max t_step]

set jsv_add_params [list CLIENT CONTEXT VERSION JOB_ID SCRIPT SCRIPT_ARGS USER]

set jsv_all_params [concat $jsv_cli_params $jsv_mod_params $jsv_add_params]

set jsv_all_envs {}

# CS-3415: names of job parameters that are not in jsv_all_params (e.g. CMDNAME, CMDARG<i>
# or the binding parameters), received or set for the current job. They are cleared with
# the others, so that no value of a job is seen in the next one.
set jsv_job_params {}

## @brief Remember a job parameter for jsv_clear_params and jsv_show_params (CS-3415)
#
# @param suffix the name of the parameter
# @return none
proc jsv_remember_param {suffix} {
   global jsv_all_params jsv_job_params

   if {[lsearch -exact $jsv_all_params $suffix] == -1 && [lsearch -exact $jsv_job_params $suffix] == -1} {
      lappend jsv_job_params $suffix
   }
}

## @brief Remember a job environment variable for jsv_clear_envs and jsv_show_envs (CS-3415)
#
# @param suffix the name of the variable
# @return none
proc jsv_remember_env {suffix} {
   global jsv_all_envs

   if {[lsearch -exact $jsv_all_envs $suffix] == -1} {
      lappend jsv_all_envs $suffix
   }
}

set quit "false"

## @brief Forget all parameters of the current job
#
# @return none
proc jsv_clear_params {} {
   global jsv_all_params jsv_job_params

   foreach suffix [concat $jsv_all_params $jsv_job_params] {
      set name "jsv_param_$suffix"
      if {[info exists ::$name]} {
         unset ::$name
      }
   }
   set jsv_job_params {}
}

## @brief Forget all environment variables of the current job
#
# CS-3415: the list of names is emptied as well, it grew with every job before.
#
# @return none
proc jsv_clear_envs {} {
   global jsv_all_envs

   foreach suffix $jsv_all_envs {
      set name "jsv_env_$suffix"
      if {[info exists ::$name]} {
         unset ::$name
      }
   }
   set jsv_all_envs {}
}

## @brief Report all known job parameters as info messages
#
# @return none
proc jsv_show_params {} {
   global jsv_all_params jsv_job_params

   foreach suffix [concat $jsv_all_params $jsv_job_params] {
      set name "jsv_param_$suffix"
      set exists [llength [info globals $name]]
      
      if {$exists == 1} {
         global $name
         set value [set $name]
         jsv_send_command "LOG INFO got param $name=$value"
      }
   }

}

## @brief Report all known job environment variables as info messages
#
# CS-3328: the values are shown escaped, a line break in a value would add protocol lines.
#
# @return none
proc jsv_show_envs {} {
   global jsv_all_envs
   global jsv_env_encode_map

   foreach suffix $jsv_all_envs {
      set name "jsv_env_$suffix"
      set exists [llength [info globals $name]]
      
      if {$exists == 1} {
         global $name
         set value [set $name]
         jsv_send_command "LOG INFO got env $name=[string map $jsv_env_encode_map $value]"
      }
   }
} 

proc jsv_is_env {suffix} {
   set name "jsv_env_$suffix"
   set exists [llength [info globals $name]]
   set ret 0 

   if {$exists == 1} {
      global $name
      set ret 1 
   }
   return $ret
}

proc jsv_get_env {suffix} {
   set name "jsv_env_$suffix"
   set exists [llength [info globals $name]]
   set ret {}

   if {$exists == 1} {
      global $name
      eval "set ret \$$name"
   }
   return $ret
}

# CS-3315: escape sequences of environment values in the JSV protocol
set jsv_env_decode_map [list "\\\\" "\\" "\\n" "\n" "\\r" "\r" "\\t" "\t" "\\a" "\a" "\\b" "\b" "\\v" "\v"]
set jsv_env_encode_map [list "\\" "\\\\" "\n" "\\n" "\r" "\\r" "\t" "\\t" "\a" "\\a" "\b" "\\b" "\v" "\\v"]

## @brief Add an environment variable to the job
#
# @param suffix the name of the variable
# @param value its value, sent escaped (CS-3315)
# @return none
proc jsv_add_env {suffix value} {
   set name "jsv_env_$suffix"
   set exists [llength [info globals $name]]
   set ret {}

   global $name
   set $name $value
   jsv_remember_env $suffix
   global jsv_env_encode_map
   jsv_send_command "ENV ADD $suffix [string map $jsv_env_encode_map $value]"
}

## @brief Change an environment variable of the job
#
# @param suffix the name of the variable
# @param value its new value, sent escaped (CS-3315)
# @return none
proc jsv_mod_env {suffix value} {
   set name "jsv_env_$suffix"
   set exists [llength [info globals $name]]
   set ret {}

   global $name
   set $name $value
   jsv_remember_env $suffix
   global jsv_env_encode_map
   jsv_send_command "ENV MOD $suffix [string map $jsv_env_encode_map $value]"
}

proc jsv_del_env {suffix} {
   set name "jsv_env_$suffix"
   set exists [llength [info globals $name]]
   set ret {}

   if {$exists == 1} {
      global $name
      unset $name 
      jsv_send_command "ENV DEL $suffix"
   }
}

proc jsv_is_param {suffix} {
   set name "jsv_param_$suffix"
   set exists [llength [info globals $name]]
   set ret 0 

   if {$exists == 1} {
      global $name
      set ret 1 
   }
   return $ret
}

proc jsv_get_param {suffix} {
   set name "jsv_param_$suffix"
   set exists [llength [info globals $name]]
   set ret {}

   if {$exists == 1} {
      global $name
      set ret [set $name]
   }
   return $ret
}

## @brief Change a parameter of the job
#
# @param suffix the name of the parameter
# @param value its new value
# @return none
proc jsv_set_param {suffix value} {
   set name "jsv_param_$suffix"
   global $name
   set $name $value
   jsv_remember_param $suffix
   jsv_send_command "PARAM $suffix $value"
}

proc jsv_del_param {suffix} {
   set name "jsv_param_$suffix"
   set exists [llength [info globals $name]]
   set ret {}

   if {$exists == 1} {
      global $name
      unset $name 
      jsv_send_command "PARAM $suffix"
   }
}

# Split a comma separated list, ignoring commas inside brackets.
#
# A resource map request carries its parameters in brackets after the amount,
# "gpu=4[id=gpu1*,same=id]", and a string type may be matched with a character class,
# "h=node[1,2]". Splitting on every comma tears those apart: the value becomes
# "gpu=4[id=gpu1*" and the remainder looks like a second entry with a name nobody wrote.
# Since a JSV may modify and send the list back, that corruption reaches qmaster.
proc jsv_split_subparams {value} {
   set token_list {}
   set token ""
   set depth 0

   foreach c [split $value ""] {
      if {[string compare $c "\["] == 0} {
         incr depth
      } elseif {[string compare $c "\]"] == 0} {
         # CS-3305: like sge_centry.cc, an unmatched "]" never takes the depth below 0
         if {$depth > 0} {
            incr depth -1
         }
      }
      if {[string compare $c ","] == 0 && $depth == 0} {
         lappend token_list $token
         set token ""
      } else {
         append token $c
      }
   }
   lappend token_list $token

   return $token_list
}

proc jsv_sub_is_param {suffix sub_param} {
   set ret 0

   if {[jsv_is_param $suffix] == 1} {
      set token_list [jsv_split_subparams [jsv_get_param $suffix]]

      foreach token $token_list {
         set sub_token [split $token "="]

         if {[string compare $sub_param [lindex $sub_token 0]] == 0} {
            set ret 1
            break
         }
      }
   } 
   return $ret
}

proc jsv_sub_get_param {suffix sub_param} {
   set ret {}

   if {[jsv_is_param $suffix] == 1} {
      set token_list [jsv_split_subparams [jsv_get_param $suffix]]

      foreach token $token_list {
         set sub_token [split $token "="]

         if {[string compare $sub_param [lindex $sub_token 0]] == 0} {
            set sub_token [lrange $sub_token 1 [llength $sub_token]]
            set value [join $sub_token "="]

            set ret $value
            break
         }
      }
   }
   return $ret
}

proc jsv_sub_add_param {suffix sub_param {sub_value ""}} {
   set name "jsv_param_$suffix"

   global $name
   set exists [llength [info globals $name]]
   if {$exists == 1} {
      set token_list [jsv_split_subparams [set $name]]
   } else {
      set token_list {} 
   }
   set new_token_list {}
   set new_sub_value {}
   set found 0

   # check all subelements and replace the value if element already exists
   foreach token $token_list {
      set sub_token [split $token "="]
      set sub_var [lindex $sub_token 0]

      if {[string compare $sub_param $sub_var] == 0} {
         set found 1
         set new_sub_value $sub_value
      } else {
         set new_sub_value [join [lrange $sub_token 1 [llength $sub_token]] "="]
      }
      if {[string compare "" $new_token_list] == 0} {
         if {[string compare "" $new_sub_value] == 0} {
            set new_token_list "${sub_var}"
         } else {
            set new_token_list "${sub_var}=$new_sub_value"
         }
      } else {
         if {[string compare "" $new_sub_value] == 0} {
            set new_token_list "${new_token_list},${sub_var}"
         } else {
            set new_token_list "${new_token_list},${sub_var}=$new_sub_value"
         }
      }
   }

   # if element was not found and replaced then we can add it here
   if {$found == 0} {
      set sub_var $sub_param
      set new_sub_value $sub_value
      if {[string compare "" $new_token_list] == 0} {
         if {[string compare "" $new_sub_value] == 0} {
            set new_token_list "${sub_var}"
         } else {
            set new_token_list "${sub_var}=$new_sub_value"
         }
      } else {
         if {[string compare "" $new_sub_value] == 0} {
            set new_token_list "${new_token_list},${sub_var}"
         } else {
            set new_token_list "${new_token_list},${sub_var}=$new_sub_value"
         }
      }
       
   } 
   
   # set the new value
   set $name $new_token_list
   jsv_send_command "PARAM $suffix $new_token_list"
}

proc jsv_sub_del_param {suffix sub_param} {
   set name "jsv_param_$suffix"

   global $name
   set exists [llength [info globals $name]]
   if {$exists == 1} {
      set token_list [jsv_split_subparams [set $name]]
   } else {
      set token_list {} 
   }
   set new_token_list {}
   set new_sub_value {}

   # check all subelements and replace the value if element already exists
   foreach token $token_list {
      set sub_token [split $token "="]
      set sub_var [lindex $sub_token 0]
      set found 0

      if {[string compare $sub_param $sub_var] == 0} {
         set found 1
      } else {
         set new_sub_value [join [lrange $sub_token 1 [llength $sub_token]] "="]
      }
      if {$found == 0} {
         if {[string compare "" $new_token_list] == 0} {
            if {[string compare "" $new_sub_value] == 0} {
               set new_token_list "${sub_var}"
            } else {
               set new_token_list "${sub_var}=$new_sub_value"
            }
         } else {
            if {[string compare "" $new_sub_value] == 0} {
               set new_token_list "${new_token_list},${sub_var}"
            } else {
               set new_token_list "${new_token_list},${sub_var}=$new_sub_value"
            }
         }
      }
   }
   # set the new value
   set $name $new_token_list
   jsv_send_command "PARAM $suffix $new_token_list"
}

## @brief Handle START: forget the previous job, call jsv_on_start and answer STARTED
#
# @return none
proc jsv_handle_start_command {} {
   global state

   if {[string compare "initialized" $state] == 0} {
      # CS-3415: the process serves many jobs, nothing of an earlier one may be seen
      jsv_clear_params
      jsv_clear_envs
      jsv_on_start
      jsv_send_command "STARTED"
      set state "started"
   } else {
      jsv_send_command "ERROR JSV script got START command but is in state $state"
   }
}

proc jsv_handle_begin_command {} {
   global state

   if {[string compare "started" $state] == 0} {
      set state "verifying"
      jsv_on_verify
      jsv_clear_params
      jsv_clear_envs
   } else {
      jsv_send_command "ERROR JSV script got BEGIN command but is in state $state"
   }
}

## @brief Handle a PARAM line of the client or qmaster: store the parameter of the job
#
# @param param the name of the parameter
# @param value its value
# @return none
proc jsv_handle_param_command {param value} {
   global state

   if {[string compare "started" $state] == 0} {
      set variable jsv_param_$param

      global $variable 
      set $variable $value
      jsv_remember_param $param
   } else {
      jsv_send_command "ERROR JSV script got PARAM command but is in state $state"
   }
}

## @brief Handle an ENV line of the client or qmaster: store the environment variable of the job
#
# @param action ADD; other actions are ignored
# @param param the name of the variable
# @param value its value, escaped (CS-3315)
# @return none
proc jsv_handle_env_command {action param value} {
   global jsv_all_envs
   global jsv_env_decode_map
   global state

   if {[string compare "started" $state] == 0} {
      if {[string compare "ADD" $action] == 0} {
         set variable jsv_env_$param

         jsv_remember_env $param
         global $variable
         # CS-3315: the value arrives escaped, the JSV sees the real one
         set $variable [string map $jsv_env_decode_map $value]
      } 
   } else {
      jsv_send_command "ERROR JSV script got ENV command but is in state $state"
   }
}

proc jsv_send_command {args} {
   set command [lindex $args 0]

   # CS-3322: a value with a line break would add protocol lines of its own;
   # such a line is never sent, the JSV reports an error and the job is rejected
   if {[string first "\n" $command] >= 0 || [string first "\r" $command] >= 0} {
      jsv_script_log "refusing to send a line with a line break"
      set command "ERROR JSV script tried to send a value with a line break"
   }
   puts $command
   flush stdout
   jsv_script_log "<<< $command"
}

proc jsv_send_env {args} {
   jsv_send_command "SEND ENV"
}

proc jsv_accept {args} {
   global state

   if {[string compare "verifying" $state] == 0} {
      set message [lindex $args 0]

      jsv_send_command "RESULT STATE ACCEPT $message"
      set state "initialized"
   } else {
      jsv_send_command "ERROR JSV script will send RESULT command but is in state $state"
   }
}

proc jsv_correct {args} {
   global state

   if {[string compare "verifying" $state] == 0} {
      set message [lindex $args 0]

      jsv_send_command "RESULT STATE CORRECT $message"
      set state "initialized"
   } else {
      jsv_send_command "ERROR JSV script will send RESULT command but is in state $state"
   }
}

proc jsv_reject {args} {
   global state

   if {[string compare "verifying" $state] == 0} {
      set message [lindex $args 0]

      jsv_send_command "RESULT STATE REJECT $message"
      set state "initialized"
   } else {
      jsv_send_command "ERROR JSV script will send RESULT command but is in state $state"
   }
}

proc jsv_reject_wait {args} {
   global state

   if {[string compare "verifying" $state] == 0} {
      set message [lindex $args 0]

      jsv_send_command "RESULT STATE REJECT_WAIT $message"
      set state "initialized"
   } else {
      jsv_send_command "ERROR JSV script will send RESULT command but is in state $state"
   }
}

proc jsv_script_log {args} {
   global logging_enabled
   global logfile

   if {[string compare "true" $logging_enabled] == 0} {
      # CS-3311: the log holds job data. It is created for the JSV's user only (0600), and
      # written only if it is a regular file of the JSV's user, not a symbolic link.
      # file lstat also sees a dangling symbolic link, which file exists does not
      if {![catch {file lstat $logfile log_stat}] && ($log_stat(type) != "file" || ![file owned $logfile])} {
         return
      }
      if {[catch {open $logfile {WRONLY CREAT APPEND} 0600} fd]} {
         return
      }

      puts $fd [lindex $args 0]
      close $fd
   }
}

proc jsv_log_info {args} {
   jsv_send_command "LOG INFO $args"
}

proc jsv_log_warning {args} {
   jsv_send_command "LOG WARNING $args"
}

proc jsv_log_error {args} {
   jsv_send_command "LOG ERROR $args"
}

proc jsv_main {} {
   global quit
   global sge_arch
   global argv0

   set date_time [clock format [clock seconds]]
   jsv_script_log "$argv0 started on $date_time"
   jsv_script_log ""
   jsv_script_log "This file contains logging output from a GE JSV script. Lines beginning"
   jsv_script_log "with >>> contain the data which was send by a command line client or"
   jsv_script_log "sge_qmaster to the JSV script. Lines beginning with <<< contain data"
   jsv_script_log "which is send from this JSV script to the client or sge_qmaster"
   jsv_script_log ""


   # do as long as pipe is not closed and we get no quit command 
   while {[eof stdin] == 0 && [string compare "false" $quit] == 0} {
      gets stdin input

      if {[string compare "" $input] == 0} {
         # empty lines will be ignored
      } else {
         set arguments [split $input " "]
         set first [lindex $arguments 0] 
         set second [lindex $arguments 1] 
         set remaining [lrange $arguments 2 [llength $arguments]]
   
         jsv_script_log ">>> $input"

         if {[string compare "QUIT" "$first"] == 0} {
            set quit "true"
         } elseif {[string compare "PARAM" $first] == 0} {
            # hand over the rest of the line as the string it arrived as. Taking the
            # list representation of it instead puts braces around a value which
            # contains a bracket, the way a resource map request does in
            # "gpu=2[same=id]", and every reader of the parameter sees them.
            jsv_handle_param_command "$second" [join [lrange $arguments 2 end] " "]
         } elseif {[string compare "ENV" $first] == 0} {
            # the value is the rest of the line as the string it arrived as, see PARAM
            set third [lindex $arguments 2]
            jsv_handle_env_command "$second" "$third" [join [lrange $arguments 3 end] " "]
         } elseif {[string compare "START" $first] == 0} {
            jsv_handle_start_command 
         } elseif {[string compare "BEGIN" $first] == 0} {
            jsv_handle_begin_command 
         } elseif {[string compare "SHOW" $first] == 0} {
            jsv_show_params
            jsv_show_envs
         } else {
            jsv_send_command "ERROR JSV script got unknown command \"$first\""
         }
      }
   }

   set date_time [clock format [clock seconds]]
   jsv_script_log "$argv0 is terminating on $date_time"
}
