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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/
/** @file
 * @brief The `name value` configuration file passed from execd to shepherd
 *
 * Holds one global list of name/value pairs, read with #read_config and
 * queried with #get_conf_val and friends. #replace_params expands `$variable`
 * references in a string against that list, restricted to a whitelist of
 * variable names — the `..._variables` arrays in this file are those
 * whitelists, one per context (pe start, prolog/epilog, checkpointing, …).
 *
 * @note MT-NOTE: this module is not MT safe — the configuration list, the
 *       error buffer and the error callback are all global. It is only used
 *       in execd and shepherd, which are single-threaded here.
 */

#include <cstdio>
#include <cstring>
#include <cctype>
#include <optional>
#include <string>
#include <unordered_map>

#include "uti/config_file.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_io.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/ocs_CEntry.h"

#include "msg_daemons_common.h"


/// Last error text stored by #set_error; shared by every caller in the process
char err_msg[MAX_STRING_SIZE] = {'0'};

/**
 * @brief Store an error text in the global #err_msg buffer
 *
 * Truncates to the buffer size. A nullptr @p err_str leaves the previous text
 * in place rather than clearing it.
 *
 * @param err_str the text to store
 */
void set_error(const char *err_str) {
   if (err_str) {
      sge_strlcpy(err_msg, err_str, sizeof(err_msg));
   }
}

/**
 * @brief The configuration entries, by name
 *
 * The value is std::nullopt when the line had no value. An entry that is added again replaces the
 * former value, so a name occurs only once; the getters return pointers into the stored values.
 *
 * @note MT-NOTE: not MT safe, the configuration is global; it is only used in execd and shepherd
 */
static std::unordered_map<std::string, std::optional<std::string>> config_entries;

/**
 * @brief The value of an entry as the modifiable C string the getters return
 *
 * @param value the stored value of the entry
 * @return the value, or nullptr when the entry has none; owned by the entry, valid until the entry is
 *         replaced or the configuration is deleted
 */
static char *
entry_value(std::optional<std::string> &value) {
   return value ? value->data() : nullptr;
}

/**
 * @brief Find an entry by name
 *
 * @param name the name to look for
 * @return the stored value of the entry, or nullptr when there is no such entry
 */
static std::optional<std::string> *
ocs_find_conf_entry(const char *name) {
   const auto it = config_entries.find(name);
   return it != config_entries.end() ? &it->second : nullptr;
}

/// Variables #replace_params accepts in a parallel environment's start and stop methods
const char *pe_variables[] = {
        "sge_root",
        "sge_cell",
        "pe_hostfile",
        "host",
        "job_owner",
        "job_id",
        "job_name",
        "pe",
        "pe_slots",
        "processors",
        "queue",
        "stdin_path",
        "stdout_path",
        "stderr_path",
        "merge_stderr",
        "fs_stdin_host",
        "fs_stdin_path",
        "fs_stdin_tmp_path",
        "fs_stdin_file_staging",
        "fs_stdout_host",
        "fs_stdout_path",
        "fs_stdout_tmp_path",
        "fs_stdout_file_staging",
        "fs_stderr_host",
        "fs_stderr_path",
        "fs_stderr_tmp_path",
        "fs_stderr_file_staging",
        nullptr
};

/// Variables #replace_params accepts in prolog and epilog scripts
const char *prolog_epilog_variables[] = {
        "sge_root",
        "sge_cell",
        "host",
        "job_owner",
        "job_id",
        "ja_task_id",
        "job_name",
        "processors",
        "queue",
        "stdin_path",
        "stdout_path",
        "stderr_path",
        "merge_stderr",
        "fs_stdin_host",
        "fs_stdin_path",
        "fs_stdin_tmp_path",
        "fs_stdin_file_staging",
        "fs_stdout_host",
        "fs_stdout_path",
        "fs_stdout_tmp_path",
        "fs_stdout_file_staging",
        "fs_stderr_host",
        "fs_stderr_path",
        "fs_stderr_tmp_path",
        "fs_stderr_file_staging",
        nullptr
};


/// Variables #replace_params accepts in a parallel environment's allocation rule
const char *pe_alloc_rule_variables[] = {
        "pe_slots",
        "fill_up",
        "round_robin",
        nullptr
};

/// Variables #replace_params accepts in the methods of a checkpointing environment
const char *ckpt_variables[] = {
        "sge_root",
        "sge_cell",
        "host",
        "job_owner",
        "job_id",
        "job_name",
        "queue",
        "job_pid",
        "ckpt_dir",
        "ckpt_signal",
        nullptr
};

/// Variables #replace_params accepts in the path of a load sensor
const char *load_sensor_variables[] = {
        "sge_root",
        "sge_cell",
        "host",
        nullptr
};

/// Variables #replace_params accepts in a queue's suspend, resume and terminate methods
const char *ctrl_method_variables[] = {
        "sge_root",
        "sge_cell",
        "host",
        "job_owner",
        "job_id",
        "job_name",
        "queue",
        "job_pid",
        nullptr
};

/// Callback invoked with an error text, or nullptr to discard errors silently
void (*config_errfunc)(const char *) = nullptr;

/**
 * @brief Read a configuration file into the global list
 *
 * Discards the current list first, so this replaces rather than merges. Lines
 * can have any length, they are read with ocs_read_line(): empty lines are
 * skipped and so is the leading whitespace of a line, tabs included. Each line
 * is split into a name and a value at the first space or `=`, the separators in
 * front of the name are skipped; a line with no separator becomes an entry with
 * a nullptr value, and so does a name followed by one separator only. A line
 * made of blanks and `=` only is skipped.
 *
 * @param fname the file to read
 * @return 0 on success, 1 if the file could not be opened or closed (`errno`
 *         is valid)
 *
 * @note MT-NOTE: read_config() is not MT safe
 */
int read_config(const char *fname) {
   delete_config();

   FILE *fp = fopen(fname, "r");
   if (fp == nullptr) {
      return 1;
   }

   std::string line;
   // the name as a C string for add_config_entry(), which copies it
   std::string name;
   while (ocs_read_line(fp, line)) {
      // c_str(): a NUL byte in the file ends the line, as it did with fgets()
      ocs::uti::Tokenizer tok{line.c_str(), " ="};
      const auto name_token = tok.next();
      if (!name_token) {
         continue;
      }
      name.assign(*name_token);
      const std::optional<std::string> value = tok.next_string("");

      add_config_entry(name.c_str(), value ? value->c_str() : nullptr);
   }
   FCLOSE(fp);

   return 0;
   FCLOSE_ERROR:
   return 1;
}

/**
 * @brief Add one entry to the configuration, replacing an entry of the same name
 *
 * Both strings are copied. Unlike #set_conf_val, a nullptr @p value is stored as an entry without a
 * value. A value returned by the getters for @p name before is no longer valid afterwards.
 *
 * @param name the entry name
 * @param value the entry value, or nullptr for a name without a value
 */
void add_config_entry(const char *name, const char *value) {
   // the value is copied before the map changes, so it may point into another entry
   std::optional<std::string> new_value;
   if (value != nullptr) {
      new_value = value;
   }
   config_entries.insert_or_assign(name, std::move(new_value));
}

/**
 * @brief Look up a configuration value, reporting a miss as an error
 *
 * A missing entry is passed to #config_errfunc. Use #search_conf_val when a
 * miss is expected and should stay silent.
 *
 * @param name the entry name
 * @return the value, or nullptr when there is no such entry; owned by the
 *         configuration, do not free
 */
char *get_conf_val(const char *name) {
   if (auto *value = ocs_find_conf_entry(name); value != nullptr) {
      return entry_value(*value);
   }

   char err_str[MAX_STRING_SIZE];
   snprintf(err_str, sizeof(err_str), MSG_CONF_NOCONFVALUE_S, name);
   if (config_errfunc) {
      config_errfunc(err_str);
   }
   return nullptr;
}

/**
 * @brief Set a configuration value, adding the entry if it is missing
 *
 * Does nothing when either argument is nullptr.
 *
 * @param name the entry name
 * @param value the new value, which is copied
 */
void set_conf_val(const char *name, const char *value) {
   if (name == nullptr || value == nullptr) {
      return;
   }

   if (auto *stored = ocs_find_conf_entry(name); stored != nullptr) {
      /* avoid overwriting by itself */
      if (entry_value(*stored) != value) {
         *stored = value;
      }
   } else {
      add_config_entry(name, value);
   }
}

/**
 * @brief Report a configuration value that should be a number but is none
 *
 * The text goes to #config_errfunc, like a missing entry in #get_conf_val. Used by #get_conf_number.
 *
 * @param name the entry name
 * @param value the value that is no number
 */
void config_report_no_number(const char *name, const char *value) {
   char err_str[MAX_STRING_SIZE];
   snprintf(err_str, sizeof(err_str), MSG_CONF_NONUMBERCONFVALUE_SS, name, value);
   if (config_errfunc) {
      config_errfunc(err_str);
   }
}

/**
 * @brief Look up a configuration value without reporting a miss
 *
 * @param name the entry name
 * @return the value, or nullptr when there is no such entry; owned by the
 *         configuration, do not free
 */
char *search_conf_val(const char *name) {
   if (auto *value = ocs_find_conf_entry(name); value != nullptr) {
      return entry_value(*value);
   }
   return nullptr;
}

/**
 * @brief Look up a configuration value, treating `"none"` as absent
 *
 * @param name the entry name
 * @return the value, or nullptr when there is no such entry or its value is
 *         `"none"` in any capitalisation; owned by the list, do not free
 */
char *search_nonone_conf_val(const char *name) {
   char *s;

   s = search_conf_val(name);
   if (s != nullptr && strcasecmp(NONE_STR, s) == 0) {
      return nullptr;
   } else {
      return s;
   }
}

/**
 * @brief Release every entry of the configuration
 */
void delete_config() {
   config_entries.clear();
}

/*!
 * @brief Check whether a configured script path is absolute.
 *
 * A script path in a configuration, e.g. of a prolog, a load_sensor or a suspend_method, is
 * absolute if it starts with a "/" or with "$sge_root/". The special variable $sge_root is
 * expanded to the absolute path of the product root directory. $sge_root alone is not a
 * script path, it names a directory.
 *
 * @param path The path of the script, without a user@ prefix.
 * @return true if the path starts with a "/" or with "$sge_root/", false otherwise.
 */
bool config_is_absolute_script_path(const char *path) {
   static constexpr char sge_root_prefix[] = "$sge_root/";

   if (path == nullptr) {
      return false;
   }
   return path[0] == '/' || strncmp(path, sge_root_prefix, sizeof(sge_root_prefix) - 1) == 0;
}

/**
 * @brief Check or expand `$variable` references in a string
 *
 * A variable starts with `$` and its name continues for as long as the
 * characters are alphanumeric or `_`.
 *
 * The function has two modes, selected by @p dst:
 * - **validate only** (@p dst is nullptr) — checks that every variable in
 *   @p src is allowed, without consulting the configuration list
 * - **expand** — additionally looks each variable up in the configuration list
 *   and stores the result in @p dst
 *
 * The expansion has no length limit: the values of path variables come from the
 * user and may add up to more than any fixed buffer (CS-3282).
 *
 * @param src the string to check or expand; nullptr is treated as empty
 * @param dst receives the expanded string, or nullptr to only validate; on an
 *        error it is left empty
 * @param allowed nullptr-terminated array of permitted variable names, or
 *        nullptr to permit every name in the configuration list
 * @return 0 on success; 1 for a syntax error or a variable that is not in
 *         @p allowed (a damaged pe or ckpt definition); -1 for a variable that
 *         is allowed but missing from the configuration list (a damaged execd)
 *
 * @todo config_file should not be part of libuti, but this is necessary due to
 *       dependencies with other modules. replace_params calls a function
 *       checking if a config value is available, but this should only be
 *       called in shepherd; qmaster calls replace_params too and has no config
 *       list. Solution: pass a function pointer for the checking function,
 *       nullptr from qmaster. replace_params could then move to sge_string and
 *       config_file to libspool.
 */
int replace_params(const char *src, std::string *dst, const char **allowed) {
   char err_str[MAX_STRING_SIZE];
   const bool just_check = dst == nullptr;

   if (!just_check) {
      dst->clear();
   }

   // a nullptr src is treated as an empty string
   const char *sp = src != nullptr ? src : "";
   while (*sp) {
      if (*sp != '$') {
         if (!just_check) {
            *dst += *sp;
         }
         sp++;
         continue;
      }

      // eat '$', the name continues while the characters are alphanumeric or '_'
      sp++;
      size_t name_len = 0;
      while (isalnum(static_cast<unsigned char>(sp[name_len])) || sp[name_len] == '_') {
         name_len++;
      }

      if (name_len == 0) {
         snprintf(err_str, sizeof(err_str), SFNMAX, MSG_CONF_ATLEASTONECHAR);
         if (config_errfunc) {
            config_errfunc(err_str);
         }
         if (!just_check) {
            dst->clear();
         }
         return 1;
      }

      // a name longer than 255 characters is rejected, as it always was
      if (name_len > 255) {
         snprintf(err_str, sizeof(err_str), MSG_CONF_REFVAR_S, sp);
         if (config_errfunc) {
            config_errfunc(err_str);
         }
         if (!just_check) {
            dst->clear();
         }
         return 1;
      }

      const std::string name(sp, name_len);
      sp += name_len;

      // check if this variable is allowed - it may be known by us but not by the user
      if (allowed != nullptr) {
         const char **spp = allowed;
         while (*spp != nullptr && name != *spp) {
            spp++;
         }
         if (*spp == nullptr) {
            snprintf(err_str, sizeof(err_str), MSG_CONF_UNKNOWNVAR_S, name.c_str());
            if (config_errfunc) {
               config_errfunc(err_str);
            }
            if (!just_check) {
               dst->clear();
            }
            return 1;
         }
      }

      if (!just_check) {
         // the variable must be in the configuration, get_conf_val() reports a miss
         const char *value = get_conf_val(name.c_str());
         if (value == nullptr) {
            dst->clear();
            return -1;
         }
         *dst += value;
      }
   }

   return 0;
}

/**
 * @brief Read a `variable=<time>` setting out of a parameter string
 *
 * @param input the parameter string to inspect
 * @param variable the name to look for, matched case-insensitively
 * @param[out] value the parsed number of seconds; set to 0 when @p input
 *        carries the name without a value, and when the value does not parse
 * @return true when @p input sets @p variable and the value parsed, false when
 *         the name is absent or its value is not a valid time
 */
bool parse_time_param(const char *input, const char *variable, uint32_t *value) {
   DENTER(BASIS_LAYER);

   bool ret = false;

   if (input != nullptr && variable != nullptr && value != nullptr) {
      int var_len = strlen(variable);

      /* Test that 'variable' is the left side of the = in 'input.' */
      /* We don't have to guard against an overrun in input[var_len] because we
       * know that input is at least as long as var_len when we pass the
       * strncasecmp(), so the worst that input[var_len] could be is \0. */
      if ((strncasecmp(input, variable, var_len) == 0) &&
          ((input[var_len] == '=') || (input[var_len] == '\0'))) {
         const char *s;

         /* yes, this variable is set */
         ret = true;

         /* search position of = */
         s = strchr(input, '=');

         /* only boolean variable contained in input -> value = true */
         if (s == nullptr) {
            *value = 0;
         } else {
            /* skip = */
            s++;

            if (!extended_parse_ulong_val(nullptr, value, ocs::CEntry::Type::TIME, s, 0, false)) {
               *value = 0;
               ret = false;
            }
         }

         DPRINTF("%s = " sge_u32 "\n", variable, *value);
      }
   }

   DRETURN(ret);
}


/**
 * @brief Read a `variable=<bool>` setting out of a parameter string
 *
 * The name on its own, with no `=`, counts as true — that is how these
 * parameters are usually written.
 *
 * @param input the parameter string to inspect
 * @param variable the name to look for, matched case-insensitively
 * @param[out] value true for `1` or `true` in any capitalisation and for the
 *        bare name, false for anything else
 * @return true when @p input sets @p variable
 */
bool parse_bool_param(const char *input, const char *variable, bool *value) {
   DENTER(BASIS_LAYER);

   bool ret = false;

   if (input != nullptr && variable != nullptr && value != nullptr) {
      int var_len = strlen(variable);

      /* 
       * Test that 'variable' is the left side of the = in 'input' or
       * 'input' only contains 'variable'.
       * We don't have to guard against an overrun in input[var_len] because we
       * know that input is at least as long as var_len when we pass the
       * strncasecmp(), so the worst that input[var_len] could be is \0. 
       */
      if ((strncasecmp(input, variable, var_len) == 0) &&
          ((input[var_len] == '=') || (input[var_len] == '\0'))) {
         const char *s;

         /* yes, this variable is set */
         ret = true;

         /* search position of = */
         s = strchr(input, '=');

         /* only boolean variable contained in input -> value = true */
         if (s == nullptr) {
            *value = true;
         } else {
            /* skip = */
            s++;
            /* parse value */
            if (*s == '1' || strcasecmp(s, "true") == 0) {
               *value = true;
            } else {
               *value = false;
            }
         }

         DPRINTF("%s = %s\n", variable, *value ? "true" : "false");
      }
   }

   DRETURN(ret);
}

/**
 * @brief Read a `variable=<number>` setting out of a parameter string
 *
 * @param input the parameter string to inspect
 * @param variable the name to look for, matched case-insensitively
 * @param[out] value the parsed number; set to 0 when @p input carries the name
 *        without a value, and when the value does not parse
 * @param type how to interpret the value, e.g. a plain integer or a memory size
 * @return true when @p input sets @p variable
 */
bool parse_int_param(const char *input, const char *variable, int *value, ocs::CEntry::Type type) {
   DENTER(BASIS_LAYER);

   bool ret = false;

   if (input != nullptr && variable != nullptr && value != nullptr) {
      int var_len = strlen(variable);

      if ((strncasecmp(input, variable, var_len) == 0) &&
          ((input[var_len] == '=') || (input[var_len] == '\0'))) {
         const char *s;

         /* yes, this variable is set */
         ret = true;

         /* search position of = */
         s = strchr(input, '=');

         /* no value contained in input -> value = 0 */
         if (s == nullptr) {
            *value = 0;
         } else {
            uint32_t new_value;
            /* skip = */
            s++;
            /* parse value */
            if (parse_ulong_val(nullptr, &new_value, type, s)) {
               *value = new_value;
            } else {
               *value = 0;
            }
         }

         DPRINTF("%s = %d\n", variable, *value);
      }
   }

   DRETURN(ret);
}
/**
 * @brief Read a `variable=<text>` setting out of a parameter string
 *
 * @param input the parameter string to inspect
 * @param variable the name to look for, matched case-insensitively
 * @param[out] value the text after the `=`; left untouched when @p input
 *        carries the name without a value
 * @return true when @p input sets @p variable
 */
bool parse_string_param(const char *input, const char *variable, std::string &value) {
   DENTER(BASIS_LAYER);

   bool ret = false;

   if (input != nullptr && variable != nullptr) {
      int var_len = strlen(variable);

      /* Test that 'variable' is the left side of the = in 'input.' */
      /* We don't have to guard against an overrun in input[var_len] because we
       * know that input is at least as long as var_len when we pass the
       * strncasecmp(), so the worst that input[var_len] could be is \0. */
      if ((strncasecmp(input, variable, var_len) == 0) &&
          ((input[var_len] == '=') || (input[var_len] == '\0'))) {
         const char *s;

         /* yes, this variable is set */
         ret = true;

         /* search position of = */
         s = strchr(input, '=');

         // if there is a valid string, copy it
         if (s != nullptr) {
            /* skip = */
            s++;
            value = s;
         }

         DPRINTF("%s = %s\n", variable, value.c_str());
      }
   }

   DRETURN(ret);
}

