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
 *  Portions of this software are Copyright (c) 2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <cfloat>
#include <cstdarg>
#include <cstring>
#include <pwd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <cerrno>
#include <cstdlib>
#include <csignal>

#include "uti/sge_afsutil.h"
#include "uti/sge_arch.h"
#include "uti/sge_binding_hlp.h"
#include "uti/sge_binding_parse.h"
#include "uti/sge_bitfield.h"
#include "uti/sge_bootstrap.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_dstring.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"

#include "gdi/qm_name.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/parse.h"
#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_binding.h"
#include "sgeobj/sge_grantedres.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/sge_path_alias.h"
#include "sgeobj/sge_ulong.h"

#include "comm/commlib.h"

#include "execd.h"
#include "get_path.h"
#include "sge_job_qmaster.h"
#include "tmpdir.h"
#include "exec_job.h"
#include "ocs_client_job.h"
#include "mail.h"
#include "basis_types.h"
#include "sgedefs.h"
#include "exec_ifm.h"
#include "pdc.h"
#include "job_report_execd.h"
#include "sge.h"
#include "symbols.h"
#include "msg_common.h"
#include "msg_execd.h"
#include "msg_daemons_common.h"

#if defined(SOLARIS)
#   include "sge_smf.h"
#endif

#define ENVIRONMENT_FILE "environment"
#define CONFIG_FILE "config"

static int ck_login_sh(char *shell);

static int get_nhosts(const lList *gdil_list);

#if defined(OCS_HWLOC)

/* creates string with core binding which is written to job "config" file */
static bool create_binding_strategy_string_linux(dstring *result,
                                                 lListElem *jep,
                                                 char **rankfileinput);

/* generates the config file string (binding elem) for shepherd */
static bool linear_linux(dstring *result, const lListElem *binding_elem, const bool automatic);

/* generates the config file string (binding elem) for shepherd */
static bool striding_linux(dstring *result, const lListElem *binding_elem, const bool automatic);

/* generates the config file string (binding elem) for shepherd */
static bool explicit_linux(dstring *result, const lListElem *binding_elem);

#endif

#if defined(BINDING_SOLARIS)
/* creates string with processor set id created here which is then written
   to "config" file */
static bool create_binding_strategy_string_solaris(dstring* result,
   lListElem *jep, char* err_str, int err_length, char** env,
   char** rankfileinput);

/* do linear (automatic) binding on solaris */
static bool linear_automatic_solaris(dstring* result, const lListElem* binding_elem,
               char** env);

/* do striding binding on solaris */
static bool striding_solaris(dstring* result, const lListElem* binding_elem,
   const bool automatic, const bool do_linear, char* err_str, int err_length,
   char** env);

/* do explicit binding on solaris */
static bool explicit_solaris(dstring* result, const lListElem* binding_elem,
                              char* err_str, int err_length, char** env);
#endif

#if defined(BINDING_SOLARIS) || defined(OCS_HWLOC)

static bool parse_job_accounting_and_create_logical_list(const char *binding_string,
                                                         char **rankfileinput);

#endif


#if COMPILE_DC
#if defined(SOLARIS) || defined(LINUX) || defined(FREEBSD) || defined(FREEBSD)

/* local functions */
static int addgrpid_already_in_use(long);

static long get_next_addgrpid(lList *, long);

#endif
#endif

/*
   in case of regular jobs the queue is the first entry in the gdil list of the job
   in case of tasks the queue is the appropriate entry in the gdil list of the slave job
*/

lListElem *responsible_queue(const lListElem *jep, const lListElem *jatep, const lListElem *petep) {
   DENTER(TOP_LAYER);

   lListElem *master_q = nullptr;
   if (petep == nullptr) {
      master_q = lGetObject(lFirst(lGetList(jatep, JAT_granted_destin_identifier_list)), JG_queue);
   } else {
      const lListElem *pe_queue = lFirst(lGetList(petep, PET_granted_destin_identifier_list));
      master_q = lGetObject(lGetElemStr(lGetList(jatep, JAT_granted_destin_identifier_list),
                                        JG_qname, lGetString(pe_queue, JG_qname)), JG_queue);

   }

   DRETURN(master_q);
}

#if COMPILE_DC
#if defined(SOLARIS) || defined(LINUX) || defined(FREEBSD) || defined(DARWIN)

static long get_next_addgrpid(lList *rlp, long last_addgrpid) {
   const lListElem *rep;
   int take_next = 0;

   /* uninitialized => return first number in list */
   if (last_addgrpid == 0) {
      rep = lFirst(rlp);
      if (rep)
         return (lGetUlong(rep, RN_min));
      else
         return (0);
   }

   /* search range and return next id */
   for_each_ep(rep, rlp) {
      long min, max;

      min = lGetUlong(rep, RN_min);
      max = lGetUlong(rep, RN_max);
      if (take_next)
         return (min);
      else if (last_addgrpid >= min && last_addgrpid < max)
         return (++last_addgrpid);
      else if (last_addgrpid == max)
         take_next = 1;
   }

   /* not successful until now => take first number */
   rep = lFirst(rlp);
   if (rep)
      return (lGetUlong(rep, RN_min));

   return (0);
}

static int addgrpid_already_in_use(long add_grp_id) {
   const lListElem *job = nullptr;
   const lListElem *ja_task = nullptr;
   const lListElem *pe_task = nullptr;

   for_each_ep(job, *ocs::DataStore::get_master_list(SGE_TYPE_JOB)) {
      for_each_ep(ja_task, lGetList(job, JB_ja_tasks)) {
         const char *id = lGetString(ja_task, JAT_osjobid);
         if (id != nullptr && atol(id) == add_grp_id) {
            return 1;
         }

         for_each_ep(pe_task, lGetList(ja_task, JAT_task_list)) {
            id = lGetString(pe_task, PET_osjobid);
            if (id != nullptr && atol(id) == add_grp_id) {
               return 1;
            }
         }
      }
   }
   return 0;
}

#endif
#endif

/**
 * @brief Does a task get the sum of the limits of all its slots on the host?
 *
 * A task gets the limit of all slots of the job on the host if it runs the processes of the other
 * slots itself:
 * - the master task of a loosely integrated parallel job, which starts the processes of all slots;
 * - for a tightly integrated parallel job the master task with master_forks_slaves, and every pe
 *   task with daemon_forks_slaves - the one daemon per host which forks the slave tasks. With
 *   daemon_forks_slaves, the master host runs the job script and one such daemon; the job script
 *   gets the limit of all slots only with master_forks_slaves.
 * Every other task, and a sequential job, gets the limit of a single slot.
 *
 * A limit the job requests as a consumable of type JOB is the limit of the whole job, it is never
 * summed up.
 *
 * @param jep the job
 * @param jatep the ja_task
 * @param petep the pe task, nullptr for the master task
 * @param limit_name the name of the limit, e.g. h_rss
 * @return true if the limits of all slots of the job on the host are summed up
 */
static bool
exec_job_task_limit_is_summed(const lListElem *jep, const lListElem *jatep, const lListElem *petep,
                              const char *limit_name) {
   DENTER(TOP_LAYER);

   bool ret = false;
   const lListElem *pe = lGetObject(jatep, JAT_pe_object);
   if (pe != nullptr && !job_is_requesting_consumable(jep, limit_name)) {
      if (!lGetBool(pe, PE_control_slaves)) {
         // loosely integrated: the master task starts the processes of all slots
         ret = petep == nullptr;
      } else {
         // the master task forks the slaves on the master host, or the one pe task (daemon)
         // per host forks the slaves on its host
         if (petep == nullptr) {
            ret = lGetBool(pe, PE_master_forks_slaves);
         } else {
            ret = lGetBool(pe, PE_daemon_forks_slaves);
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Sum up a limit over all slots of a job on a host
 *
 * @param limit_nm the limit attribute in the queue, e.g. QU_h_rss
 * @param type the type of the limit, e.g. TYPE_MEM
 * @param jatep the ja_task
 * @param qualified_hostname the host
 * @return the sum of the limit of every queue instance of the job on the host multiplied by its
 *         slots, DBL_MAX (infinity) if one of the queue instances has no limit
 */
static double
exec_job_sum_host_limit(int limit_nm, u_long32 type, const lListElem *jatep,
                        const char *qualified_hostname) {
   DENTER(TOP_LAYER);

   double limit = 0;
   const lList *gdil = lGetList(jatep, JAT_granted_destin_identifier_list);
   const void *iterator = nullptr;
   const lListElem *gdil_ep;
   const lListElem *next_gdil_ep = lGetElemHostFirst(gdil, JG_qhostname, qualified_hostname,
                                                     &iterator);
   while ((gdil_ep = next_gdil_ep) != nullptr) {
      next_gdil_ep = lGetElemHostNext(gdil, JG_qhostname, qualified_hostname, &iterator);

      const lListElem *queue = lGetObject(gdil_ep, JG_queue);
      if (queue != nullptr) {
         const char *limit_str = lGetString(queue, limit_nm);
         if (limit_str != nullptr) {
            // if one of the queue instances has a limit of infinity the sum is infinity
            if (strcasecmp(limit_str, "INFINITY") == 0) {
               DPRINTF("exec_job_sum_host_limit: qinstance %s has infinity\n",
                       lGetString(gdil_ep, JG_qname));
               limit = DBL_MAX;
               break;
            }
            u_long32 slots = lGetUlong(gdil_ep, JG_slots);
            double dbl;
            parse_ulong_val(&dbl, nullptr, type, limit_str, nullptr, 0);
            limit += dbl * slots;
            DPRINTF("exec_job_sum_host_limit: qinstance %s has limit %s, slots " sge_u32
                    ", sum %f\n",
                    lGetString(gdil_ep, JG_qname), limit_str, slots, dbl * slots);
         }
      }
   }

   DRETURN(limit);
}

/**
 * @brief Get the limit of a task of a job
 *
 * This is the limit sge_shepherd applies to the task, see sge_exec_job_get_limit(). sge_execd
 * checks the usage of the task against the same value.
 *
 * @param limit_nm the limit attribute in the queue, e.g. QU_h_rss
 * @param limit_name the name of the limit, e.g. h_rss
 * @param type the type of the limit, e.g. TYPE_MEM
 * @param queue the queue instance the task is running in
 * @param jep the job
 * @param jatep the ja_task
 * @param petep the pe task, nullptr for the master task
 * @param qualified_hostname the host the task is running on
 * @return the limit, DBL_MAX (infinity) if the task has no limit
 */
double
execd_get_task_limit(int limit_nm, const char *limit_name, u_long32 type, const lListElem *queue,
                     const lListElem *jep, const lListElem *jatep, const lListElem *petep,
                     const char *qualified_hostname) {
   DENTER(TOP_LAYER);

   double limit = DBL_MAX;
   const char *limit_str = lGetString(queue, limit_nm);
   if (limit_str != nullptr && strcasecmp(limit_str, "INFINITY") != 0) {
      if (exec_job_task_limit_is_summed(jep, jatep, petep, limit_name)) {
         limit = exec_job_sum_host_limit(limit_nm, type, jatep, qualified_hostname);
      } else {
         parse_ulong_val(&limit, nullptr, type, limit_str, nullptr, 0);
      }
   }

   DRETURN(limit);
}

/**
 * @brief Get the limit of a task as it is written into the config file of sge_shepherd
 *
 * For sequential jobs and for the tasks of a parallel job which get the limit of a single slot,
 * this is the limit of the queue instance as it is configured. For the tasks which get the limit
 * of all slots of the job on the host, see exec_job_task_limit_is_summed(), it is the sum.
 *
 * @param dstr buffer for a summed up limit
 * @param limit_nm the limit attribute in the queue, e.g. QU_h_rss
 * @param limit_name the name of the limit, e.g. h_rss
 * @param type the type of the limit, e.g. TYPE_MEM
 * @param master_q the queue instance the task is running in
 * @param jep the job
 * @param jatep the ja_task
 * @param petep the pe task, nullptr for the master task
 * @param qualified_hostname the host the task is running on
 * @return the limit as a string
 */
static const char *
sge_exec_job_get_limit(dstring *dstr, int limit_nm, const char *limit_name, u_long32 type,
                       const lListElem *master_q, const lListElem *jep, const lListElem *jatep,
                       const lListElem *petep, const char *qualified_hostname) {
   DENTER(TOP_LAYER);

   const char *ret = lGetString(master_q, limit_nm);
   // can not really happen but just to be sure
   if (ret == nullptr) {
      ret = "INFINITY";
   }

   DPRINTF("sge_exec_job_get_limit: limit_name=%s, limit=%s\n", limit_name, ret);

   // if the limit in the master queue is infinity there is no need to do calculations
   if (strcasecmp(ret, "INFINITY") != 0 &&
       exec_job_task_limit_is_summed(jep, jatep, petep, limit_name)) {
      DPRINTF("sge_exec_job_get_limit: we need to sum up the limits\n");
      double limit = exec_job_sum_host_limit(limit_nm, type, jatep, qualified_hostname);
      if (limit == DBL_MAX) {
         ret = "INFINITY";
      } else {
         // double_print_to_dstring() appends, and dstr is used for all limits of the task
         sge_dstring_clear(dstr);
         double_print_to_dstring(limit, dstr, type);
         ret = sge_dstring_get_string(dstr);
      }
      DPRINTF("sge_exec_job_get_limit: sum of limits %s\n", ret);
   }

   DRETURN(ret);
}

/**
 * @brief Write a file into the active job directory of a shepherd which could not be started
 *
 * Called in the child of sge_execd between fork() and exec, where no lock may be taken
 * (CS-3198), so the file is written with open() and write().
 *
 * @param name the file name, relative to the current working directory, the active job directory
 * @param text the content of the file
 */
static void
exec_job_write_child_file(const char *name, const char *text) {
   DENTER(TOP_LAYER);
   int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0666);
   if (fd >= 0) {
      auto len = static_cast<ssize_t>(strlen(text));
      if (write(fd, text, len) != len) {
         // nothing can be done about it here: without the file sge_execd reports the shepherd
         // as failed nevertheless
      }
      close(fd);
   }
   DRETURN_VOID;
}

/**
 * @brief Name an error of execve() without strerror()
 *
 * Called in the child of sge_execd between fork() and exec, where no lock may be taken
 * (CS-3198). strerror() translates the message through gettext, which takes a lock, so the
 * errors execve() can return are named here with constant strings.
 *
 * @param err the errno value set by execve()
 * @return the name and the English description of the error, nullptr if err is none of
 *         the errors of execve()
 */
static const char *
exec_job_errno_name(int err) {
   DENTER(TOP_LAYER);
   const char *ret;
   switch (err) {
      case E2BIG:        ret = "E2BIG (Argument list too long)"; break;
      case EACCES:       ret = "EACCES (Permission denied)"; break;
      case EFAULT:       ret = "EFAULT (Bad address)"; break;
      case EINVAL:       ret = "EINVAL (Invalid argument)"; break;
      case EIO:          ret = "EIO (Input/output error)"; break;
      case EISDIR:       ret = "EISDIR (Is a directory)"; break;
      case ELOOP:        ret = "ELOOP (Too many levels of symbolic links)"; break;
      case EMFILE:       ret = "EMFILE (Too many open files)"; break;
      case ENAMETOOLONG: ret = "ENAMETOOLONG (File name too long)"; break;
      case ENFILE:       ret = "ENFILE (Too many open files in system)"; break;
      case ENOENT:       ret = "ENOENT (No such file or directory)"; break;
      case ENOEXEC:      ret = "ENOEXEC (Exec format error)"; break;
      case ENOMEM:       ret = "ENOMEM (Cannot allocate memory)"; break;
      case ENOTDIR:      ret = "ENOTDIR (Not a directory)"; break;
      case EPERM:        ret = "EPERM (Operation not permitted)"; break;
      case ETXTBSY:      ret = "ETXTBSY (Text file busy)"; break;
      default:           ret = nullptr; break;
   }
   DRETURN(ret);
}

/**
 * @brief The config file of sge_shepherd while sge_exec_job() writes it
 */
struct ExecJobConfigFile {
   FILE *fp{nullptr};           ///< the open config file
   std::string broken_entry{};  ///< the name of the first entry left out because its value contains a line break
};

/**
 * @brief Write one entry to the config file of sge_shepherd, unless a value would break it into several lines
 *
 * The config file holds one `name=value` entry per line, and sge_shepherd keeps the last value of a name it
 * reads twice. A value with a line break, e.g. a working directory or a job argument of the user, would
 * therefore add entries of its own and override those written before it, e.g. the job_owner (CS-3489). Such
 * an entry is not written; the name of the first one is kept in @p cfg, sge_exec_job() then refuses to
 * start the job.
 *
 * @param cfg the config file
 * @param fmt the printf() format of one entry, which ends with the only line break
 * @param ... the arguments of @p fmt
 */
static void
ocs_config_printf(ExecJobConfigFile &cfg, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void
ocs_config_printf(ExecJobConfigFile &cfg, const char *fmt, ...) {
   dstring buffer = DSTRING_INIT;
   va_list args;
   va_start(args, fmt);
   sge_dstring_vsprintf(&buffer, fmt, args);
   va_end(args);
   const std::string text = sge_dstring_get_string(&buffer) != nullptr ? sge_dstring_get_string(&buffer) : "";
   sge_dstring_free(&buffer);

   const auto line_break = text.find_first_of("\n\r");
   if (line_break != std::string::npos && (line_break != text.size() - 1 || text[line_break] != '\n')) {
      if (cfg.broken_entry.empty()) {
         cfg.broken_entry = text.substr(0, text.find('='));
      }
      return;
   }
   fputs(text.c_str(), cfg.fp);
}

/**
 * @brief Set up the job environment, then start the shepherd
 *
 * Part of sge_execd: writes the files of the job into its active_jobs directory, among them the config file
 * of sge_shepherd, and forks the shepherd.
 *
 * @param jep the job
 * @param jatep the array task
 * @param petep the PE task, or nullptr
 * @param[out] err_str receives the reason on failure
 * @param err_length size of @p err_str
 * @return the pid of the shepherd (in the parent) on success; on failure -1 (error), -2 (general error,
 *         halt the queue) or -3 (general error, halt the job), with @p err_str set to the reason
 */
int sge_exec_job(lListElem *jep, lListElem *jatep, lListElem *petep, char *err_str, int err_length) {
   int i;
   FILE *fp;
   u_long32 interval;
   struct passwd *pw;
   SGE_STRUCT_STAT buf;
   int used_slots, pe_slots = 0, host_slots = 0, nhosts = 0;
   static lList *processor_set = nullptr;
   const char *cp;
   char *shell;
   const char *cwd = nullptr;
   char cwd_out_buffer[SGE_PATH_MAX];
   dstring cwd_out;

   const lList *path_aliases = nullptr;
   char dce_wrapper_cmd[128];

   // What the child execs. Prepared before the fork, see the comment there (CS-3198).
   // Declared up here because the FCLOSE() gotos below must not cross an initialization.
   // The strings allocate in sge_execd before the fork, the child only uses c_str() and data().
   std::string exec_path;
   std::string exec_pag_cmdline;
   std::string exec_krb5ccname;
   std::string ps_name;
   bool exec_pag = false;
   bool exec_bg;
   // the config file of the shepherd while it is written, see ocs_config_printf()
   ExecJobConfigFile cfg;

#if COMPILE_DC
#if defined(SOLARIS) || defined(LINUX) || defined(FREEBSD) || defined(DARWIN)
   static gid_t last_addgrpid;
#endif
#endif

   dstring active_dir;

   char shepherd_path[SGE_PATH_MAX] = "",
           coshepherd_path[SGE_PATH_MAX] = "",
           tmpdir[SGE_PATH_MAX] = "",
           active_dir_buffer[SGE_PATH_MAX] = "",
           shell_path[SGE_PATH_MAX] = "",
           stdout_path[SGE_PATH_MAX] = "",
           stderr_path[SGE_PATH_MAX] = "",
           stdin_path[SGE_PATH_MAX] = "",
           pe_stdout_path[SGE_PATH_MAX] = "",
           pe_stderr_path[SGE_PATH_MAX] = "",
           fs_stdin_host[SGE_PATH_MAX] = "\"\"",
           fs_stdin_path[SGE_PATH_MAX] = "",
           fs_stdout_host[SGE_PATH_MAX] = "\"\"",
           fs_stdout_path[SGE_PATH_MAX] = "",
           fs_stderr_host[SGE_PATH_MAX] = "\"\"",
           fs_stderr_path[SGE_PATH_MAX] = "";

   DSTRING_STATIC(dstr_fname, SGE_PATH_MAX);
   const char *str_fname;
   DSTRING_STATIC(dstr_script_file, SGE_PATH_MAX);
   const char *str_script_file = ""; // @todo initialization shouldn't be necessary, but compiler seems to find a path in which str_script_file is not initialized!

   char mail_str[1024];
   const char *shepherd_name;
   const lList *gdil;
   const lListElem *gdil_ep;
   lListElem *master_q;
   lListElem *ep;
   const lListElem *env;
   lList *environmentList = nullptr;
   const char *arch = sge_get_arch();
   const char *sge_root = bootstrap_get_sge_root();
   const char *qualified_hostname = component_get_qualified_hostname();
   const char *default_cell = bootstrap_get_sge_cell();
   const char *binary_path = bootstrap_get_binary_path();
   const char *admin_user = bootstrap_get_admin_user();
   const char *masterhost = gdi_get_act_master_host(false);
   bool csp_mode = false;
   sigset_t sigset, sigset_oset;
   struct passwd pw_struct;
   char *pw_buffer;
   size_t pw_buffer_size;

   int write_osjob_id = 1;

   const char *fs_stdin_file = "", *fs_stdout_file = "", *fs_stderr_file = "";

   bool bInputFileStaging, bOutputFileStaging, bErrorFileStaging;

   const char *processor_binding_strategy = nullptr;

   /* env var reflecting SGE_BINDING if set */
   char *sge_binding_environment = nullptr;
   /* string reflecting the logical socket,core pairs if "pe" is set */
   char *rankfileinput = nullptr;

   dstring core_binding_strategy_string = DSTRING_INIT;

   /* retrieve the job, jatask and petask id once */
   u_long32 job_id;
   u_long32 ja_task_id;
   const char *pe_task_id = nullptr;

   char *shell_start_mode = nullptr;
   char *pag_cmd = nullptr;
   char *notify_kill = nullptr;
   char *notify_susp = nullptr;
   char *shepherd_cmd = nullptr;
   char *set_token_cmd = nullptr;

   DENTER(TOP_LAYER);

   sge_dstring_init(&cwd_out, cwd_out_buffer, sizeof(cwd_out_buffer));
   sge_dstring_init(&active_dir, active_dir_buffer, sizeof(active_dir_buffer));

   SGE_ASSERT((jep));
   SGE_ASSERT((jatep));

   job_id = lGetUlong(jep, JB_job_number);


   ja_task_id = lGetUlong(jatep, JAT_task_number);
   gdil = lGetList(jatep, JAT_granted_destin_identifier_list);

   if (petep != nullptr) {
      pe_task_id = lGetString(petep, PET_id);
   }

   DPRINTF("job: " sge_uu32 " jatask: " sge_uu32 " petask: %s\n", job_id, ja_task_id, pe_task_id != nullptr ? pe_task_id : "none");

   master_q = responsible_queue(jep, jatep, petep);
   SGE_ASSERT((master_q));

   // Count the slot of this start before anything can fail. The acknowledgement of a failed start
   // gives the slot back in remove_acked_job_exit(); a start which failed before its slot was counted
   // took the count to -1 there, sge_execd kept the job and ignored every later delivery of it
   // (CS-3290). QU_job_slots_used holds the number of slots this job uses in the queue instance.
   used_slots = qinstance_slots_used(master_q);
   DPRINTF("%s: used slots increased from %d to %d\n", lGetString(master_q, QU_full_name), used_slots,
           used_slots + 1);
   qinstance_set_slots_used(master_q, used_slots + 1);

   // for debugging: fail the start once its slot is counted, like a start which fails here
   if (getenv("FAILURE_BEFORE_EXEC") != nullptr) {
      snprintf(err_str, err_length, "FAILURE_BEFORE_EXEC");
      DRETURN(-1);
   }

   pw_buffer_size = get_pw_buffer_size();
   pw_buffer = sge_malloc(pw_buffer_size);
   pw = sge_getpwnam_r(lGetString(jep, JB_owner), &pw_struct, pw_buffer, pw_buffer_size);
   if (!pw) {
      snprintf(err_str, err_length, MSG_SYSTEM_GETPWNAMFAILED_S, lGetString(jep, JB_owner));
      sge_free(&pw_buffer);
      DRETURN(-3); /* error only relevant for this user */
   }

   sge_get_active_job_file_path(&active_dir, job_id, ja_task_id, pe_task_id, nullptr);

   umask(022);

   // make tmpdir only when this is the first task of the job that gets started in this queue instance
   if (used_slots == 0) {
      if (!(sge_make_tmpdir(master_q, job_id, ja_task_id,
                            pw->pw_uid, pw->pw_gid, tmpdir, SGE_PATH_MAX))) {
         snprintf(err_str, err_length, SFNMAX, MSG_SYSTEM_CANTMAKETMPDIR);
         sge_free(&pw_buffer);
         DRETURN(-2);
      }
   } else {
      SGE_STRUCT_STAT statbuf;
      if (!(sge_get_tmpdir(master_q, job_id, ja_task_id, tmpdir, SGE_PATH_MAX))) {
         snprintf(err_str, err_length, SFNMAX, MSG_SYSTEM_CANTGETTMPDIR);
         sge_free(&pw_buffer);
         DRETURN(-2);
      }

      if (SGE_STAT(tmpdir, &statbuf)) {
         snprintf(err_str, err_length, MSG_SYSTEM_CANTOPENTMPDIR_S, tmpdir);
         sge_free(&pw_buffer);
         DRETURN(-2);
      }
   }

   nhosts = get_nhosts(gdil);
   pe_slots = 0;
   for_each_ep(gdil_ep, gdil) {
      pe_slots += (int) lGetUlong(gdil_ep, JG_slots);
   }

   /***************** core binding part ************************************/
   /* binding strategy: SOLARIS -> create processor set id
                        LINUX   -> use setaffinity */
   if (mconf_get_enable_binding()) {

#if defined(OCS_HWLOC)
      dstring pseudo_usage = DSTRING_INIT;
      lListElem *jr = nullptr;

      /* check, depending on the used topology, which cores are can be used
         in order to fulfill the selected strategy. if strategy is not
         applicable or in case of errors "nullptr" is written to this
         line in the "config" file */
      create_binding_strategy_string_linux(&core_binding_strategy_string, jep,
                                           &rankfileinput);

      if (sge_dstring_get_string(&core_binding_strategy_string) != nullptr
            && strcmp(sge_dstring_get_string(&core_binding_strategy_string), "nullptr") != 0) {

         INFO("core binding: %s", sge_dstring_get_string(&core_binding_strategy_string));

         /* add to job report */
         jr = get_job_report(job_id, ja_task_id, pe_task_id);
         sge_dstring_sprintf(&pseudo_usage, "binding_inuse!%s",
                             binding_get_topology_for_job(sge_dstring_get_string(&core_binding_strategy_string)));

         add_usage(jr, sge_dstring_get_string(&pseudo_usage), nullptr, 0);

         /* send job report   */
         flush_job_report(jr);
      }

      sge_dstring_free(&pseudo_usage);
#elif defined(BINDING_SOLARIS)

      /* try to create processor set according to binding strategy
         and write processor set id to "binding" element in
         config file */
         dstring pseudo_usage = DSTRING_INIT;
         lListElem* jr        = nullptr;

         create_binding_strategy_string_solaris(&core_binding_strategy_string,
                           jep, err_str, err_length, &sge_binding_environment,
                           &rankfileinput);

         /* in case SGE_BINDING environment variable has to be setup instead
            of creating processor sets, this have to be done here (on Linux
            this is done from shepherd itself) */
         if (sge_binding_environment != nullptr) {
            INFO("SGE_BINDING variable set: %s", sge_binding_environment);
         }

         if (sge_dstring_get_string(&core_binding_strategy_string) != nullptr
               && strcmp(sge_dstring_get_string(&core_binding_strategy_string), "nullptr") != 0) {

            sge_dstring_sprintf(&pseudo_usage, "binding_inuse!%s",
                           binding_get_topology_for_job((sge_dstring_get_string(&core_binding_strategy_string))));

            jr = get_job_report(job_id, ja_task_id, pe_task_id);

            add_usage(jr, sge_dstring_get_string(&pseudo_usage), nullptr, 0);

            /* send job report   */
            flush_job_report(jr);
         }

         sge_dstring_free(&pseudo_usage);

#endif
   }
   if (rankfileinput != nullptr) {
      INFO("appended socket,core list to hostfile %s", rankfileinput);
   }

   /***************** write out sge host file ******************************/
   /* JG: TODO: create function write_pe_hostfile() */
   /* JG: TODO (254) use function sge_get_active_job.... */
   if (petep == nullptr) {
      DSTRING_STATIC(dstr_hostfilename, SGE_PATH_MAX);
      const char *str_hostfilename;
      lFreeList(&processor_set);

      str_hostfilename = sge_dstring_sprintf(&dstr_hostfilename, "%s/%s/%s", execd_spool_dir, active_dir_buffer,
                                             PE_HOSTFILE);
      fp = fopen(str_hostfilename, "w");
      if (!fp) {
         snprintf(err_str, err_length, MSG_FILE_NOOPEN_SS, str_hostfilename, strerror(errno));
         sge_free(&rankfileinput);
         sge_free(&pw_buffer);
         DRETURN(-2);
      }

      /*
         Get number of hosts 'nhosts' where the user got queues on

         The granted_destination_identifier_list holds
         on entry for each queue, not host. But each
         entry also contais the hosts name where the
         queue resides on.

         We need to combine the processor sets of all queues on this host.
         They need to get passed to shepherd
      */
      host_slots = 0;
      for_each_ep(gdil_ep, gdil) {
         int slots;
         lList *alp = nullptr;
         /* this is the processor set id in case when when using
            the processors feature */
         const char *q_set = nullptr;

         slots = (int) lGetUlong(gdil_ep, JG_slots);
         q_set = lGetString(gdil_ep, JG_processors);

         /* if job to core binding is used this appears in the fourth row
            and is more important than the processors configuration out
            of the queue since both should NOT be used together */

         if (rankfileinput != nullptr) {
            /* print job2core binding info */
            fprintf(fp, "%s %d %s %s\n",
                    lGetHost(gdil_ep, JG_qhostname),
                    slots,
                    lGetString(gdil_ep, JG_qname),
                    rankfileinput);
         } else {
            /* print processors info      */
            fprintf(fp, "%s %d %s %s\n",
                    lGetHost(gdil_ep, JG_qhostname),
                    slots,
                    lGetString(gdil_ep, JG_qname),
                    q_set ? q_set : "<nullptr>");
         }

         if (!sge_hostcmp(lGetHost(master_q, QU_qhostname), lGetHost(gdil_ep, JG_qhostname))) {
            host_slots += slots;
            if (q_set && strcasecmp(q_set, "UNDEFINED")) {
               range_list_parse_from_string(&processor_set, &alp, q_set,
                                            false, false, INF_ALLOWED);
               /* TODO: should we not print the answerlist in case of an error? */
               lFreeList(&alp);
            }
         }
      }

      FCLOSE(fp);
      sge_free(&rankfileinput);
   }
   /*************************** finished writing sge hostfile  ********/

   /********************** setup environment file ***************************/
   str_fname = sge_dstring_sprintf(&dstr_fname, "%s/%s/environment", execd_spool_dir, active_dir_buffer);
   fp = fopen(str_fname, "w");
   if (!fp) {
      snprintf(err_str, err_length, MSG_FILE_NOOPEN_SS, str_fname, strerror(errno));
      sge_free(&pw_buffer);
      DRETURN(-2);
   }


   /* write environment of job */
   var_list_copy_env_vars_and_value(&environmentList,
                                    lGetList(jep, JB_env_list));

   /* write environment of petask */
   if (petep != nullptr) {
      var_list_copy_env_vars_and_value(&environmentList,
                                       lGetList(petep, PET_environment));
   }

   {
      const lListElem *user_path;
      dstring buffer = DSTRING_INIT;

      if ((user_path = lGetElemStr(environmentList, VA_variable, "PATH"))) {
         sge_dstring_sprintf(&buffer, "%s:%s", tmpdir, lGetString(user_path, VA_value));
      } else {
         sge_dstring_sprintf(&buffer, "%s:%s", tmpdir, SGE_DEFAULT_PATH);
      }
      var_list_set_string(&environmentList, "PATH", sge_dstring_get_string(&buffer));
      sge_dstring_free(&buffer);
   }

   /* 1.) try to read cwd from pe task */
   if (petep != nullptr) {
      cwd = lGetString(petep, PET_cwd);
      path_aliases = lGetList(petep, PET_path_aliases);
   }

   /* 2.) try to read cwd from job */
   if (cwd == nullptr) {
      cwd = lGetString(jep, JB_cwd);
      path_aliases = lGetList(jep, JB_path_aliases);
   }

   /* 3.) if pe task or job set cwd: do path mapping */
   if (cwd != nullptr) {
      /* path aliasing only for cwd flag set */
      path_alias_list_get_path(path_aliases, nullptr,
                               cwd, qualified_hostname,
                               &cwd_out);
      cwd = sge_dstring_get_string(&cwd_out);
      var_list_set_string(&environmentList, "PWD", cwd);
   } else {
      /* 4.) if cwd not set in job: take users home dir
       *     copy the string as we want to free the pw buffer later
       */
      cwd = sge_dstring_copy_string(&cwd_out, pw->pw_dir);
   }

   {
      const char *reqname = petep == nullptr ? lGetString(jep, JB_job_name) : lGetString(petep, PET_name);
      if (reqname != nullptr) {
         var_list_set_string(&environmentList, "REQNAME", reqname);
      }
   }

   var_list_set_string(&environmentList, VAR_PREFIX "CELL", default_cell);

   var_list_set_string(&environmentList, "HOME", pw->pw_dir);
   var_list_set_string(&environmentList, "SHELL", pw->pw_shell);
   var_list_set_string(&environmentList, "USER", pw->pw_name);
   var_list_set_string(&environmentList, "LOGNAME", pw->pw_name);

   /* do not access pw->* from here on! */
   sge_free(&pw_buffer);

   if (sge_binding_environment != nullptr) {
      var_list_set_string(&environmentList, "SGE_BINDING", sge_binding_environment);
      sge_free(&sge_binding_environment);
   }

   /* new RSMAP resource map consumable feature */
   if (lGetList(jatep, JAT_granted_resources_list) != nullptr) {
      const lListElem *gr;

      /* now setting the granted resources list */
      for_each_ep (gr, lGetList(jatep, JAT_granted_resources_list)) {
         u_long32 gru_type = lGetUlong(gr, GRU_type);
         if (gru_type == GRU_HARD_REQUEST_TYPE || gru_type == GRU_RESOURCE_MAP_TYPE) {
            /* if the type is a hard resource request add it to the string */
            std::string str_hgr{"SGE_HGR_"};
            str_hgr += lGetString(gr, GRU_name);

            std::string id_buffer;
            if (gru_type == GRU_RESOURCE_MAP_TYPE) {
               granted_res_get_id_string(id_buffer, lGetList(gr, GRU_resource_map_list));
            } else {
               // @todo use function like double_print_*_to_dstring for formatting
               id_buffer = std::to_string(lGetDouble(gr, GRU_amount));
            }

            var_list_set_string(&environmentList,
                                str_hgr.c_str(),
                                id_buffer.c_str());
         }
      }
   }

   /*
    * Handling of script_file and JOB_NAME:
    * script_file: For batch jobs, it is the path to the spooled
    *              script file, for interactive jobs, a fixed string
    *              (macro), e.g. JOB_TYPE_STR_QSH
    * JOB_NAME:    If a name is passed in JB_job_name or PET_name, i
    *              this name is used.
    *              Otherwise basename(script_file) is used.
    */
   {
      u_long32 jb_now;
      const char *job_name;

      if (petep != nullptr) {
         jb_now = JOB_TYPE_QRSH;
         job_name = lGetString(petep, PET_name);
      } else {
         jb_now = lGetUlong(jep, JB_type);
         job_name = lGetString(jep, JB_job_name);
      }

      /* set script_file */
      JOB_TYPE_CLEAR_IMMEDIATE(jb_now);
      if (jb_now & JOB_TYPE_QSH) {
         str_script_file = sge_dstring_copy_string(&dstr_script_file, JOB_TYPE_STR_QSH);
      } else if (jb_now & JOB_TYPE_QLOGIN) {
         str_script_file = sge_dstring_copy_string(&dstr_script_file, JOB_TYPE_STR_QLOGIN);
      } else if (jb_now & JOB_TYPE_QRSH) {
         str_script_file = sge_dstring_copy_string(&dstr_script_file, JOB_TYPE_STR_QRSH);
      } else if (jb_now & JOB_TYPE_QRLOGIN) {
         str_script_file = sge_dstring_copy_string(&dstr_script_file, JOB_TYPE_STR_QRLOGIN);
      } else if (jb_now & JOB_TYPE_BINARY) {
         const char *sfile;

         sfile = lGetString(jep, JB_script_file);
         if (sfile != nullptr) {
            DSTRING_STATIC(dstr_script_file_out, SGE_PATH_MAX);
            path_alias_list_get_path(lGetList(jep, JB_path_aliases), nullptr,
                                     sfile, qualified_hostname,
                                     &dstr_script_file_out);
            str_script_file = sge_dstring_copy_dstring(&dstr_script_file, &dstr_script_file_out);
         }
      } else {
         if (lGetString(jep, JB_script_file) != nullptr) {
            /* JG: TODO: use some function to create path */
            str_script_file = sge_dstring_sprintf(&dstr_script_file, "%s/%s/" sge_uu32, execd_spool_dir, EXEC_DIR,
                                                  job_id);
         } else {
            /*
             * This is an error that will be handled in shepherd.
             * When we implement binary submission (Issue #25), this case
             * might become valid and the binary to execute might be the
             * first argument to execute.
             */
            str_script_file = sge_dstring_copy_string(&dstr_script_file, "none");
         }
      }

      /* set JOB_NAME */
      if (job_name == nullptr) {
         job_name = sge_basename(str_script_file, PATH_SEPARATOR_CHAR);
      }

      var_list_set_string(&environmentList, "JOB_NAME", job_name);
   }

   {
      u_long32 type = lGetUlong(jep, JB_type);
      const char *var_name = "QRSH_COMMAND";

      if (!JOB_TYPE_IS_BINARY(type) && petep == nullptr) {
         const char *old_qrsh_command_s = nullptr;
         dstring old_qrsh_command = DSTRING_INIT;

         old_qrsh_command_s = var_list_get_string(environmentList, var_name);
         if (old_qrsh_command_s != nullptr) {
            char delim[2];
            const char *buffer;
            const char *token;
            int is_first_token = 1;
            dstring new_qrsh_command = DSTRING_INIT;

            snprintf(delim, sizeof(delim), "%c", 0xff);
            sge_dstring_copy_string(&old_qrsh_command, old_qrsh_command_s);
            buffer = sge_dstring_get_string(&old_qrsh_command);
            token = sge_strtok(buffer, delim);
            while (token != nullptr) {
               if (is_first_token) {
                  sge_dstring_sprintf(&new_qrsh_command, "%s/%s/" sge_uu32,
                                      execd_spool_dir, EXEC_DIR, job_id);
                  is_first_token = 0;
               } else {
                  sge_dstring_append(&new_qrsh_command, delim);
                  sge_dstring_append(&new_qrsh_command, token);
               }
               token = sge_strtok(nullptr, delim);
            }
            var_list_set_string(&environmentList, var_name, sge_dstring_get_string(&new_qrsh_command));
            sge_dstring_free(&new_qrsh_command);
         }
         sge_dstring_free(&old_qrsh_command);
      } else {
         const char *sfile;

         sfile = var_list_get_string(environmentList, var_name);
         if (sfile != nullptr) {
            dstring dstr_script_file_out = DSTRING_INIT;

            path_alias_list_get_path(lGetList(jep, JB_path_aliases), nullptr,
                                     sfile, qualified_hostname,
                                     &dstr_script_file_out);
            var_list_set_string(&environmentList, var_name, sge_dstring_get_string(&dstr_script_file_out));
            sge_dstring_free(&dstr_script_file_out);
         }
      }
   }

   var_list_set_string(&environmentList, "JOB_SCRIPT", str_script_file);
   str_fname = sge_dstring_sprintf(&dstr_fname, "%s/%s", binary_path, arch);
   var_list_set_string(&environmentList, "SGE_BINARY_PATH", str_fname);

   /* JG: TODO (ENV): do we need REQNAME and REQUEST? */
   var_list_set_string(&environmentList, "REQUEST",
                       petep == nullptr ? lGetString(jep, JB_job_name) : lGetString(petep, PET_name));
   var_list_set_string(&environmentList, "HOSTNAME", lGetHost(master_q, QU_qhostname));
   var_list_set_string(&environmentList, "QUEUE", lGetString(master_q, QU_qname));
   /* JB: TODO (ENV): shouldn't we better have a SGE_JOB_ID? */
   var_list_set_sge_u32(&environmentList, "JOB_ID", job_id);

   /* JG: TODO (ENV): shouldn't we better use SGE_JATASK_ID and have an additional SGE_PETASK_ID? */
   if (job_is_array(jep)) {
      u_long32 start, end, step;

      job_get_submit_task_ids(jep, &start, &end, &step);

      var_list_set_sge_u32(&environmentList, VAR_PREFIX "TASK_ID", ja_task_id);
      var_list_set_sge_u32(&environmentList, VAR_PREFIX "TASK_FIRST", start);
      var_list_set_sge_u32(&environmentList, VAR_PREFIX "TASK_LAST", end);
      var_list_set_sge_u32(&environmentList, VAR_PREFIX "TASK_STEPSIZE", step);
   } else {
      const char *udef = "undefined";

      var_list_set_string(&environmentList, VAR_PREFIX "TASK_ID", udef);
      var_list_set_string(&environmentList, VAR_PREFIX "TASK_FIRST", udef);
      var_list_set_string(&environmentList, VAR_PREFIX "TASK_LAST", udef);
      var_list_set_string(&environmentList, VAR_PREFIX "TASK_STEPSIZE", udef);
   }

   if (pe_task_id != nullptr) {
      var_list_set_string(&environmentList, VAR_PREFIX "PE_TASK_ID", pe_task_id);
   }

   var_list_set_string(&environmentList, "ENVIRONMENT", "BATCH");
   var_list_set_string(&environmentList, "ARC", arch);

   var_list_set_string(&environmentList, VAR_PREFIX "ARCH", arch);

   if ((cp = getenv("TZ")) && strlen(cp))
      var_list_set_string(&environmentList, "TZ", cp);

   if ((cp = getenv("SGE_QMASTER_PORT")) && strlen(cp))
      var_list_set_string(&environmentList, "SGE_QMASTER_PORT", cp);

   if ((cp = getenv("SGE_EXECD_PORT")) && strlen(cp))
      var_list_set_string(&environmentList, "SGE_EXECD_PORT", cp);

   var_list_set_string(&environmentList, VAR_PREFIX "ROOT", sge_root);

   var_list_set_int(&environmentList, "NQUEUES",
                    lGetNumberOfElem(gdil));
   var_list_set_int(&environmentList, "NSLOTS", pe_slots);
   var_list_set_int(&environmentList, "NHOSTS", nhosts);

   var_list_set_int(&environmentList, "RESTARTED", (int) lGetUlong(jatep, JAT_job_restarted));

   var_list_set_string(&environmentList, "TMPDIR", tmpdir);
   var_list_set_string(&environmentList, "TMP", tmpdir);

   var_list_set_string(&environmentList, VAR_PREFIX "ACCOUNT", (lGetString(jep, JB_account) ?
                                                                lGetString(jep, JB_account) : DEFAULT_ACCOUNT));

   sge_get_path(qualified_hostname, lGetList(jep, JB_shell_list), cwd,
                lGetString(jep, JB_owner),
                petep == nullptr ? lGetString(jep, JB_job_name) : lGetString(petep, PET_name),
                job_id,
                job_is_array(jep) ? ja_task_id : 0,
                SGE_SHELL, shell_path, SGE_PATH_MAX);

   if (shell_path[0] == 0) {
      strcpy(shell_path, lGetString(master_q, QU_shell));
   }
   var_list_set_string(&environmentList, "SHELL", shell_path);

   /* forward name of pe to job */
   if (lGetString(jatep, JAT_granted_pe) != nullptr) {
      DSTRING_STATIC(dstr_buffer, SGE_PATH_MAX);
      const char *str_buffer;
      const lListElem *pe;

      var_list_set_string(&environmentList, "PE", lGetString(jatep, JAT_granted_pe));
      /* forward PE_HOSTFILE only to master task */
      if (petep == nullptr) {
         str_buffer = sge_dstring_sprintf(&dstr_buffer, "%s/%s/%s", execd_spool_dir, active_dir_buffer, PE_HOSTFILE);
         var_list_set_string(&environmentList, "PE_HOSTFILE", str_buffer);
      }
      // for tightly integrated parallel jobs, also set the rsh_command SGE_RSH_COMMAND
      // it will be read by qrsh -inherit in the job script
      pe = lGetObject(jatep, JAT_pe_object);
      if (pe != nullptr && lGetBool(pe, PE_control_slaves)) {
         const char *mconf_string = mconf_get_rsh_command();
         if (mconf_string != nullptr && sge_strnullcasecmp(mconf_string, "none") != 0) {
            var_list_set_string(&environmentList, "SGE_RSH_COMMAND", mconf_string);
         } else {
            char default_buffer[SGE_PATH_MAX];
            dstring default_dstring;

            // @todo CS-1262 there is no utilbin/arch/rsh any more
            sge_dstring_init(&default_dstring, default_buffer, SGE_PATH_MAX);
            sge_dstring_sprintf(&default_dstring, "%s/utilbin/%s/rsh", sge_root, arch);
            var_list_set_string(&environmentList, "SGE_RSH_COMMAND", sge_dstring_get_string(&default_dstring));
         }
         sge_free(&mconf_string);

         /* transport the notify kill and susp signals to qrsh -inherit */
         if (mconf_get_notify_kill_type() == 0) {
            mconf_string = mconf_get_notify_kill();
            if (mconf_string != nullptr) {
               var_list_set_string(&environmentList, "SGE_NOTIFY_KILL_SIGNAL", mconf_string);
               sge_free(&mconf_string);
            }
         }
         if (mconf_get_notify_susp_type() == 0) {
            mconf_string = mconf_get_notify_susp();
            if (mconf_string != nullptr) {
               var_list_set_string(&environmentList, "SGE_NOTIFY_SUSP_SIGNAL", mconf_string);
               sge_free(&mconf_string);
            }
         }
      }
   }

   /* forward name of ckpt env to job */
   if ((ep = lGetObject(jep, JB_checkpoint_object))) {
      var_list_set_string(&environmentList, VAR_PREFIX "CKPT_ENV", lGetString(ep, CK_name));
      if (lGetString(ep, CK_ckpt_dir))
         var_list_set_string(&environmentList, VAR_PREFIX "CKPT_DIR", lGetString(ep, CK_ckpt_dir));
   }

   {
      DSTRING_STATIC(dstr_buffer, SGE_PATH_MAX);
      const char *str_buffer;

      str_buffer = sge_dstring_sprintf(&dstr_buffer, "%s/%s", execd_spool_dir, active_dir_buffer);
      var_list_set_string(&environmentList, VAR_PREFIX "JOB_SPOOL_DIR", str_buffer);
   }

   /* Bugfix: Issuezilla 1300
    * Because this change could break pre-existing installations, it's been
    * made optional. */
   if (mconf_get_set_lib_path()) {
      /* If we're supposed to be inheriting the environment from shell that
       * spawned the execd, we end up clobbering the lib path with the
       * following call because what we write out overwrites what gets
       * inherited.  To solve this, we have to set the inherited lib path
       * into the environmentList so that the following call finds it,
       * prepends to it, and write it out.
       * This is really completely backwards from the point of this bug fix,
       * but if we don't do this the resulting behavior is not what an
       * average user would expect.
       * This approach has the side effect that when inherit_env and
       * set_lib_path are both true, the lib path will very likely end up
       * containing two SGE lib entries because the shell that spawned the
       * execd mostly likely had the SGE lib set in its lib path.  The hassle
       * of checking through the lib path to see if the SGE lib is already
       * set is not worth it, in my opinion. */
      if (mconf_get_inherit_env()) {
         const char *lib_path_env = var_get_sharedlib_path_name();
         const char *lib_path = sge_getenv(lib_path_env);

         if (lib_path != nullptr) {
            var_list_set_string(&environmentList, lib_path_env, lib_path);
         }
      }
      var_list_set_sharedlib_path(&environmentList);
   }

   /* set final of variables whose value shall be replaced */
   var_list_copy_prefix_vars(&environmentList, environmentList,
                             VAR_PREFIX, "SGE_");

   /* set final of variables whose value shall not be replaced */
   var_list_copy_prefix_vars_undef(&environmentList, environmentList,
                                   VAR_PREFIX_NR, "SGE_");
   var_list_remove_prefix_vars(&environmentList, VAR_PREFIX);
   var_list_remove_prefix_vars(&environmentList, VAR_PREFIX_NR);

   var_list_dump_to_file(environmentList, fp);


   FCLOSE(fp);
   /*************************** finished writing environment *****************/

   /**************** write out config file ******************************/
   /* JG: TODO (254) use function sge_get_active_job.... */
   str_fname = sge_dstring_sprintf(&dstr_fname, "%s/config", active_dir_buffer);
   fp = fopen(str_fname, "w");
   if (!fp) {
      lFreeList(&environmentList);
      snprintf(err_str, err_length, MSG_FILE_NOOPEN_SS, str_fname, strerror(errno));
      DRETURN(-2);
   }
   cfg.fp = fp;

   // add sge_root and sge_cell to the config file
   // they can be used as special variables in prolog/epilog/pe/ckpt configuration
   ocs_config_printf(cfg, "sge_root=%s\n", sge_root);
   ocs_config_printf(cfg, "sge_cell=%s\n", default_cell);

#ifdef COMPILE_DC

#  if defined(SOLARIS) || defined(LINUX) || defined(FREEBSD) || defined(DARWIN)

   {
      lList *rlp = nullptr;
      lList *alp = nullptr;
      gid_t temp_id;
      char str_id[256];
      char *gid_range = nullptr;
#     if defined(LINUX)

      if (!sup_groups_in_proc()) {
         lFreeList(&environmentList);
         snprintf(err_str, err_length, SFNMAX, MSG_EXECD_NOSGID);
         FCLOSE(fp);
         DRETURN(-2);
      }

#     endif

      /* parse range add create list */
      gid_range = mconf_get_gid_range();
      DPRINTF("gid_range = %s\n", gid_range);
      range_list_parse_from_string(&rlp, &alp, gid_range,
                                   0, 0, INF_NOT_ALLOWED);
      sge_free(&gid_range);
      if (rlp == nullptr) {
         lFreeList(&alp);
         snprintf(err_str, err_length, SFNMAX, MSG_EXECD_NOPARSEGIDRANGE);
         lFreeList(&environmentList);
         FCLOSE(fp);
         DRETURN(-2);
      }

      /* search next add_grp_id */
      temp_id = last_addgrpid;
      last_addgrpid = get_next_addgrpid(rlp, last_addgrpid);
      while (addgrpid_already_in_use(last_addgrpid)) {
         last_addgrpid = get_next_addgrpid(rlp, last_addgrpid);
         if (temp_id == last_addgrpid) {
            snprintf(err_str, err_length, SFNMAX, MSG_EXECD_NOADDGID);
            lFreeList(&environmentList);
            FCLOSE(fp);
            DRETURN(-1);
         }
      }

      /* write add_grp_id to job-structure and file */
      snprintf(str_id, sizeof(str_id), "%ld", (long) last_addgrpid);
      ocs_config_printf(cfg, "add_grp_id=" gid_t_fmt "\n", last_addgrpid);
      if (petep == nullptr) {
         lSetString(jatep, JAT_osjobid, str_id);
      } else {
         lSetString(petep, PET_osjobid, str_id);
      }

      if (mconf_get_ignore_ngroups_max_limit()) {
         ocs_config_printf(cfg, "skip_ngroups_max_silently=yes\n");
      }

      lFreeList(&rlp);
      lFreeList(&alp);

   }

#endif

#endif /*  COMPILE_DC */

   /* handle stdout/stderr */
   /* Setting stdin/stdout/stderr
    * These must point to the 'physical' files, so it must be the given
    * input/output/error-path when file staging is disabled and the
    * temp directory when file staging is enabled.
    */

   /* File Staging */

   /* When there is no path given, we will fill it later (in the shepherd) with
    * the default path. */

   bInputFileStaging = sge_get_fs_path(lGetList(jep, JB_stdin_path_list),
                                       fs_stdin_host, SGE_PATH_MAX, fs_stdin_path, SGE_PATH_MAX);

   bOutputFileStaging = sge_get_fs_path(lGetList(jep, JB_stdout_path_list),
                                        fs_stdout_host, SGE_PATH_MAX, fs_stdout_path, SGE_PATH_MAX);

   bErrorFileStaging = sge_get_fs_path(lGetList(jep, JB_stderr_path_list),
                                       fs_stderr_host, SGE_PATH_MAX, fs_stderr_path, SGE_PATH_MAX);


   /* The fs_stdin_tmp_path and stdin_path (and so on) will be set correctly
    * in the shepherd. But we need the 'standard' stdin_path (like it is without
    * file staging) later anyway, so we generate it here. */

   sge_get_path(qualified_hostname,
                lGetList(jep, JB_stdout_path_list), cwd,
                lGetString(jep, JB_owner),
                lGetString(jep, JB_job_name),
                job_id,
                job_is_array(jep) ? ja_task_id : 0,
                SGE_STDOUT, stdout_path, SGE_PATH_MAX);
   sge_get_path(qualified_hostname,
                lGetList(jep, JB_stderr_path_list), cwd,
                lGetString(jep, JB_owner),
                lGetString(jep, JB_job_name),
                job_id,
                job_is_array(jep) ? ja_task_id : 0,
                SGE_STDERR, stderr_path, SGE_PATH_MAX);
   sge_get_path(qualified_hostname,
                lGetList(jep, JB_stdin_path_list), cwd,
                lGetString(jep, JB_owner),
                lGetString(jep, JB_job_name),
                job_id,
                job_is_array(jep) ? ja_task_id : 0,
                SGE_STDIN, stdin_path, SGE_PATH_MAX);

   DPRINTF("fs_stdin_host=%s\n", fs_stdin_host);
   DPRINTF("fs_stdin_path=%s\n", fs_stdin_path);
   DPRINTF("fs_stdin_tmp_path=%s/%s\n", tmpdir, fs_stdin_file ? fs_stdin_file : "");
   DPRINTF("fs_stdin_file_staging=%d\n", bInputFileStaging);

   DPRINTF("fs_stdout_host=%s\n", fs_stdout_host);
   DPRINTF("fs_stdout_path=%s\n", fs_stdout_path);
   DPRINTF("fs_stdout_tmp_path=%s/%s\n", tmpdir, fs_stdout_file ? fs_stdout_file : "");
   DPRINTF("fs_stdout_file_staging=%d\n", bOutputFileStaging);

   DPRINTF("fs_stderr_host=%s\n", fs_stderr_host);
   DPRINTF("fs_stderr_path=%s\n", fs_stderr_path);
   DPRINTF("fs_stderr_tmp_path=%s/%s\n", tmpdir, fs_stderr_file ? fs_stderr_file : "");
   DPRINTF("fs_stderr_file_staging=%d\n", bErrorFileStaging);

   ocs_config_printf(cfg, "fs_stdin_host=%s\n", fs_stdin_host);
   ocs_config_printf(cfg, "fs_stdin_path=%s\n", fs_stdin_path);
   ocs_config_printf(cfg, "fs_stdin_tmp_path=%s/%s\n", tmpdir, fs_stdin_file ? fs_stdin_file : "");
   ocs_config_printf(cfg, "fs_stdin_file_staging=%d\n", bInputFileStaging);

   ocs_config_printf(cfg, "fs_stdout_host=%s\n", fs_stdout_host);
   ocs_config_printf(cfg, "fs_stdout_path=%s\n", fs_stdout_path);
   ocs_config_printf(cfg, "fs_stdout_tmp_path=%s/%s\n", tmpdir, fs_stdout_file ? fs_stdout_file : "");
   ocs_config_printf(cfg, "fs_stdout_file_staging=%d\n", bOutputFileStaging);

   ocs_config_printf(cfg, "fs_stderr_host=%s\n", fs_stderr_host);
   ocs_config_printf(cfg, "fs_stderr_path=%s\n", fs_stderr_path);
   ocs_config_printf(cfg, "fs_stderr_tmp_path=%s/%s\n", tmpdir, fs_stderr_file ? fs_stderr_file : "");
   ocs_config_printf(cfg, "fs_stderr_file_staging=%d\n", bErrorFileStaging);

   ocs_config_printf(cfg, "stdout_path=%s\n", stdout_path);
   ocs_config_printf(cfg, "stderr_path=%s\n", stderr_path);
   ocs_config_printf(cfg, "stdin_path=%s\n", stdin_path);
   ocs_config_printf(cfg, "merge_stderr=%d\n", (int) lGetBool(jep, JB_merge_stderr));

   ocs_config_printf(cfg, "tmpdir=%s\n", tmpdir);

   DPRINTF("stdout_path=%s\n", stdout_path);
   DPRINTF("stderr_path=%s\n", stderr_path);
   DPRINTF("stdin_path=%s\n", stdin_path);
   DPRINTF("merge_stderr=%d\n", (int) lGetBool(jep, JB_merge_stderr));

   {
      u_long32 jb_now = lGetUlong(jep, JB_type);
      int handle_as_binary = (JOB_TYPE_IS_BINARY(jb_now) ? 1 : 0);
      int no_shell = (JOB_TYPE_IS_NO_SHELL(jb_now) ? 1 : 0);

      ocs_config_printf(cfg, "handle_as_binary=%d\n", handle_as_binary);
      ocs_config_printf(cfg, "no_shell=%d\n", no_shell);
   }

   if (lGetUlong(jep, JB_checkpoint_attr) &&
       (ep = lGetObject(jep, JB_checkpoint_object))) {
      ocs_config_printf(cfg, "ckpt_job=1\n");
      ocs_config_printf(cfg, "ckpt_restarted=%d\n", petep != nullptr ? 0 : (int) lGetUlong(jatep, JAT_job_restarted));
      ocs_config_printf(cfg, "ckpt_pid=%d\n", (int) lGetUlong(jatep, JAT_pvm_ckpt_pid));
      ocs_config_printf(cfg, "ckpt_osjobid=%s\n",
                        lGetString(jatep, JAT_osjobid) ? lGetString(jatep, JAT_osjobid) : "0");
      ocs_config_printf(cfg, "ckpt_interface=%s\n", lGetString(ep, CK_interface));
      ocs_config_printf(cfg, "ckpt_command=%s\n", lGetString(ep, CK_ckpt_command));
      ocs_config_printf(cfg, "ckpt_migr_command=%s\n", lGetString(ep, CK_migr_command));
      ocs_config_printf(cfg, "ckpt_rest_command=%s\n", lGetString(ep, CK_rest_command));
      ocs_config_printf(cfg, "ckpt_clean_command=%s\n", lGetString(ep, CK_clean_command));
      ocs_config_printf(cfg, "ckpt_dir=%s\n", lGetString(ep, CK_ckpt_dir));
      ocs_config_printf(cfg, "ckpt_signal=%s\n", lGetString(ep, CK_signal));

      if (!(lGetUlong(jep, JB_checkpoint_attr) & CHECKPOINT_AT_MINIMUM_INTERVAL)) {
         interval = 0;
      } else {
         parse_ulong_val(nullptr, &interval, TYPE_TIM, lGetString(master_q, QU_min_cpu_interval), nullptr, 0);
         interval = MAX(interval, lGetUlong(jep, JB_checkpoint_interval));
      }
      ocs_config_printf(cfg, "ckpt_interval=%d\n", (int) interval);
   } else {
      ocs_config_printf(cfg, "ckpt_job=0\n");
   }

   /*
    * Write the limit A of the task, see sge_exec_job_get_limit(). For a task which stands for
    * several slots it is already the sum, sge_shepherd applies it as it is.
    */
#define WRITE_LIMIT(A, T) \
   ocs_config_printf(cfg, #A"=%s\n", sge_exec_job_get_limit(&dstr_limit, QU_##A, #A, T, master_q, jep, \
                                                            jatep, petep, qualified_hostname))
   {
      DSTRING_STATIC(dstr_limit, 512);
      WRITE_LIMIT(h_vmem, TYPE_MEM);
      WRITE_LIMIT(s_vmem, TYPE_MEM);

      WRITE_LIMIT(h_cpu, TYPE_TIM);
      WRITE_LIMIT(s_cpu, TYPE_TIM);

      WRITE_LIMIT(h_stack, TYPE_MEM);
      WRITE_LIMIT(s_stack, TYPE_MEM);

      WRITE_LIMIT(h_data, TYPE_MEM);
      WRITE_LIMIT(s_data, TYPE_MEM);

      WRITE_LIMIT(h_core, TYPE_MEM);
      WRITE_LIMIT(s_core, TYPE_MEM);

      WRITE_LIMIT(h_rss, TYPE_MEM);
      WRITE_LIMIT(s_rss, TYPE_MEM);

      WRITE_LIMIT(h_fsize, TYPE_MEM);
      WRITE_LIMIT(s_fsize, TYPE_MEM);
   }

   {
      char *s;

      mconf_get_s_descriptors(&s);
      ocs_config_printf(cfg, "s_descriptors=%s\n", s);
      sge_free(&s);

      mconf_get_h_descriptors(&s);
      ocs_config_printf(cfg, "h_descriptors=%s\n", s);
      sge_free(&s);

      mconf_get_s_maxproc(&s);
      ocs_config_printf(cfg, "s_maxproc=%s\n", s);
      sge_free(&s);

      mconf_get_h_maxproc(&s);
      ocs_config_printf(cfg, "h_maxproc=%s\n", s);
      sge_free(&s);

      mconf_get_s_memorylocked(&s);
      ocs_config_printf(cfg, "s_memorylocked=%s\n", s);
      sge_free(&s);

      mconf_get_h_memorylocked(&s);
      ocs_config_printf(cfg, "h_memorylocked=%s\n", s);
      sge_free(&s);

      mconf_get_s_locks(&s);
      ocs_config_printf(cfg, "s_locks=%s\n", s);
      sge_free(&s);

      mconf_get_h_locks(&s);
      ocs_config_printf(cfg, "h_locks=%s\n", s);
      sge_free(&s);
   }

   ocs_config_printf(cfg, "priority=%s\n", lGetString(master_q, QU_priority));
   ocs_config_printf(cfg, "shell_path=%s\n", shell_path);
   ocs_config_printf(cfg, "script_file=%s\n", str_script_file);
   ocs_config_printf(cfg, "job_owner=%s\n", lGetString(jep, JB_owner));
   ocs_config_printf(cfg, "min_gid=" sge_u32 "\n", mconf_get_min_gid());
   ocs_config_printf(cfg, "min_uid=" sge_u32 "\n", mconf_get_min_uid());

   /* do path substitutions also for cwd */
   {
      char cwd_buf[SGE_PATH_MAX];
      dstring dstr_cwd;

      sge_dstring_init(&dstr_cwd, cwd_buf, sizeof(cwd_buf));

      if ((cp = expand_path(&dstr_cwd, cwd, job_id, job_is_array(jep) ? ja_task_id : 0,
                            lGetString(jep, JB_job_name),
                            lGetString(jep, JB_owner),
                            qualified_hostname))) {
         cwd = sge_dstring_copy_string(&cwd_out, cp);
      }
      ocs_config_printf(cfg, "cwd=%s\n", cwd);
   }

   /* do not start prolog/epilog in case of pe tasks */
   if (petep == nullptr) {
      char *prolog = mconf_get_prolog();
      char *epilog = mconf_get_epilog();

      ocs_config_printf(cfg, "prolog=%s\n",
                        ((cp = lGetString(master_q, QU_prolog)) && strcasecmp(cp, "none")) ?
                        cp : prolog);
      ocs_config_printf(cfg, "epilog=%s\n",
                        ((cp = lGetString(master_q, QU_epilog)) && strcasecmp(cp, "none")) ?
                        cp : epilog);
      sge_free(&prolog);
      sge_free(&epilog);
   } else {
      ocs_config_printf(cfg, "prolog=%s\n", "none");
      ocs_config_printf(cfg, "epilog=%s\n", "none");
   }

   ocs_config_printf(cfg, "starter_method=%s\n", (cp = lGetString(master_q, QU_starter_method)) ? cp : "none");
   ocs_config_printf(cfg, "suspend_method=%s\n", (cp = lGetString(master_q, QU_suspend_method)) ? cp : "none");
   ocs_config_printf(cfg, "resume_method=%s\n", (cp = lGetString(master_q, QU_resume_method)) ? cp : "none");
   ocs_config_printf(cfg, "terminate_method=%s\n", (cp = lGetString(master_q, QU_terminate_method)) ? cp : "none");

   ocs_config_printf(cfg, "script_timeout=" sge_uu32 "\n", mconf_get_script_timeout());

   ocs_config_printf(cfg, "pe=%s\n", lGetString(jatep, JAT_granted_pe) ? lGetString(jatep, JAT_granted_pe) : "none");
   ocs_config_printf(cfg, "pe_slots=%d\n", pe_slots);
   ocs_config_printf(cfg, "host_slots=%d\n", host_slots);

   /* write pe related data */
   if (lGetString(jatep, JAT_granted_pe)) {
      lListElem *pep = nullptr;
      /* no pe start/stop for petasks */
      if (petep == nullptr) {
         pep = lGetObject(jatep, JAT_pe_object);
      }
      ocs_config_printf(cfg, "pe_hostfile=%s/%s/%s\n", execd_spool_dir, active_dir_buffer, PE_HOSTFILE);
      ocs_config_printf(cfg, "pe_start=%s\n", pep != nullptr && lGetString(pep, PE_start_proc_args) ?
                                              lGetString(pep, PE_start_proc_args) : "none");
      ocs_config_printf(cfg, "pe_stop=%s\n", pep != nullptr && lGetString(pep, PE_stop_proc_args) ?
                                             lGetString(pep, PE_stop_proc_args) : "none");

      /* build path for stdout of pe scripts */
      sge_get_path(qualified_hostname,
                   lGetList(jep, JB_stdout_path_list), cwd,
                   lGetString(jep, JB_owner),
                   lGetString(jep, JB_job_name),
                   job_id,
                   job_is_array(jep) ? ja_task_id : 0,
                   SGE_PAR_STDOUT, pe_stdout_path, SGE_PATH_MAX);
      ocs_config_printf(cfg, "pe_stdout_path=%s\n", pe_stdout_path);

      /* build path for stderr of pe scripts */
      sge_get_path(qualified_hostname,
                   lGetList(jep, JB_stderr_path_list), cwd,
                   lGetString(jep, JB_owner),
                   lGetString(jep, JB_job_name),
                   job_id,
                   job_is_array(jep) ? ja_task_id : 0,
                   SGE_PAR_STDERR, pe_stderr_path, SGE_PATH_MAX);
      ocs_config_printf(cfg, "pe_stderr_path=%s\n", pe_stderr_path);
   }

   shell_start_mode = mconf_get_shell_start_mode();
   ocs_config_printf(cfg, "shell_start_mode=%s\n",
                     job_get_shell_start_mode(jep, master_q, shell_start_mode));
   sge_free(&shell_start_mode);
   /* we need the basename for loginshell test */
   shell = strrchr(shell_path, '/');
   if (!shell)
      shell = shell_path;
   else
      shell++;

   ocs_config_printf(cfg, "use_login_shell=%d\n", ck_login_sh(shell) ? 1 : 0);

   /* the following values are needed by the reaper */
   if (mailrec_unparse(lGetList(jep, JB_mail_list), mail_str, sizeof(mail_str))) {
      ERROR(MSG_MAIL_MAILLISTTOOLONG_U, sge_u32c(job_id));
   }
   ocs_config_printf(cfg, "mail_list=%s\n", mail_str);
   ocs_config_printf(cfg, "mail_options=" sge_u32 "\n", lGetUlong(jep, JB_mail_options));
   ocs_config_printf(cfg, "forbid_reschedule=%d\n", mconf_get_forbid_reschedule());
   ocs_config_printf(cfg, "forbid_apperror=%d\n", mconf_get_forbid_apperror());
   ocs_config_printf(cfg, "queue=%s\n", lGetString(master_q, QU_qname));
   ocs_config_printf(cfg, "host=%s\n", lGetHost(master_q, QU_qhostname));
   {
      dstring range_string = DSTRING_INIT;
      range_list_print_to_string(processor_set, &range_string, true, false, false);
      ocs_config_printf(cfg, "processors=%s\n", sge_dstring_get_string(&range_string));
      sge_dstring_free(&range_string);


      if (sge_dstring_get_string(&core_binding_strategy_string) == nullptr) {
         processor_binding_strategy = "nullptr";
      } else {
         processor_binding_strategy = sge_dstring_get_string(&core_binding_strategy_string);
      }
      /* write binding strategy */
      ocs_config_printf(cfg, "binding=%s\n", processor_binding_strategy);

   }
   if (petep != nullptr) {
      ocs_config_printf(cfg, "job_name=%s\n", lGetString(petep, PET_name));
   } else {
      ocs_config_printf(cfg, "job_name=%s\n", lGetString(jep, JB_job_name));
   }
   ocs_config_printf(cfg, "job_id=" sge_uu32 "\n", job_id);
   ocs_config_printf(cfg, "ja_task_id=" sge_u32 "\n", job_is_array(jep) ? ja_task_id : 0);
   if (petep != nullptr) {
      ocs_config_printf(cfg, "pe_task_id=%s\n", pe_task_id);
   }
   ocs_config_printf(cfg, "account=%s\n",
                     (lGetString(jep, JB_account) ? lGetString(jep, JB_account) : DEFAULT_ACCOUNT));
   if (petep != nullptr) {
      ocs_config_printf(cfg, "submission_time=" sge_u64 "\n", lGetUlong64(petep, PET_submission_time));
   } else {
      ocs_config_printf(cfg, "submission_time=" sge_u64 "\n", lGetUlong64(jep, JB_submission_time));
   }

   {
      u_long32 notify = 0;
      if (lGetBool(jep, JB_notify))
         parse_ulong_val(nullptr, &notify, TYPE_TIM, lGetString(master_q, QU_notify), nullptr, 0);
      ocs_config_printf(cfg, "notify=" sge_u32 "\n", notify);
   }

   /*
   ** interactive (qsh) jobs have no exec file
   */
   if (!lGetString(jep, JB_script_file)) {
      u_long32 jb_now;
      if (petep != nullptr) {
         jb_now = JOB_TYPE_QRSH;
      } else {
         jb_now = lGetUlong(jep, JB_type);
      }

      if (!(JOB_TYPE_IS_QLOGIN(jb_now) ||
            JOB_TYPE_IS_QRSH(jb_now) ||
            JOB_TYPE_IS_QRLOGIN(jb_now))) {
         char *xterm = mconf_get_xterm();
         DPRINTF("interactive job\n");
         /*
         ** get xterm configuration value
         */

         if (xterm) {
            ocs_config_printf(cfg, "exec_file=%s\n", xterm);
            DPRINTF("exec_file=%s\n", xterm);
         } else {
            snprintf(err_str, err_length, SFNMAX, MSG_EXECD_NOXTERM);
            FCLOSE(fp);
            lFreeList(&environmentList);
            sge_dstring_free(&core_binding_strategy_string);
            DRETURN(-2);
            /*
            ** this causes a general failure
            */
         }
         sge_free(&xterm);
      }
   }

   if ((cp = lGetString(jep, JB_project)) && *cp != '\0')
      ocs_config_printf(cfg, "acct_project=%s\n", cp);
   else
      ocs_config_printf(cfg, "acct_project=none\n");


   {
      const lList *args;
      const lListElem *se;

      int nargs = 1;

      /* for pe tasks we have no args - the daemon (rshd etc.) to start
       * comes from the cluster configuration
       */
      if (petep != nullptr) {
         args = nullptr;
      } else {
         args = lGetList(jep, JB_job_args);
      }

      ocs_config_printf(cfg, "njob_args=" sge_uu32 "\n", lGetNumberOfElem(args));

      for_each_ep(se, args) {
         const char *arg = lGetString(se, ST_name);
         if (arg != nullptr) {
            ocs_config_printf(cfg, "job_arg%d=%s\n", nargs++, arg);
         } else {
            ocs_config_printf(cfg, "job_arg%d=\n", nargs++);
         }
      }
   }

   ocs_config_printf(cfg, "queue_tmpdir=%s\n", lGetString(master_q, QU_tmpdir));
   /*
   ** interactive jobs need a display to send output back to (only qsh - JG)
   */
   if (!lGetString(jep, JB_script_file)) {         /* interactive job  */
      u_long32 jb_now;
      if (petep != nullptr) {
         jb_now = JOB_TYPE_QRSH;
      } else {
         jb_now = lGetUlong(jep, JB_type);    /* detect qsh case  */
      }

      /* check DISPLAY variable for qsh jobs */
      if (JOB_TYPE_IS_QSH(jb_now)) {
         lList *answer_list = nullptr;

         if (job_check_qsh_display(jep, &answer_list, false) == STATUS_OK) {
            env = lGetElemStr(lGetList(jep, JB_env_list), VA_variable, "DISPLAY");
            ocs_config_printf(cfg, "display=%s\n", lGetString(env, VA_value));
         } else {
            /* JG: TODO: the whole function should not use err_str to return
             *           error descriptions, but an answer list.
             */
            const char *error_string = lGetString(lFirst(answer_list), AN_text);
            if (error_string != nullptr) {
               snprintf(err_str, err_length, SFNMAX, error_string);
            }
            lFreeList(&answer_list);
            lFreeList(&environmentList);
            FCLOSE(fp);
            sge_dstring_free(&core_binding_strategy_string);
            DRETURN(-1);
         }
      }
   }

   /* if "pag_cmd" is not set, do not use AFS setup for this host */
   pag_cmd = mconf_get_pag_cmd();
   if (feature_is_enabled(FEATURE_AFS_SECURITY) && pag_cmd &&
       strlen(pag_cmd) && strcasecmp(pag_cmd, "none")) {
      ocs_config_printf(cfg, "use_afs=1\n");

      shepherd_name = SGE_COSHEPHERD;
      snprintf(coshepherd_path, sizeof(coshepherd_path), "%s/%s/%s", binary_path, sge_get_arch(), shepherd_name);
      ocs_config_printf(cfg, "coshepherd=%s\n", coshepherd_path);
      set_token_cmd = mconf_get_set_token_cmd();
      ocs_config_printf(cfg, "set_token_cmd=%s\n", set_token_cmd ? set_token_cmd : "none");
      sge_free(&set_token_cmd);
      ocs_config_printf(cfg, "token_extend_time=%d\n", (int) mconf_get_token_extend_time());
   } else {
      ocs_config_printf(cfg, "use_afs=0\n");
   }
   sge_free(&pag_cmd);

   ocs_config_printf(cfg, "admin_user=%s\n", admin_user);

   /* notify method */
   ocs_config_printf(cfg, "notify_kill_type=%d\n", mconf_get_notify_kill_type());
   notify_kill = mconf_get_notify_kill();
   ocs_config_printf(cfg, "notify_kill=%s\n", notify_kill ? notify_kill : "default");
   sge_free(&notify_kill);
   ocs_config_printf(cfg, "notify_susp_type=%d\n", mconf_get_notify_susp_type());
   notify_susp = mconf_get_notify_susp();
   ocs_config_printf(cfg, "notify_susp=%s\n", notify_susp ? notify_susp : "default");
   sge_free(&notify_susp);
   if (mconf_get_use_qsub_gid()) {
      ocs_config_printf(cfg, "qsub_gid=" sge_u32 "\n", lGetUlong(jep, JB_gid));
   } else {
      ocs_config_printf(cfg, "qsub_gid=%s\n", "no");
   }

   /* config for interactive jobs */
   {
      u_long32 jb_now;
      int pty_option;
      if (petep != nullptr) {
         jb_now = JOB_TYPE_QRSH;
      } else {
         jb_now = lGetUlong(jep, JB_type);
      }

      if (petep != nullptr) {
         ocs_config_printf(cfg, "pe_task_id=%s\n", pe_task_id);
      }

      pty_option = (int) lGetUlong(jep, JB_pty);
      if (pty_option < 0 || pty_option > 2) {
         pty_option = 2;   /* 2 = use default */
      }
      ocs_config_printf(cfg, "pty=%d\n", pty_option);

      if (JOB_TYPE_IS_QLOGIN(jb_now) || JOB_TYPE_IS_QRSH(jb_now)
          || JOB_TYPE_IS_QRLOGIN(jb_now)) {
         const lListElem *elem;
         char daemon[SGE_PATH_MAX];

         ocs_config_printf(cfg, "master_host=%s\n", masterhost);
         ocs_config_printf(cfg, "commd_port=-1\n");  /* commd_port not used for GE > 6.0 */

         if ((elem = lGetElemStr(environmentList, VA_variable, "QRSH_PORT")) != nullptr) {
            ocs_config_printf(cfg, "qrsh_control_port=%s\n", lGetString(elem, VA_value));
         }

         snprintf(daemon, sizeof(daemon), "%s/utilbin/%s/", sge_root, arch);

         if(JOB_TYPE_IS_QLOGIN(jb_now)) {
            char* qlogin_daemon = mconf_get_qlogin_daemon();
            ocs_config_printf(cfg, "qlogin_daemon=%s\n", qlogin_daemon);
            sge_free(&qlogin_daemon);
         } else {
            if (JOB_TYPE_IS_QRSH(jb_now)) {
               char *rsh_daemon = mconf_get_rsh_daemon();
               strcat(daemon, "rshd");
               if (strcasecmp(rsh_daemon, "none") == 0) {
                  strcat(daemon, " -l");
                  ocs_config_printf(cfg, "rsh_daemon=%s\n", daemon);
                  write_osjob_id = 0; /* will be done by our rshd */
               } else {
                  ocs_config_printf(cfg, "rsh_daemon=%s\n", rsh_daemon);
                  if (strncmp(daemon, rsh_daemon, strlen(daemon)) == 0) {
                     write_osjob_id = 0; /* will be done by our rshd */
                  }
               }
               sge_free(&rsh_daemon);

               ocs_config_printf(cfg, "qrsh_tmpdir=%s\n", tmpdir);

               if (petep != nullptr) {
                  ocs_config_printf(cfg, "qrsh_pid_file=%s/pid.%s\n", tmpdir, pe_task_id);
               } else {
                  ocs_config_printf(cfg, "qrsh_pid_file=%s/pid\n", tmpdir);
               }
            } else {
               if (JOB_TYPE_IS_QRLOGIN(jb_now)) {
                  char *rlogin_daemon = mconf_get_rlogin_daemon();
                  strcat(daemon, "rlogind");
                  if (strcasecmp(rlogin_daemon, "none") == 0) {
                     strcat(daemon, " -l");
                     ocs_config_printf(cfg, "rlogin_daemon=%s\n", daemon);
                     write_osjob_id = 0; /* will be done by our rlogind */
                  } else {
                     ocs_config_printf(cfg, "rlogin_daemon=%s\n", rlogin_daemon);
                     if (strncmp(daemon, rlogin_daemon, strlen(daemon)) == 0) {
                        write_osjob_id = 0; /* will be done by our rlogind */
                     }
                  }
                  sge_free(&rlogin_daemon);
               }
            }
         }
      }
   }

   /* shall shepherd write osjob_id, or is it done by (our) rshd */
   ocs_config_printf(cfg, "write_osjob_id=%d\n", write_osjob_id);

   /* should the job inherit the execd's environment */
   ocs_config_printf(cfg, "inherit_env=%d\n", (int) mconf_get_inherit_env());

   /* should the addgrp-id be used to kill processes */
   ocs_config_printf(cfg, "enable_addgrp_kill=%d\n", (int) mconf_get_enable_addgrp_kill());

   if (strcasecmp(bootstrap_get_security_mode(), "csp") == 0) {
      csp_mode = true;
   }
   ocs_config_printf(cfg, "csp=%d\n", (int) csp_mode);

   /* with new interactive job support, shepherd needs ignore_fqdn and default_domain */
   ocs_config_printf(cfg, "ignore_fqdn=%d\n", bootstrap_get_ignore_fqdn());
   ocs_config_printf(cfg, "default_domain=%s\n", bootstrap_get_default_domain());

   lFreeList(&environmentList);
   FCLOSE(fp);

   sge_dstring_free(&core_binding_strategy_string);

   // a value with a line break would have added entries of its own, e.g. a job_owner (CS-3489)
   if (!cfg.broken_entry.empty()) {
      snprintf(err_str, err_length, MSG_EXECD_CONFIGLINEBREAK_S, cfg.broken_entry.c_str());
      DRETURN(-3);
   }

   /********************** finished writing config ************************/

   /* test whether we can access scriptfile */
   /*
   ** tightly integrated (qrsh) and interactive jobs dont need to access script file
   */
   if (petep == nullptr) {
      u_long32 jb_now = lGetUlong(jep, JB_type);
      JOB_TYPE_CLEAR_IMMEDIATE(jb_now);            /* batch jobs can also be immediate */
      if (jb_now == 0) {                          /* it is a batch job */
         if (SGE_STAT(str_script_file, &buf)) {
            snprintf(err_str, err_length, MSG_EXECD_UNABLETOFINDSCRIPTFILE_SS,
                     str_script_file, strerror(errno));
            DRETURN(-2);
         }
      }
   }

   shepherd_name = SGE_SHEPHERD;
   snprintf(shepherd_path, sizeof(shepherd_path), "%s/%s/%s", binary_path, arch, shepherd_name);

   if (SGE_STAT(shepherd_path, &buf)) {
      /* second chance: without architecture */
      snprintf(shepherd_path, sizeof(shepherd_path), "%s/%s", binary_path, shepherd_name);
      if (SGE_STAT(shepherd_path, &buf)) {
         snprintf(err_str, err_length, MSG_EXECD_NOSHEPHERD_SSS, arch, shepherd_path, strerror(errno));
         DRETURN(-2);
      }
   }

   // by default the child execs sge_shepherd, see the comment at the fork below
   exec_bg = !ISTRACE;
   exec_path = shepherd_path;

   pag_cmd = mconf_get_pag_cmd();
   shepherd_cmd = mconf_get_shepherd_cmd();
   if (shepherd_cmd && strlen(shepherd_cmd) &&
       strcasecmp(shepherd_cmd, "none")) {
      if (SGE_STAT(shepherd_cmd, &buf)) {
         snprintf(err_str, err_length, MSG_EXECD_NOSHEPHERDWRAP_SS, shepherd_cmd, strerror(errno));
         sge_free(&pag_cmd);
         sge_free(&shepherd_cmd);
         DRETURN(-2);
      }
      exec_path = shepherd_cmd;
   }
   else if (mconf_get_do_credentials() && feature_is_enabled(FEATURE_DCE_SECURITY)) {
      snprintf(dce_wrapper_cmd, sizeof(dce_wrapper_cmd), "/%s/utilbin/%s/starter_cred", sge_root, arch);
      if (SGE_STAT(dce_wrapper_cmd, &buf)) {
         snprintf(err_str, err_length, MSG_DCE_NOSHEPHERDWRAP_SS, dce_wrapper_cmd, strerror(errno));
         sge_free(&pag_cmd);
         sge_free(&shepherd_cmd);
         DRETURN(-2);
      }
      exec_path = dce_wrapper_cmd;
      exec_bg = false; // the DCE wrapper has always been started without -bg
   } else if (feature_is_enabled(FEATURE_AFS_SECURITY) && pag_cmd &&
              strlen(pag_cmd) && strcasecmp(pag_cmd, "none")) {
      int fd, len;
      const char *cp;

      if (SGE_STAT(coshepherd_path, &buf)) {
         shepherd_name = SGE_COSHEPHERD;
         snprintf(coshepherd_path, sizeof(coshepherd_path), "%s/%s", binary_path, shepherd_name);
         if (SGE_STAT(coshepherd_path, &buf)) {
            snprintf(err_str, err_length, MSG_EXECD_NOCOSHEPHERD_SSS, arch, coshepherd_path, strerror(errno));
            sge_free(&pag_cmd);
            sge_free(&shepherd_cmd);
            DRETURN(-2);
         }
      }
      set_token_cmd = mconf_get_set_token_cmd();
      if (!set_token_cmd ||
          !strlen(set_token_cmd) || !mconf_get_token_extend_time()) {
         snprintf(err_str, err_length, SFNMAX, MSG_EXECD_AFSCONFINCOMPLETE);
         sge_free(&pag_cmd);
         sge_free(&shepherd_cmd);
         DRETURN(-2);
      }
      sge_free(&set_token_cmd);

      /* JG: TODO (254) use function sge_get_active_job.... */
      str_fname = sge_dstring_sprintf(&dstr_fname, "%s/%s", active_dir_buffer, TOKEN_FILE);
      if ((fd = SGE_OPEN3(str_fname, O_RDWR | O_CREAT | O_TRUNC, 0600)) == -1) {
         snprintf(err_str, err_length, MSG_EXECD_NOCREATETOKENFILE_S, strerror(errno));
         sge_free(&pag_cmd);
         sge_free(&shepherd_cmd);
         DRETURN(-2);
      }

      cp = lGetString(jep, JB_tgt);
      if (!cp || !(len = strlen(cp))) {
         snprintf(err_str, err_length, SFNMAX, MSG_EXECD_TOKENZERO);
         sge_free(&pag_cmd);
         sge_free(&shepherd_cmd);
         DRETURN(-3); /* problem of this user */
      }
      if (write(fd, cp, len) != len) {
         snprintf(err_str, err_length, MSG_EXECD_NOWRITETOKEN_S, strerror(errno));
         sge_free(&pag_cmd);
         sge_free(&shepherd_cmd);
         DRETURN(-2);
      }
      close(fd);

      // the shepherd is started by the PAG command
      exec_pag = true;
      exec_path = pag_cmd;
      exec_pag_cmdline = std::string("exec ") + shepherd_path + (exec_bg ? " -bg" : "");
   }
   sge_free(&pag_cmd);
   sge_free(&shepherd_cmd);

   /* send mail to users if requested */
   if (petep == nullptr) {
      if (VALID(MAIL_AT_BEGINNING, lGetUlong(jep, JB_mail_options))) {
         dstring subject = DSTRING_INIT;
         dstring body = DSTRING_INIT;
         dstring ds = DSTRING_INIT;

         sge_ctime64(lGetUlong64(jatep, JAT_start_time), &ds);

         if (job_is_array(jep)) {
            sge_dstring_sprintf(&subject, MSG_MAIL_STARTSUBJECT_UUS, sge_u32c(job_id),
                                sge_u32c(ja_task_id), lGetString(jep, JB_job_name));
            sge_dstring_sprintf(&body, MSG_MAIL_STARTBODY_UUSSSSS,
                                sge_u32c(job_id),
                                sge_u32c(ja_task_id),
                                lGetString(jep, JB_job_name),
                                lGetString(jep, JB_owner),
                                lGetString(master_q, QU_qname),
                                lGetHost(master_q, QU_qhostname), sge_dstring_get_string(&ds));
         } else {
            sge_dstring_sprintf(&subject, MSG_MAIL_STARTSUBJECT_US, sge_u32c(job_id),
                                lGetString(jep, JB_job_name));
            sge_dstring_sprintf(&body, MSG_MAIL_STARTBODY_USSSSS,
                                sge_u32c(job_id),
                                lGetString(jep, JB_job_name),
                                lGetString(jep, JB_owner),
                                lGetString(master_q, QU_qname),
                                lGetHost(master_q, QU_qhostname), sge_dstring_get_string(&ds));
         }

         cull_mail(EXECD, lGetList(jep, JB_mail_list), sge_dstring_get_string(&subject),
                   sge_dstring_get_string(&body), MSG_MAIL_TYPE_START);
         sge_dstring_free(&ds);
         sge_dstring_free(&subject);
         sge_dstring_free(&body);
      }
   }

   // The rest of what the child needs up to the exec, see the comment after the fork.
   ps_name = std::string(SGE_SHEPHERD) + "-" + std::to_string(job_id);
   // set KRB5CCNAME so shepherd assumes user's identify for access to DFS or AFS file systems
   if ((feature_is_enabled(FEATURE_DCE_SECURITY) ||
        feature_is_enabled(FEATURE_KERBEROS_SECURITY)) &&
       lGetString(jep, JB_cred)) {
      exec_krb5ccname = "KRB5CCNAME=FILE:/tmp/krb5cc_sge_" + std::to_string(job_id);
   }
   DPRINTF("about to exec ->%s< for job ->%s< under queue ->%s<\n", exec_path.c_str(),
           lGetString(jep, JB_job_name), lGetString(master_q, QU_full_name));

   /* Change to jobs directory. Father changes back to cwd. We do this to
      ensure chdir() works before forking. */
   if (chdir(active_dir_buffer)) {
      snprintf(err_str, err_length, MSG_FILE_CHDIR_SS, active_dir_buffer, strerror(errno));
      DRETURN(-2);
   }
   {

      /*
       * Add the signals to the set of blocked signals. Save previous signal
       * mask. We do this before the fork() to avoid any race conditions with
       * signals being immediately sent to the shepherd after the fork.
       * After the fork we  need to restore the oldsignal mask in the execd
       */
      sigemptyset(&sigset);
      sigaddset(&sigset, SIGTTOU);
      sigaddset(&sigset, SIGTTIN);
      sigaddset(&sigset, SIGUSR1);
      sigaddset(&sigset, SIGUSR2);
      sigaddset(&sigset, SIGCONT);
      sigaddset(&sigset, SIGWINCH);
      sigaddset(&sigset, SIGTSTP);
      sigprocmask(SIG_BLOCK, &sigset, &sigset_oset);
   }

   /* now fork and exec the shepherd */
   if (getenv("SGE_FAILURE_BEFORE_FORK")) {
      i = -1;
   } else {
#if defined(SOLARIS)
      i = sge_smf_contract_fork(err_str, err_length);
      if (i == -4) {
          /* Could not load libcontract or libscf */
          sge_exit(1);
      } else if (i < -1) {
          i = -2; /* Disable queue */
      }
#else
      i = fork();
#endif
   }

   if (i != 0) { /* parent or -1 */
      sigprocmask(SIG_SETMASK, &sigset_oset, nullptr);

      if (petep == nullptr) {
         /* nothing to be done for petasks: We do not signal individual petasks, but always the whole jatask */
         lSetUlong64(jep, JB_hard_wallclock_gmt, 0); /* in case we are restarting! */
         lSetUlong(jatep, JAT_pending_signal, 0);
         lSetUlong64(jatep, JAT_pending_signal_delivery_time, 0);
      }

      if (chdir(execd_spool_dir))       /* go back */
         /* if this happens (dont know how) we have a real problem */
         ERROR(MSG_FILE_CHDIR_SS, execd_spool_dir, strerror(errno));
      if (i == -1) {
         if (getenv("SGE_FAILURE_BEFORE_FORK")) {
            snprintf(err_str, err_length, "FAILURE_BEFORE_FORK");
         } else {
            snprintf(err_str, err_length, MSG_EXECD_NOFORK_S, strerror(errno));
         }
      }

      DRETURN(i);
   }

   // From here on this is the child of sge_execd. sge_execd is multi-threaded, and a lock which
   // another thread held at the time of the fork stays locked in the child for ever. Therefore
   // the child must not take any lock until it has exec'd the shepherd: no reading of the
   // configuration, no logging, no memory allocation (CS-3198). Everything it needs has been
   // prepared before the fork.

   {  /* close all fd's except 0,1,2 */
      int keep_open[3];

      keep_open[0] = 0;
      keep_open[1] = 1;
      keep_open[2] = 2;
      sge_close_all_fds(keep_open, 3);
   }

   if (!exec_krb5ccname.empty()) {
      // putenv() keeps the pointer, the string lives until the exec
      putenv(exec_krb5ccname.data());
   }
   if (exec_pag) {
      execlp(exec_path.c_str(), exec_path.c_str(), "-c", exec_pag_cmdline.c_str(), nullptr);
   } else if (exec_bg) {
      execlp(exec_path.c_str(), ps_name.c_str(), "-bg", nullptr);
   } else {
      execlp(exec_path.c_str(), ps_name.c_str(), nullptr);
   }

   /*---------------------------------------------------*/
   /* exec() failed - do what shepherd does if it fails */
   {
      // A char array, not std::string: allocating memory in the child might hang (CS-3198).
      // strerror() is not used either, it may lock in gettext, see exec_job_errno_name().
      char text[SGE_PATH_MAX + 128];
      int exec_errno = errno;
      const char *errno_name = exec_job_errno_name(exec_errno);

      if (errno_name != nullptr) {
         snprintf(text, sizeof(text), "failed to exec shepherd %s for job " sge_u32 ": %s\n",
                  exec_path.c_str(), job_id, errno_name);
      } else {
         snprintf(text, sizeof(text), "failed to exec shepherd %s for job " sge_u32 ": errno %d\n",
                  exec_path.c_str(), job_id, exec_errno);
      }
      exec_job_write_child_file("error", text);
      exec_job_write_child_file("exit_status", "1\n");
   }

   // no exit(): it would run the atexit handlers and destructors of sge_execd
   _exit(1);

FCLOSE_ERROR:
   // reached from the FCLOSE() calls above, in sge_execd before the fork
   CRITICAL(SFNMAX, MSG_EXECD_NOSTARTSHEPHERD);

   exit(1);

   /* just to please insure */
   return -1;
}

/*****************************************************
 check whether a shell should be called as login shell
 *****************************************************/
static int ck_login_sh(char *shell) {
   char *cp;
   char *login_shells;
   int ret;

   DENTER(TOP_LAYER);

   login_shells = mconf_get_login_shells();

   if (login_shells == nullptr) {
      DRETURN(0);
   }

   cp = login_shells;

   while (*cp) {

      /* skip delimiters */
      while (*cp && (*cp == ',' || *cp == ' ' || *cp == '\t')) {
         cp++;
      }

      ret = strncmp(cp, shell, strlen(shell));
      DPRINTF("strncmp(\"%s\", \"%s\", %d) = %d\n", cp, shell, strlen(shell), ret);
      if (!ret) {
         sge_free(&login_shells);
         DRETURN(1);
      }

      /* skip name of shell, proceed until next delimiter */
      while (*cp && *cp != ',' && *cp != ' ' && *cp != '\t') {
         cp++;
      }
   }

   sge_free(&login_shells);

   DRETURN(0);
}


static int
get_nhosts(const lList *gdil_orig) {
   int nhosts = 0;
   const lListElem *ep;
   lList *cache = lCreateList("", STU_Type);
   const char *hostname;

   DENTER(TOP_LAYER);
   for_each_ep(ep, gdil_orig) {
      hostname = lGetHost(ep, JG_qhostname);
      if (lGetElemStr(cache, STU_name, hostname) == nullptr) {
         nhosts++;
         lAddElemStr(&cache, STU_name, hostname, STU_Type);
      }
   }
   lFreeList(&cache);

   DRETURN(nhosts);
}

/* creates binding string for config file */
#if defined(OCS_HWLOC)

/****** exec_job/create_binding_strategy_string_linux() ************************
*  NAME
*     create_binding_strategy_string_linux() -- Creates the core binding strategy string.
*
*  SYNOPSIS
*     static bool create_binding_strategy_string_linux(dstring* result,
*     lListElem *jep, char** rankfileinput)
*
*  FUNCTION
*     Creates the core binding strategy string depending on the given request in
*     the CULL list. This string is written in the config file in order to
*     tell the shepherd which binding has to be performed.
*
*
*  INPUTS
*     lListElem *jep       - CULL list with the core binding request
*
*  OUTPUTS
*     dstring* result      - Contains the string which is written in config file.
*     char** rankfileinput - String which is written in the pe_hostfile when requested.
*
*  RESULT
*     static bool - returns true in case of success otherwise false
*
*  NOTES
*     MT-NOTE: create_binding_strategy_string_linux() is not MT safe
*
*******************************************************************************/
static bool create_binding_strategy_string_linux(dstring *result, lListElem *jep,
                                                 char **rankfileinput) {
   /* temporary result string with or without "env:" prefix (when environment
      variable for binding should be set or not) */
   dstring tmp_result = DSTRING_INIT;
   bool retval;

   /* binding strategy */
   const lListElem *binding_elem = nullptr;
   const lList *binding = lGetList(jep, JB_binding);

   DENTER(TOP_LAYER);

   if (binding != nullptr) {
      /* get sublist */
      if ((binding_elem = lFirst(binding)) != nullptr) {

         /* re-create the binding string (<strategy>:<parameter>:<parameter>) */

         /* check if a leading "env_" or "pe_" is needed */
         if (lGetUlong(binding_elem, BN_type) == BINDING_TYPE_ENV) {
            /* we have just to set the environment variable SGE_BINDING for the
               job */
            sge_dstring_append(result, "env_");

         } else if (lGetUlong(binding_elem, BN_type) == BINDING_TYPE_PE) {
            /* we have to attach settings to the pe_hostfile */
            sge_dstring_append(result, "pe_");
         }

         if (strcmp(lGetString(binding_elem, BN_strategy), "linear") == 0) {

            retval = linear_linux(&tmp_result, binding_elem, false);

         } else if (strcmp(lGetString(binding_elem, BN_strategy), "linear_automatic") == 0) {

            retval = linear_linux(&tmp_result, binding_elem, true);

         } else if (strcmp(lGetString(binding_elem, BN_strategy), "striding") == 0) {

            retval = striding_linux(&tmp_result, binding_elem, false);

         } else if (strcmp(lGetString(binding_elem, BN_strategy), "striding_automatic") == 0) {

            retval = striding_linux(&tmp_result, binding_elem, true);

         } else if (strcmp(lGetString(binding_elem, BN_strategy), "explicit") == 0) {

            retval = explicit_linux(&tmp_result, binding_elem);

         } else {

            /* BN_strategy does not contain anything usefull */
            retval = false;
         }

        if (retval != false) {
           /* parse the topology used by the job out of the string (it is at the
              end) and convert it to "<socket>,<core>:<socket>,<core>:..." but just
              when config binding element has prefix "pe_" */
           if (lGetUlong(binding_elem, BN_type) == BINDING_TYPE_PE) {
              /* generate pe_hostfile input */
              if (!parse_job_accounting_and_create_logical_list(
                     sge_dstring_get_string(&tmp_result), rankfileinput)) {
                 WARNING("Core binding: Couldn't create input for pe_hostfile");
                 retval = false;
              }
           }
           /* append result to the prefix */
           sge_dstring_append_dstring(result, &tmp_result);
        }
      } else {
         INFO("Core binding: No CULL sublist for binding found!");
         retval = false;
      }
   } else {
      INFO("Core binding: Couldn't get binding sublist");
      retval = false;
   }

   if (!retval) {
      sge_dstring_clear(result);
      sge_dstring_append(result, "nullptr");
   }

   sge_dstring_free(&tmp_result);

   DRETURN(retval);
}

/****** exec_job/linear_linux() ************************************************
*  NAME
*     linear_linux() -- Creates a binding request string from request (CULL list).
*
*  SYNOPSIS
*     static bool linear_linux(dstring* result, lListElem* binding_elem, const
*     bool automatic)
*
*  FUNCTION
*     Tries to allocate processor cores according the request in the binding_elem.
*     If this is possible the cores are listed in the result string and true
*     is returned.
*
*     Linear means that the job is tried to be accomodated on a single socket,
*     if this is not possible than the remaining cores are taken from another
*     free socket (or afterwards from that socket with the most free cores).
*
*     Linear with automatic=false means that the same algorithms as for striding
*     with automatic=false is applied. Both have a core requested to be the
*     first core. This core is taken and his successors if this is possible
*     otherwise no binding is done at all.
*
*     In case of success the cores were marked internally as beeing bound.
*
*  INPUTS
*     lListElem* binding_elem - List containing the binding request.
*     const bool automatic    - If the start core to allocate is given or not.
*
*  OUTPUTS
*     dstring* result         - String containing the requested cores if possible.
*
*  RESULT
*     static bool - True in case core binding was possible.
*
*  NOTES
*     MT-NOTE: linear_linux() is not MT safe
*
*******************************************************************************/
static bool linear_linux(dstring *result, const lListElem *binding_elem, const bool automatic) {
   int first_socket = 0;
   int first_core = 0;
   int used_first_socket = 0;
   int used_first_core = 0;
   int amount = 0;
   char *topo_job = nullptr;
   int topo_job_length = 0;
   bool retval;

   DENTER(TOP_LAYER);

   amount = (int) lGetUlong(binding_elem, BN_parameter_n);

   /* check if first socket and first core have to be determined by execd or
      not */
   if (!automatic) {
      /* we have to retrieve socket,core to begin with when explicitly given */
      first_socket = (int) lGetUlong(binding_elem, BN_parameter_socket_offset);
      first_core = (int) lGetUlong(binding_elem, BN_parameter_core_offset);
   }

   /* check if the resources are free and binding could be performed from
      shephered */

   if (automatic) {
      /* user has not specified where to begin, this has now beeing
         figured out automatically */
      int *list_of_sockets = nullptr;
      int samount = 0;
      int *list_of_cores = nullptr;
      int camount = 0;

      if (get_linear_automatic_socket_core_list_and_account(amount,
                                                            &list_of_sockets, &samount, &list_of_cores, &camount,
                                                            &topo_job, &topo_job_length)) {

         int cn;
         /* could get the socket,core pairs to bind to   */
         /* tell it to shepherd like an explicit request */
         sge_dstring_sprintf(result, "%s:",
                             "explicit");
         /* add the list of socket,core pairs */
         for (cn = 0; cn < camount; cn++) {
            dstring pair = DSTRING_INIT;
            sge_dstring_sprintf(&pair, "%d,%d:", list_of_sockets[cn],
                                list_of_cores[cn]);
            sge_dstring_append_dstring(result, &pair);
            sge_dstring_free(&pair);
         }

         /* finally add the topology */
         sge_dstring_append(result, topo_job);

         /* free lists */
         sge_free(&list_of_sockets);
         sge_free(&list_of_cores);

         retval = true;

      } else {
         /* there was a problem allocating the cores */
         DPRINTF("ERROR: Couldn't allocate cores with respect to binding request!");
         sge_dstring_append(result, "nullptr");
         retval = false;
      }

   } else {
      /* we have already a socket,core tuple to start with, therefore we
         use this one if possible or do not do any binding */
      if (get_striding_first_socket_first_core_and_account(amount, 1, first_socket,
                                                           first_core, automatic, &used_first_socket, &used_first_core,
                                                           &topo_job,
                                                           &topo_job_length)) {

         /* only "linear" is allowed in config file, because execd has to figure
            out first <socket,core> to bind to (not shepherd - because of race
            conditions) */
         sge_dstring_sprintf(result, "%s:%d:%d,%d:%s",
                             "linear",
                             amount,
                             first_socket,
                             first_core,
                             topo_job);

         retval = true;

      } else {
         /* couldn't allocate cores */
         DPRINTF("ERROR: Couldn't allocate cores with respect to binding request!");
         sge_dstring_append(result, "nullptr");
         retval = false;
      }
   }

   /* free topology string */
   sge_free(&topo_job);

   DRETURN(retval);
}


/****** exec_job/striding_linux() **********************************************
*  NAME
*     striding_linux() -- Creates a binding request string from request (CULL list).
*
*  SYNOPSIS
*     static bool striding_linux(dstring* result, lListElem* binding_elem,
*     const bool automatic)
*
*  FUNCTION
*     Tries to allocate processor cores according the request in the binding_elem.
*     If this is possible the cores are listed in the result string and true
*     is returned.
*     Striding means that cores with a specific distance (the step size) are
*     tried to be used. In case of automatic=false the first core to allocate
*     is given in the CULL list (binding_elem). If the request could not be
*     fulfilled the function returns false.
*
*     In case of success the cores were marked internally as beeing bound.
*
*  INPUTS
*     lListElem* binding_elem - The CULL list with the request.
*     const bool automatic    - True when the first core have to be searched.
*
*  OUTPUTS
*     dstring* result         - Contains the requested cores is case of success.
*
*  RESULT
*     static bool - true in case of success otherwise false
*
*  NOTES
*     MT-NOTE: striding_linux() is not MT safe
*
*******************************************************************************/
static bool striding_linux(dstring *result, const lListElem *binding_elem, const bool automatic) {
   int first_socket = 0;
   int first_core = 0;
   int used_first_socket = 0;
   int used_first_core = 0;
   char *topo_job = nullptr;
   int topo_job_length = 0;
   bool retval;

   /* get mandatory parameters of -binding striding */
   int amount = (int) lGetUlong(binding_elem, BN_parameter_n);
   int step_size = (int) lGetUlong(binding_elem, BN_parameter_striding_step_size);

   DENTER(TOP_LAYER);

   if (!automatic) {
      /* We have to determine the first socket and core to use for core binding
         automatically. The rest of the cores are then implicitly given by the
         strategy. */

      /* get the start socket and start core which was a submission parameter */
      first_socket = (int) lGetUlong(binding_elem, BN_parameter_socket_offset);
      first_core = (int) lGetUlong(binding_elem, BN_parameter_core_offset);
      DPRINTF("Got starting point for binding (socket, core) %d %d", first_socket, first_core);
   }

   /* try to allocate first core and first socket */
   if (get_striding_first_socket_first_core_and_account(amount, step_size, first_socket,
                                                        first_core, automatic, &used_first_socket, &used_first_core,
                                                        &topo_job, &topo_job_length)) {
      DPRINTF("Found following starting point (socket, core) %d %d\n", used_first_socket, used_first_core);

      /* found first socket and first core ! */
      sge_dstring_sprintf(result, "%s:%d:%d:%d,%d:%s",
                          "striding",
                          amount,
                          step_size,
                          automatic ? used_first_socket : first_socket,
                          automatic ? used_first_core : first_core,
                          topo_job);
      DPRINTF("Found following binding %s\n", sge_dstring_get_string(result));
      retval = true;

   } else {
      /* it was not possible to fit the binding strategy on host
         because it is occupied already or any other reason */
      DPRINTF("ERROR: couldn't allocate cores with respect to binding request");
      sge_dstring_append(result, "nullptr");
      retval = false;
   }

   /* free topology string */
   if (topo_job != nullptr) {
      sge_free(&topo_job);
   }

   /* return core binding string */
   DRETURN(retval);
}


/****** exec_job/explicit_linux() **********************************************
*  NAME
*     explicit_linux() -- Creates a binding request string from request (CULL list).
*
*  SYNOPSIS
*     static bool explicit_linux(dstring* result, lListElem* binding_elem)
*
*  FUNCTION
*     Tries to allocate processor cores according the request in the binding_elem.
*     If this is possible the cores are listed in the result string and true
*     is returned.
*
*     Explicit means that specific cores (as socket, core list) are requested
*     on submission time. If one of these cores can not be allocated (because
*     it is not available on the exution host or it is currently bound) than
*     no binding will be done.
*
*     In case of success the cores were marked internally as beeing bound.
*
*  INPUTS
*     lListElem* binding_elem - List containing the binding request.
*
*  OUTPUTS
*     dstring* result         - String containing the requested cores if possible.
*
*  RESULT
*     static bool - true in case of success otherwise false
*
*  NOTES
*     MT-NOTE: explicit_linux() is not MT safe
*
*******************************************************************************/
static bool explicit_linux(dstring *result, const lListElem *binding_elem) {
   /* pointer to string which contains the <socket>,<core> pairs */
   const char *request = nullptr;

   /* the topology used by the job */
   char *topo_by_job = nullptr;
   int topo_by_job_length;

   /* the from the request extracted sockets and cores (to bind to) */
   int *socket_list = nullptr;
   int *core_list = nullptr;
   int socket_list_length, core_list_length;
   bool retval;

   DENTER(TOP_LAYER);

   request = (char *) lGetString(binding_elem, BN_parameter_explicit);

   /* get the socket and core number lists */
   if (!binding_explicit_extract_sockets_cores(request, &socket_list,
      &socket_list_length, &core_list, &core_list_length)) {
      /* problems while parsing the binding request */
      INFO("Couldn't extract socket and core lists out of string");
      sge_dstring_append(result, "nullptr");
      retval = false;
   } else {

      /* check if cores are free */
      if (binding_explicit_check_and_account(socket_list, socket_list_length,
                                             core_list, core_list_length, &topo_by_job, &topo_by_job_length)) {

         /* was able to account core usage from job */
         sge_dstring_sprintf(result, "%s:%s",
                             request,
                             topo_by_job);
         retval = true;
      } else {

         /* couldn't find an appropriate binding because topology doesn't offer
            it or some cores are already occupied */
         INFO("ERROR: Couldn't determine appropriate core binding %s %d %d %d %d", request, socket_list_length, socket_list[0], core_list_length, core_list[0]);
         sge_dstring_append(result, "nullptr");
         retval = false;
      }
   }

   /* free resources */
   sge_free(&topo_by_job);
   sge_free(&socket_list);
   sge_free(&core_list);

   DRETURN(retval);
}

#endif

#if defined(BINDING_SOLARIS)
/****** exec_job/create_binding_strategy_string_solaris() **********************
*  NAME
*     create_binding_strategy_string_solaris() --  Creates a binding request string from request (CULL list).
*
*  SYNOPSIS
*     static bool create_binding_strategy_string_solaris(dstring* result,
*     lListElem *jep, char* err_str, int err_length, char** env, char**
*     rankfileinput)
*
*  FUNCTION
*     Tries to allocate processor cores according the request in the binding_elem.
*     If this is possible the cores are listed in the result string and true
*     is returned.
*
*     This function dispatches the task to the appropriate helper functions.
*
*     TODO DG: eliminate err_str and err_length.
*
*  INPUTS
*     lListElem *jep       -  The CULL list with the request.
*
*  OUTPUTS
*     dstring* result      - Contains the requested cores is case of success.
*     char* err_str        - Contains error messages in case of errors.
*     int err_length       - Length of the error messages
*     char** env           - Contains the SGE_BINDING content in case of 'env'.
*     char** rankfileinput - Contains the selected cores for pe_hostfile in case of 'pe'.
*
*  RESULT
*     static bool - true in case of success otherwise false.
*
*  NOTES
*     MT-NOTE: create_binding_strategy_string_solaris() is not MT safe
*
*******************************************************************************/
static bool create_binding_strategy_string_solaris(dstring* result,
               lListElem *jep, char* err_str, int err_length, char** env,
               char** rankfileinput)
{

   /* 1. check cull list and check which binding strategy was requested */
   bool retval;
   /* binding strategy */
   const lList *binding = lGetList(jep, JB_binding);
   const lListElem *binding_elem = nullptr;

   DENTER(TOP_LAYER);

   if (binding != nullptr && ((binding_elem = lFirst(binding)) != nullptr)) {

      if (strcmp(lGetString(binding_elem, BN_strategy), "striding_automatic") == 0) {

         /* try to allocate processor set according the settings and account it on
            execution host level */
         retval = striding_solaris(result, binding_elem, true, false, err_str,
                                    err_length, env);

      } else if (strcmp(lGetString(binding_elem, BN_strategy), "striding") == 0) {

         retval = striding_solaris(result, binding_elem, false, false, err_str,
                                    err_length, env);

      } else if(strcmp(lGetString(binding_elem, BN_strategy), "linear_automatic") == 0) {

         retval = linear_automatic_solaris(result, binding_elem, env);

      } else if (strcmp(lGetString(binding_elem, BN_strategy), "linear") == 0) {

         /* use same algorithm than striding with stepsize 1 */
         retval = striding_solaris(result, binding_elem, false, true,
                                    err_str, err_length, env);

      } else if (strcmp(lGetString(binding_elem, BN_strategy), "explicit") == 0) {

         retval = explicit_solaris(result, binding_elem, err_str, err_length, env);

      } else {
         /* no valid binding strategy selected */
         INFO("ERROR: No valid binding strategy in CULL BN_strategy");
         retval = false;
      }

   } else {
      INFO("No CULL JB_binding sublist found");
      retval = false;
   }

   /* in case no core binding is selected or any other error occurred */
   if (!retval) {
      sge_dstring_append(result, "nullptr");
   } else {
      /* in case of -binding PE the string with the socket,core pairs
         must be returned */

      if (result != nullptr && sge_dstring_get_string(result) != nullptr &&
            strstr(sge_dstring_get_string(result), "pe_") != nullptr) {
         retval = parse_job_accounting_and_create_logical_list(
               sge_dstring_get_string(result), rankfileinput);
      }
   }

   /* 7. shepherd have to append current process on processor set */
   DRETURN(retval);
}


/****** exec_job/linear_automatic_solaris() ************************************
*  NAME
*     linear_automatic_solaris() -- Creates core binding string.
*
*  SYNOPSIS
*     static bool linear_automatic_solaris(dstring* result, lListElem*
*     binding_elem, char** env)
*
*  FUNCTION
*    Tries to allocate cores in a "linear" (successive) manner. It beginns with
*    the first free socket on the system. If there are still cores left
*    to be allocated or there is no free socket on the system, the socket
*    with the most free cores is taken. And so on.
*
*  INPUTS
*     lListElem* binding_elem - Cull list containing the core binding request.
*
*  OUTPUTS
*     dstring* result         - String with the allocated cores.
*     char** env              - String with the SGE_BINDING content if neccessary.
*
*  RESULT
*     static bool - true in case of success otherwise false
*
*******************************************************************************/
static bool linear_automatic_solaris(dstring* result, const lListElem* binding_elem,
                                       char** env)
{
   int amount;  /* amount of cores to bind to       */
   binding_type_t type;    /* type of binding (set|env|pe)     */

   /* the <socket, core> tuples on which the job have to be bound to */
   int* list_of_sockets    = nullptr;
   int* list_of_cores      = nullptr;
   int samount             = 0;
   int camount             = 0;

   /* topology used by job */
   char* topo_by_job       = nullptr;
   int topo_by_job_length  = 0;

   /* return value */
   bool retval = false;

   DENTER(TOP_LAYER);

   /* get mandatory parameters of -binding linear */
   amount = (int) lGetUlong(binding_elem, BN_parameter_n);
   type   = (binding_type_t) lGetUlong(binding_elem, BN_type);

   /* get <socket,core> tuples */
   if (get_linear_automatic_socket_core_list_and_account(amount,
         &list_of_sockets, &samount, &list_of_cores, &camount,
         &topo_by_job, &topo_by_job_length)) {

      int processor_set = 0;

      /* 4. create processor set */
      sge_switch2start_user();
      /* create the processor set with the given list of socket and cores */
      processor_set = create_processor_set_explicit_solaris(list_of_sockets,
                         samount, list_of_cores, camount, type, env);
      sge_switch2admin_user();

      /* 5. delete accounting when creating of processor set was not successful */
      if (processor_set < 0) {

         /* free the cores occupied by this job because we couldn't generate processor set */
         free_topology(topo_by_job, topo_by_job_length);

         DPRINTF("Couldn't create processor set");

         retval = false;
      } else {
         /* 6. write processor set id into "binding" in config file */

         /* record processor set id and the topology which the job consumes */
         if (type == BINDING_TYPE_ENV) {
            sge_dstring_sprintf(result, "env_psrset:%d:%s", -1, topo_by_job);
         } else if (type == BINDING_TYPE_PE) {
            sge_dstring_sprintf(result, "pe_psrset:%d:%s", -1, topo_by_job);
         } else {
            sge_dstring_sprintf(result, "psrset:%d:%s", processor_set, topo_by_job);
         }

         retval = true;
      }

   }

   sge_free(&list_of_cores);
   sge_free(&list_of_sockets);
   sge_free(&topo_by_job);

   DRETURN(retval);
}

/****** exec_job/striding_solaris() ********************************************
*  NAME
*     striding_solaris() -- Creates binding request string.
*
*  SYNOPSIS
*     static bool striding_solaris(dstring* result, lListElem* binding_elem,
*     const bool automatic, const bool do_linear, char* err_str, int
*     err_length, char** env)
*
*  FUNCTION
*     Tries to allocate processor cores according the request in the binding_elem.
*     If this is possible the cores are listed in the result string and true
*     is returned.
*     Striding means that cores with a specific distance (the step size) are
*     tried to be used. In case of automatic=false the first core to allocate
*     is given in the CULL list (binding_elem). If the request could not be
*     fulfilled the function returns false.
*
*  INPUTS
*     lListElem* binding_elem - CULL list containing the request.
*     const bool automatic    - Finds first core automatically.
*     const bool do_linear    - In case of linear request.
*
*  OUTPUTS
*     dstring* result         - String with core binding request.
*     char* err_str           - String containing errors in case of.
*     int err_length          - Length of the error string.
*     char** env              - Content of SGE_BINDING env var when requested.
*
*  RESULT
*     static bool - true in case of success false otherwise
*
*  NOTES
*     MT-NOTE: striding_solaris() is not MT safe
*
*******************************************************************************/
static bool striding_solaris(dstring* result, const lListElem* binding_elem, const bool automatic,
   const bool do_linear, char* err_str, int err_length, char** env)
{
   /* 2. check if a starting point exist */
   int first_socket = 0;
   int first_core = 0;
   int used_first_socket = 0;
   int used_first_core = 0;
   int step_size;
   int amount;
   binding_type_t type;

   /* topology consumed by job */
   char* topo_by_job       = nullptr;
   int topo_by_job_length  = 0;

   /* return value */
   bool retval = false;

   DENTER(TOP_LAYER);

   /* get mandatory parameters of -binding striding */
   amount = (int) lGetUlong(binding_elem, BN_parameter_n);
   type   = (binding_type_t) lGetUlong(binding_elem, BN_type);

   if (!do_linear) {
      step_size = (int) lGetUlong(binding_elem, BN_parameter_striding_step_size);
   } else {
      /* in case of "linear" binding the stepsize is one */
      step_size = 1;
   }

   /* in automatic mode the socket,core pair which is bound first is determined
      automatically */
   if (!automatic) {
      /* get the start socket and start core which was a submission parameter */
      DPRINTF("Get user defined starting point for binding (socket, core)");
      first_socket = (int) lGetUlong(binding_elem, BN_parameter_socket_offset);
      first_core = (int) lGetUlong(binding_elem, BN_parameter_core_offset);
   } else {
      DPRINTF("Do determine starting point automatically");
   }

   /* try to allocate first core and first socket */
   if (get_striding_first_socket_first_core_and_account(amount, step_size,
         first_socket, first_core, automatic, &used_first_socket, &used_first_core,
         &topo_by_job, &topo_by_job_length)) {

      int processor_set = 0;

      /* check against errors: in automatic case the used first socket (and core)
         must be the same than the first socket (and core) from user parameters */
      if (!automatic && (first_socket != used_first_socket
            || first_core != used_first_core)) {
         /* we've a bug */
         DPRINTF("The starting point for binding is not like the user specified!");
      }

      /* we found a socket and a core we can use as start point */
      DPRINTF("Found a socket and a core as starting point for binding");

      /* 4. create processor set */

      sge_switch2start_user();

      processor_set = create_processor_set_striding_solaris(used_first_socket,
         used_first_core, amount, step_size, type, env);

      sge_switch2admin_user();

      /* 5. delete accounting when creating of processor set was not successful */
      if (processor_set < 0) {

         snprintf(err_str, err_length, "binding: couldn't create processor set");

         /* free the cores occupied by this job because we couldn't generate processor set */
         free_topology(topo_by_job, topo_by_job_length);

         DPRINTF("Couldn't create processor set");

         retval = false;
      } else {
         /* 6. write processor set id into "binding" in config file */

         snprintf(err_str, err_length, "binding: created processor set");

         retval = true;
         /* record processor set id and the topology which the job consumes */
         if (type == BINDING_TYPE_ENV) {
            sge_dstring_sprintf(result, "env_psrset:%d:%s", -1, topo_by_job);
         } else if (type == BINDING_TYPE_PE) {
            sge_dstring_sprintf(result, "pe_psrset:%d:%s", -1, topo_by_job);
         } else {
            sge_dstring_sprintf(result, "psrset:%d:%s", processor_set, topo_by_job);
         }

      }

   } else {

      snprintf(err_str, err_length, "binding: strategy does not fit on execution host");

      DPRINTF("Didn't find socket,core to start binding with");
      retval = false;
   }

   sge_free(&topo_by_job);

   DRETURN(retval);
}

/****** exec_job/explicit_solaris() ********************************************
*  NAME
*     explicit_solaris() -- Creates a binding request string from request (CULL list).
*
*  SYNOPSIS
*     static bool explicit_solaris(dstring* result, lListElem* binding_elem,
*     char* err_str, int err_length, char** env)
*
*  FUNCTION
*     Creates a binding request string out of the explicit core binding request.
*
*  INPUTS
*     lListElem* binding_elem - List containing the binding request.
*
*  OUTPUTS
*     dstring* result         - String containing the core bindin request.
*     char* err_str           - String containing possible errors.
*     int err_length          - Length of the error string.
*     char** env              - String containing the SGE_BINDING env var content
*                               when requested.
*
*  RESULT
*     static bool - true in case the request could be fulfilled otherwise false
*
*  NOTES
*     MT-NOTE: explicit_solaris() is not MT safe
*
*******************************************************************************/
static bool explicit_solaris(dstring* result, const lListElem* binding_elem, char* err_str,
                                       int err_length, char** env)
{
   /* pointer to string which contains the <socket>,<core> pairs */
   const char* request = nullptr;

   /* the from the request extracted sockets and cores (to bind to) */
   int* socket_list = nullptr;
   int* core_list = nullptr;
   int socket_list_length, core_list_length;

   int processor_set = 0;
   binding_type_t type;
   bool retval = false;

   DENTER(TOP_LAYER);

   /* get the socket and core numbers */
   request = (char*) lGetString(binding_elem, BN_parameter_explicit);
   type   = (binding_type_t) lGetUlong(binding_elem, BN_type);


   INFO("request: %s", request);

   if (!binding_explicit_extract_sockets_cores(request, &socket_list,
            &socket_list_length, &core_list, &core_list_length)) {
      /* problems while parsing the binding request */
      snprintf(err_str, err_length, "binding: couldn't parse explicit parameter");
      INFO("Couldn't parse binding explicit parameter");
      retval = false;
   } else {
      /* the topology used by the job */
      char* topo_by_job = nullptr;
      int topo_by_job_length;

      /* check if socket and core numbers are free */
      if (binding_explicit_check_and_account(socket_list, socket_list_length,
         core_list, core_list_length, &topo_by_job, &topo_by_job_length)) {
         /* it is possible to bind to the given cores */

         /* create the processor set as user root */
         sge_switch2start_user();

         processor_set = create_processor_set_explicit_solaris(socket_list,
            socket_list_length, core_list, core_list_length, type, env);

         sge_switch2admin_user();

         if (processor_set < 0) {
            /* creating processor set was not possible (could be also because
               these are ALL remaining cores on system [one must left])
               TODO DG check this in create_processor_set method */
            snprintf(err_str, err_length, "binding: couldn't create processor set");
            /* free the cores occupied by this job because we couldn't generate processor set */
            free_topology(topo_by_job, topo_by_job_length);
            INFO("Could't create processor set in order to bind job to.");
            retval = false;
         } else {

            /* record processor set id and the topology which the job consumes */
            if (type == BINDING_TYPE_ENV) {
               sge_dstring_sprintf(result, "env_psrset:%d:%s", -1, topo_by_job);
            } else if (type == BINDING_TYPE_PE) {
               sge_dstring_sprintf(result, "pe_psrset:%d:%s", -1, topo_by_job);
            } else {
               sge_dstring_sprintf(result, "psrset:%d:%s", processor_set, topo_by_job);
            }

            /* write processor set id into "binding" in config file */
            snprintf(err_str, err_length, "binding: created processor set");

            retval = true;
         }

      } else {
         /* "binding explicit" with the given cores is not possible */
         snprintf(err_str, err_length, "binding: strategy does not fit on execution host");
         INFO("Binding strategy does not fit on execution host");
         retval = false;
      }

      sge_free(&core_list);
      sge_free(&socket_list);
      sge_free(&topo_by_job);
   }

   DRETURN(retval);
}

#endif


#if defined(BINDING_SOLARIS) || defined(OCS_HWLOC)

/****** exec_job/parse_job_accounting_and_create_logical_list() ****************
*  NAME
*     parse_job_accounting_and_create_logical_list() -- Creates the core list out of accounting string.
*
*  SYNOPSIS
*     static bool parse_job_accounting_and_create_logical_list(const char*
*     binding_string, char** rankfileinput)
*
*  FUNCTION
*     Creates the input for the rankfile out of the core binding string
*     which is written in the config file in the active_jobs directory.
*
*  INPUTS
*     const char* binding_string - Pointer to the core binding string.
*
*  OUTPUTS
*     char** rankfileinput       - String with logical socket,core list.
*
*  RESULT
*     static bool - true when string with socket,core list was created
*
*  NOTES
*     MT-NOTE: parse_job_accounting_and_create_logical_list() is MT safe
*
*******************************************************************************/
static bool parse_job_accounting_and_create_logical_list(const char *binding_string,
                                                         char **rankfileinput) {
   bool retval;

   int *sockets = nullptr;
   int *cores = nullptr;
   int amount = 0;

   const char *pos;

   DENTER(TOP_LAYER);

   /* get the position of the "SCCSCc" job accounting string in string */
   pos = binding_get_topology_for_job(binding_string);

   /* convert job usage in terms of the topology string into
      a list as string */
   if (!topology_string_to_socket_core_lists(pos, &sockets, &cores, &amount)) {
      WARNING("Core binding: Couldn't parse job topology string! %s", pos);
      retval = false;
   } else if (amount > 0) {

      /* build the string */
      int i;
      dstring full = DSTRING_INIT;
      dstring pair = DSTRING_INIT;

      for (i = 0; i < (amount - 1); i++) {
         sge_dstring_sprintf(&pair, "%d,%d:", sockets[i], cores[i]);
         sge_dstring_append_dstring(&full, &pair);
         sge_dstring_clear(&pair);
      }
      /* the last pair does not have the ":" at the end */
      sge_dstring_sprintf(&pair, "%d,%d", sockets[amount - 1], cores[amount - 1]);
      sge_dstring_append_dstring(&full, &pair);

      /* allocate memory for the output variable "rankfileinput" */
      *rankfileinput = sge_strdup(nullptr, sge_dstring_get_string(&full));

      if (*rankfileinput == nullptr) {
         WARNING("Core binding: Malloc error");
         retval = false;
      } else {
         INFO("Core binding: PE rankfileinput is %s", *rankfileinput);
         retval = true;
      }

      sge_dstring_free(&pair);
      sge_dstring_free(&full);

      sge_free(&sockets);
      sge_free(&cores);

   } else {
      /* no cores used */
      INFO("Core binding: Couldn't determine any allocated cores for the job");
      *rankfileinput = sge_strdup(nullptr, "<nullptr>");
      retval = true;
   }

   DRETURN(retval);
}

#endif
