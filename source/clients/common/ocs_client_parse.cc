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
 * @brief Command line handling every client shares: option parsing and the standard error paths
 */
#include <pwd.h>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <unistd.h>

#include "uti/sge_io.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_dstring.h"
#include "uti/sge_string.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/parse.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_SPA.h"
#include "tom/ocs_Element.h"

#include "msg_clients_common.h"
#include "msg_common.h"
#include "ocs_client_parse.h"
#include "ocs_parse_job.h"
#include "parse_qsub.h"
#include "sge_options.h"

static std::optional<std::string> get_cwd_defaults_file_path(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
static void append_opts_from_default_files(uint32_t prog_number, ocs::tom::ListPtr<ocs::tom::SPA> &cmdline,
                                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list, char **envp,
                                           const std::vector<std::string> &def_files);

/**
 * @brief Parse default files
 *
 * This function reads the 3 defaults files if they exist and parses them
 * into an options list.
 *
 * @param prog_number the client reading the defaults, which decides which files are read
 * @param cell_root the cell directory, where the cluster-wide file lives
 * @param user the user whose home directory holds the second file
 * @param cmdline the option list (`SPA`) to append to; created if it is
 *                an empty handle and the files hold any options
 * @param answer_list receives warnings; none of these stops the parse:
 *                    `STATUS_ENOSUCHUSER` (no passwd entry for the user),
 *                    `STATUS_EDISK` (home or current directory unreadable, or
 *                    the file could not be opened), `STATUS_EEXIST` and
 *                    `STATUS_EUNKNOWN` (from #parse_script_file, which may
 *                    return others as well)
 * @param envp environment pointer
 *
 * @note MT-NOTE: opt_list_append_opts_from_default_files() is MT safe
 */
void opt_list_append_opts_from_default_files(const uint32_t prog_number, const char *cell_root, const char *user,
                                             ocs::tom::ListPtr<ocs::tom::SPA> &cmdline,
                                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list, char **envp) {
   DENTER(TOP_LAYER);

   if (answer_list != nullptr) {
      answer_list->reset();
   }

   /* the sge root defaults file */
   std::string req_file;
   get_root_file_path(req_file, cell_root, SGE_COMMON_DEF_REQ_FILE);
   std::vector<std::string> def_files;
   def_files.reserve(3);
   def_files.emplace_back(req_file);

   /*
    * the defaults file in the user's home directory
    */
   // on failure req_file is empty, as before
   get_user_home_file_path(req_file, SGE_HOME_DEF_REQ_FILE, user, answer_list);
   def_files.emplace_back(req_file);

   /*
    * the defaults file in the current working directory, if it can be determined
    */
   if (std::optional<std::string> cwd_file = get_cwd_defaults_file_path(answer_list)) {
      def_files.push_back(std::move(*cwd_file));
   }

   /*
    * now read all the defaults files, unaware of where they came from
    */
   append_opts_from_default_files(prog_number, cmdline, answer_list, envp, def_files); /* MT-NOTE !!!! */

   DRETURN_VOID;
}


/**
 * @brief Get absolut path name to file in user
 *
 * This function returns the path to the file in the user's home
 * directory
 *
 * @param absolut_filename receives the computed absolute file name; it is replaced, cleared on failure and
 *        left untouched for a nullptr @p filename
 * @param filename file name; nullptr fails
 * @param user user name
 * @param answer_list receives warnings; none of these stops the parse:
 *                    `STATUS_ENOSUCHUSER` (no passwd entry for the user),
 *                    `STATUS_EDISK` (home or current directory unreadable, or
 *                    the file could not be opened), `STATUS_EEXIST` and
 *                    `STATUS_EUNKNOWN` (from #parse_script_file, which may
 *                    return others as well)
 *
 * @return true when @p absolut_filename holds the path, false otherwise
 *
 * @note MT-NOTE: get_user_home_file_path() is MT safe
 */
bool get_user_home_file_path(std::string &absolut_filename, const char *filename, const char *user,
                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   if (filename == nullptr) {
      DRETURN(false);
   }

   absolut_filename.clear();

   if (get_user_home(absolut_filename, user, answer_list)) {
      absolut_filename.push_back('/');
      absolut_filename.append(filename);
      DRETURN(true);
   }

   DRETURN(false);
}

/**
 * @brief Get the absolute path of a file in the user's home directory into a dstring
 *
 * Bridge for the callers in libs/procedure that still pass a dstring; see the std::string form.
 *
 * @param absolut_filename receives the absolute file name; it is cleared on failure; nullptr fails
 * @param filename file name; nullptr fails
 * @param user user name
 * @param answer_list receives warnings, as for the std::string form
 *
 * @return true when @p absolut_filename holds the path, false otherwise
 *
 * @note MT-NOTE: get_user_home_file_path() is MT safe
 */
bool get_user_home_file_path(dstring *absolut_filename, const char *filename, const char *user,
                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   if (absolut_filename == nullptr || filename == nullptr) {
      return false;
   }

   std::string path;
   const bool ret = get_user_home_file_path(path, filename, user, answer_list);
   if (ret) {
      sge_dstring_copy_string(absolut_filename, path.c_str());
   } else {
      sge_dstring_clear(absolut_filename);
   }
   return ret;
}

/**
 * @brief Find cwd default file path
 *
 * This function returns the path of the defaults file in the current working
 * directory
 *
 * @param answer_list receives `STATUS_EDISK` when the current working directory cannot be read
 * @return the path of the defaults file in the current working directory, no value if the
 *         current working directory cannot be determined
 */
static std::optional<std::string> get_cwd_defaults_file_path(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   char cwd[SGE_PATH_MAX + 1];
   if (!getcwd(cwd, sizeof(cwd))) {
      char str[MAX_STRING_SIZE];
      snprintf(str, sizeof(str), SFNMAX, MSG_FILE_CANTREADCURRENTWORKINGDIR);
      answer_list_add(answer_list, str, STATUS_EDISK, ANSWER_QUALITY_ERROR);
      DRETURN(std::nullopt);
   }

   std::string file{cwd};
   if (!file.empty() && file.back() != '/') {
      file += '/';
   }
   file += SGE_HOME_DEF_REQ_FILE;
   DRETURN(std::optional<std::string>{std::move(file)});
}

/**
 * @brief Parse default files
 *
 * This function reads the defaults files named in def_files if they
 * exist and parses them into an options list. A file that names the same file as an
 * earlier entry is read only once.
 *
 * @param prog_number the client reading the defaults, which decides which files are read
 * @param cmdline the option list (`SPA`) to append to; created if it is
 *                an empty handle and the files hold any options
 * @param answer_list receives warnings; none of these stops the parse:
 *                    `STATUS_ENOSUCHUSER` (no passwd entry for the user),
 *                    `STATUS_EDISK` (home or current directory unreadable, or
 *                    the file could not be opened), `STATUS_EEXIST` and
 *                    `STATUS_EUNKNOWN` (from #parse_script_file, which may
 *                    return others as well)
 * @param envp environment pointer
 * @param def_files paths to default files
 */
static void append_opts_from_default_files(const uint32_t prog_number, ocs::tom::ListPtr<ocs::tom::SPA> &cmdline,
                                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list, char **envp,
                                           const std::vector<std::string> &def_files) {
   DENTER(TOP_LAYER);
   SGE_STRUCT_STAT buf{};
   int do_exit = 0;

   for (size_t i = 0; i < def_files.size(); i++) {
      const char *pstr = def_files[i].c_str();
      if (SGE_STAT(pstr, &buf) < 0) {
         DPRINTF("-- defaults file %s does not exist\n", pstr);
         continue;
      }

      int already_read = 0;
      for (size_t j = 0; j < i; j++) {
         const char *ppstr = def_files[j].c_str();
         if (!sge_filecmp(ppstr, pstr)) {
            DPRINTF("-- skipping %s as defaults file - already read as %s\n", pstr, ppstr);
            already_read = 1;
            break;
         }
      }
      if (already_read) {
         continue;
      }
      DPRINTF("-- defaults file: %s\n", pstr);

      auto alp = parse_script_file(prog_number, pstr, "", cmdline, envp, FLG_HIGHER_PRIOR | FLG_USE_NO_PSEUDOS);

      for (const auto aep : *alp) {
         uint32_t status;
         answer_quality_t quality;

         status = aep.get<AN_status>();
         quality = (answer_quality_t)aep.get<AN_quality>();

         if (quality == ANSWER_QUALITY_ERROR) {
            DPRINTF("%s", aep.get<AN_text>());
            if (status == STATUS_EDISK) {
               /*
               ** we turn this error into a warning here
               */
               quality = ANSWER_QUALITY_WARNING;
            } else {
               do_exit = 1;
            }
         } else {
            DPRINTF("Warning: Error: %s\n", aep.get<AN_text>());
         }
         answer_list_add(answer_list, aep.get<AN_text>(), status, quality);
      }
      alp.reset();

      if (do_exit) {
         DRETURN_VOID;
      }
   }

   DRETURN_VOID;
}
/**
 * @brief Parse opts from cmd line
 *
 * Parse options from the qsub commandline given by "argv" and store
 * the parsed objects in "opts_cmdline". If an error occures store
 * the error/warning messages in the "answer_list".
 * "envp" is a pointer to the process environment.
 *
 * @param prog_number the client being parsed for, which decides the option set
 * @param opts_cmdline command line options (`SPA`); created if it is an empty handle
 * @param answer_list AN list
 * @param argv Argumente
 * @param envp Environment
 */
void opt_list_append_opts_from_qsub_cmdline(const uint32_t prog_number, ocs::tom::ListPtr<ocs::tom::SPA> &opts_cmdline,
                                            ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char **argv,
                                            char **envp) {
   DENTER(TOP_LAYER);
   if (answer_list != nullptr) {
      answer_list->reset();
   }
   *answer_list = ocs_parse_cmdline(prog_number, argv, envp, opts_cmdline, FLG_USE_PSEUDOS);
   DRETURN_VOID;
}


/**
 * @brief Parse opts from cmd line
 *
 * Parse options from the qalter commandline given by "argv" and store
 * the parsed objects in "opts_cmdline". If an error occures store
 * the error/warning messages in the "answer_list".
 * "envp" is a pointer to the process environment.
 *
 * @param prog_number the client being parsed for, which decides the option set
 * @param opts_cmdline command line options (`SPA`); created if it is an empty handle
 * @param answer_list AN list
 * @param argv Argumente
 * @param envp Environment
 */
void opt_list_append_opts_from_qalter_cmdline(const uint32_t prog_number,
                                              ocs::tom::ListPtr<ocs::tom::SPA> &opts_cmdline,
                                              ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                              const char **argv, char **envp) {
   DENTER(TOP_LAYER);
   if (answer_list != nullptr) {
      answer_list->reset();
   }
   *answer_list = ocs_parse_cmdline(prog_number, argv, envp, opts_cmdline, FLG_USE_PSEUDOS | FLG_QALTER);
   DRETURN_VOID;
}

/**
 * @brief Parse opts from scriptfile
 *
 * This function parses the commandline options which are embedded
 * in scriptfile (jobscript) and stores the parsed objects in
 * opts_scriptfile. The filename of the scriptfile has to be
 * contained in the list "opts_cmdline" which has been previously i
 * created with opt_list_append_opts_from_*_cmdline(). "answer_list"
 * will be used to store error/warning messages.
 * "envp" is a pointer to the process environment.
 *
 * @param prog_number the client being parsed for, which decides the option set
 * @param opts_scriptfile embedded command line options (`SPA`); created if it is an empty handle
 * @param answer_list AN list
 * @param opts_cmdline Argumente
 * @param envp Environment
 */
void opt_list_append_opts_from_script(const uint32_t prog_number, ocs::tom::ListPtr<ocs::tom::SPA> &opts_scriptfile,
                                      ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                      const ocs::tom::ConstList<ocs::tom::SPA> opts_cmdline, char **envp) {
   DENTER(TOP_LAYER);
   const char *scriptfile = nullptr;
   if (const auto script_option = opts_cmdline.find_first<SPA_switch_val>(STR_PSEUDO_SCRIPT)) {
      scriptfile = script_option.get<SPA_argval_lStringT>();
   }
   const char *prefix = nullptr;
   if (const auto c_option = opts_cmdline.find_first<SPA_switch_val>("-C")) {
      prefix = c_option.get<SPA_argval_lStringT>();
   } else {
      prefix = default_prefix;
   }
   if (answer_list != nullptr) {
      answer_list->reset();
   }
   *answer_list = parse_script_file(prog_number, scriptfile, prefix, opts_scriptfile, envp, FLG_DONT_ADD_SCRIPT);
   DRETURN_VOID;
}


/**
 * @brief Parse opts from scriptfile
 *
 * This function parses the commandline options which are embedded
 * in scriptfile (jobscript) and stores the parsed objects in
 * opts_scriptfile. The filename of the scriptfile has to be
 * contained in the list "opts_cmdline" which has been previously i
 * created with opt_list_append_opts_from_*_cmdline(). If the filename of
 * the scriptfile is not an absolute path, "path" will be prepended to it.
 * "answer_list" will be used to store error/warning messages.
 * "envp" is a pointer to the process environment.
 *
 * @param prog_number the client being parsed for, which decides the option set
 * @param opts_scriptfile embedded command line options (`SPA`); created if it is an empty handle
 * @param path the root path for the script file
 * @param answer_list AN list
 * @param opts_cmdline command line options (`SPA`) the embedded options are checked against
 * @param envp Environment
 */
void opt_list_append_opts_from_script_path(const uint32_t prog_number,
                                           ocs::tom::ListPtr<ocs::tom::SPA> &opts_scriptfile, const char *path,
                                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                           const ocs::tom::ConstList<ocs::tom::SPA> opts_cmdline, char **envp) {
   DENTER(TOP_LAYER);
   std::optional<std::string> scriptpath;

   if (const auto script_option = opts_cmdline.find_first<SPA_switch_val>(STR_PSEUDO_SCRIPT)) {
      const char *scriptfile = script_option.get<SPA_argval_lStringT>();

      /* If the scriptfile path isn't absolute (which includes starting with
         $HOME), make it absolute relative to the given path.
         If the script or path is nullptr, let parse_script_file() catch it. */
      if ((scriptfile != nullptr) && (path != nullptr) && (scriptfile[0] != '/') &&
          (strncmp(scriptfile, "$HOME/", 6) != 0) && (strcmp(scriptfile, "$HOME") != 0)) {
         const char *sep = (path[strlen(path) - 1] != '/') ? "/" : "";
         scriptpath = std::string{path} + sep + scriptfile;
      } else if (scriptfile) {
         scriptpath = scriptfile;
      }
   }

   const char *prefix = nullptr;
   if (const auto c_option = opts_cmdline.find_first<SPA_switch_val>("-C")) {
      prefix = c_option.get<SPA_argval_lStringT>();
   } else {
      prefix = default_prefix;
   }

   if (answer_list != nullptr) {
      answer_list->reset();
   }

   *answer_list = parse_script_file(prog_number, scriptpath ? scriptpath->c_str() : nullptr, prefix, opts_scriptfile,
                                    envp, FLG_DONT_ADD_SCRIPT);

   DRETURN_VOID;
}


/**
 * @brief Append the options of another command line, its queue requests (-q) replacing those held before
 *
 * Every option of @p other moves to the end of @p opts_all, in its order.
 * When the first -q of @p other is met, every -q that @p opts_all holds is
 * removed before it is appended: the queue requests of a later source
 * override those of the earlier ones, all other options are simply merged.
 *
 * @param opts_all the command line to add to; nothing is added if it is an empty handle
 * @param other the command line added, consumed on every path; also when the layouts differ, where the old
 *        lOverrideStrList() left it unfreed
 * @see Old form: lOverrideStrList(opts_all, other, SPA_switch_val, "-q")
 */
void ocs_opt_list_override_queues(const ocs::tom::List<ocs::tom::SPA> opts_all,
                                  ocs::tom::ListPtr<ocs::tom::SPA> &&other) {
   DENTER(TOP_LAYER);
   // taken over on every path, also the early return
   const auto options = std::move(other);
   if (!options || !opts_all || !opts_all.same_layout(*options)) {
      DRETURN_VOID;
   }

   bool overridden = false;
   for (auto first = options->front(); first; first = options->front()) {
      auto option = options->extract(first);
      if (!overridden && sge_strnullcmp(option->get<SPA_switch_val>(), "-q") == 0) {
         // every -q held so far, one by one as lRemoveElem() removed them
         while (opts_all.erase<SPA_switch_val>("-q") > 0) {
         }
         overridden = true;
      }
      opts_all.push_back(std::move(option));
   }
   DRETURN_VOID;
}

/**
 * @brief Merge commandlines together
 *
 * Merge "opts_defaults", "opts_scriptfile" and "opts_cmdline" into
 * "opts_all".
 * Options to a sge submit can come from different sources:
 *  - default settings (sge/sge_request)
 *  - special comments in scriptfiles (override default settings)
 *  - command line options (override default settings and special
 *    comments)
 *
 * @param opts_all destination commandline; created from the first non-empty source if it is an empty handle
 * @param opts_defaults opts from default files, consumed
 * @param opts_scriptfile opts from the script, consumed
 * @param opts_cmdline commandline options, consumed
 */
void opt_list_merge_command_lines(ocs::tom::ListPtr<ocs::tom::SPA> &opts_all,
                                  ocs::tom::ListPtr<ocs::tom::SPA> &&opts_defaults,
                                  ocs::tom::ListPtr<ocs::tom::SPA> &&opts_scriptfile,
                                  ocs::tom::ListPtr<ocs::tom::SPA> &&opts_cmdline) {
   DENTER(TOP_LAYER);
   auto defaults = std::move(opts_defaults);
   auto scriptfile = std::move(opts_scriptfile);
   auto cmdline = std::move(opts_cmdline);

   // Order is very important here
   if (defaults) {
      if (!opts_all) {
         opts_all = std::move(defaults);
      } else {
         opts_all->splice(std::move(defaults));
      }
   }
   if (scriptfile) {
      if (!opts_all) {
         opts_all = std::move(scriptfile);
      } else {
         /* Override the queue (-q) values from defaults */
         ocs_opt_list_override_queues(*opts_all, std::move(scriptfile));
      }
   }
   if (cmdline) {
      if (!opts_all) {
         opts_all = std::move(cmdline);
      } else {
         /* Override queue (-q) values from both defaults and scriptfile */
         ocs_opt_list_override_queues(*opts_all, std::move(cmdline));
      }
   }

   /* If -ar was requested add -w if it was not explicitly set */
   if (opts_all->find_first<SPA_switch_val>("-ar") && !opts_all->find_first<SPA_switch_val>("-w")) {
      const auto ep_opt = sge_add_arg(opts_all, r_OPT, MT_INT32, "-w", "e");
      ep_opt.set<SPA_argval_lIntT>(ERROR_VERIFY);
   }
   DRETURN_VOID;
}

/**
 * @brief Is a certain option contained in list?
 *
 * This function returns true (1) if the given 'option'
 * (e.g. "-help") is contained in the list 'opts'.
 *
 * @param opts SPA list
 * @param option switch name
 *
 * @return found switch? true - yes false - no
 *
 * @see #opt_list_is_X_true
 */
bool opt_list_has_X(const ocs::tom::ConstList<ocs::tom::SPA> opts, const char *option) {
   DENTER(TOP_LAYER);
   const bool ret = static_cast<bool>(opts.find_first<SPA_switch_val>(option));
   DRETURN(ret);
}

/**
 * @brief Check the state of a boolean switch
 *
 * This function returns true (1) if the given 'option'
 * (e.g. "-b") is contained in the list 'opts' and if
 * it was set to 'true'. If the value of the boolean switch
 * is false than the function will also return false (0).
 *
 * @param opts SPA list
 * @param option switch name
 *
 * @return found switch with value 'true' true - yes false - no
 *
 * @see #opt_list_has_X
 */
bool opt_list_is_X_true(const ocs::tom::ConstList<ocs::tom::SPA> opts, const char *option) {
   DENTER(TOP_LAYER);
   bool ret = false;

   if (const auto opt = opts.find_first<SPA_switch_val>(option)) {
      ret = opt.get<SPA_argval_lIntT>() == 1;
   }
   DRETURN(ret);
}

/** @brief Reject `-masterq` and `-scope` given together
 *
 * `-scope master` is the newer spelling of what `-masterq` used to say, so
 * accepting both would leave two sources for the same setting.
 *
 * @param opts the parsed options (`SPA`)
 * @param alpp receives `STATUS_ESEMANTIC` when both were given
 */
void opt_list_verify_scope(const ocs::tom::ConstList<ocs::tom::SPA> opts, ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);
   if (opts.find_first<SPA_switch_val>("-masterq") && opts.find_first<SPA_switch_val>("-scope")) {
      answer_list_add_sprintf(alpp, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR, MSG_EITHERSCOPEORMASTERX);
   }
   DRETURN_VOID;
}

/**
 * @brief Creates absolute filename for file in SGE_ROOT
 *
 * Sets the absolut filename of a file in SGE_ROOT in the given string
 *
 * @param absolut_filename receives the absolute filename; it is replaced
 * @param cell_root sge root path
 * @param filename file name
 *
 * @return the text of @p absolut_filename, valid until it is changed
 *
 * @note MT-NOTE: get_root_file_path() is MT safe
 */
const char *get_root_file_path(std::string &absolut_filename, const char *cell_root, const char *filename) {
   DENTER(TOP_LAYER);
   absolut_filename.clear();
   ocs::uti::sprintf_append(absolut_filename, "%s/%s", cell_root, filename);
   DRETURN(absolut_filename.c_str());
}

/**
 * @brief Creates the absolute filename of a file in SGE_ROOT in a dstring
 *
 * Bridge for the callers in libs/procedure that still pass a dstring; see the std::string form.
 *
 * @param absolut_filename receives the absolute filename; it is replaced
 * @param cell_root sge root path
 * @param filename file name
 *
 * @return pointer to the filename in @p absolut_filename, nullptr if @p absolut_filename is nullptr
 *
 * @note MT-NOTE: get_root_file_path() is MT safe
 */
const char *get_root_file_path(dstring *absolut_filename, const char *cell_root, const char *filename) {
   std::string path;
   get_root_file_path(path, cell_root, filename);
   return sge_dstring_copy_string(absolut_filename, path.c_str());
}

/**
 * @brief Get absoult filename in users home dir
 *
 * Sets the absolut filename of a file in the users home directory
 *
 * @param home_dir receives the home directory; it is replaced on success and left untouched on error
 * @param user user
 * @param answer_list answer list
 *
 * @return true on success false on error
 *
 * @note MT-NOTE: get_user_home() is MT safe
 */
bool get_user_home(std::string &home_dir, const char *user, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   // A test run may point the per user defaults at a directory of its own, so that
   // clusters sharing one operating system user do not share one set of files.
   const char *override_dir = sge_get_user_home_override();
   if (override_dir != nullptr) {
      home_dir.assign(override_dir);
      DRETURN(true);
   }

   passwd pw_struct{};
   const int size = get_pw_buffer_size();
   std::vector<char> buffer(size);
   const passwd *pwd = sge_getpwnam_r(user, &pw_struct, buffer.data(), size);
   if (pwd == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR, MSG_USER_INVALIDNAMEX_S, user);
      DRETURN(false);
   }
   if (pwd->pw_dir == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EDISK, ANSWER_QUALITY_ERROR, MSG_USER_NOHOMEDIRFORUSERX_S, user);
      DRETURN(false);
   }

   home_dir.assign(pwd->pw_dir);
   DRETURN(true);
}
