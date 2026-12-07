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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Implementation of the Service Management Facility integration
 */

#if defined(SOLARIS)

#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <fcntl.h>
#include <cerrno>
#include <climits>
#include <dlfcn.h>
#include <pthread.h>

#include <string>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_smf.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_log.h"
#include "uti/sge_uidgid.h"
#include "uti/msg_utilib.h"
#include "uti/ocs_strerror.h"

/* Redefinitions from libcontract.h */
typedef void *ct_stathdl_t;

/* Redefinitions from sys/contract.h */
#define CTD_COMMON      0       /* No additional detail */
#define CTD_FIXED       1       /* O(1) info */
#define CTD_ALL         2       /* O(n) info */


/* Redefinitions from sys/contract/process.h */
#define CT_PR_INHERIT   0x1     /* give contract to parent */
#define CT_PR_NOORPHAN  0x2     /* kill when contract is abandoned */
#define CT_PR_PGRPONLY  0x4     /* only kill process group on fatal errors */
#define CT_PR_REGENT    0x8     /* automatically detach inherited contracts */
#define CT_PR_ALLPARAM  0xf

#define CT_PR_EV_EMPTY  0x1     /* contract is empty */
#define CT_PR_EV_FORK   0x2     /* process was forked (and was added) */
#define CT_PR_EV_EXIT   0x4     /* process exited (and left contract) */
#define CT_PR_EV_CORE   0x8     /* process dumps core */
#define CT_PR_EV_SIGNAL 0x10    /* process received fatal signal */
#define CT_PR_EV_HWERR  0x20    /* process experienced uncorrectable error */
#define CT_PR_ALLEVENT  0x3f
#define CT_PR_ALLFATAL  (CT_PR_EV_CORE | CT_PR_EV_SIGNAL | CT_PR_EV_HWERR)

/* Redefinitions from sys/ctfs.h */
#define CTFS_ROOT       "/system/contract"

/* Redefinitions from libscf.h */
typedef struct scf_handle scf_handle_t;
typedef struct scf_simple_prop scf_simple_prop_t;

#define SMF_IMMEDIATE                   0x1
#define SMF_TEMPORARY                   0x2
#define SMF_AT_NEXT_BOOT                0x4

typedef enum scf_error {
     SCF_ERROR_NONE = 1000,          /* no error */
     SCF_ERROR_NOT_BOUND,            /* handle not bound */
     SCF_ERROR_NOT_SET,              /* cannot use unset argument */
     SCF_ERROR_NOT_FOUND,            /* nothing of that name found */
     SCF_ERROR_TYPE_MISMATCH,        /* type does not match value */
     SCF_ERROR_IN_USE,               /* cannot modify while in-use */
     SCF_ERROR_CONNECTION_BROKEN,    /* repository connection gone */
     SCF_ERROR_INVALID_ARGUMENT,     /* bad argument */
     SCF_ERROR_NO_MEMORY,            /* no memory available */
     SCF_ERROR_CONSTRAINT_VIOLATED,  /* required constraint not met */
     SCF_ERROR_EXISTS,               /* object already exists */
     SCF_ERROR_NO_SERVER,            /* repository server unavailable */
     SCF_ERROR_NO_RESOURCES,         /* server has insufficient resources */
     SCF_ERROR_PERMISSION_DENIED,    /* insufficient privileges for action */
     SCF_ERROR_BACKEND_ACCESS,       /* backend refused access */
     SCF_ERROR_HANDLE_MISMATCH,      /* mismatched SCF handles */
     SCF_ERROR_HANDLE_DESTROYED,     /* object bound to destroyed handle */
     SCF_ERROR_VERSION_MISMATCH,     /* incompatible SCF version */
     SCF_ERROR_BACKEND_READONLY,     /* backend is read-only */
     SCF_ERROR_DELETED,              /* object has been deleted */

     SCF_ERROR_CALLBACK_FAILED = 1080, /* user callback function failed */

     SCF_ERROR_INTERNAL = 1101       /* internal error */
} scf_error_t;


/* Our new defines */
#define QMASTER_FMRI "svc:/application/sge/qmaster:"
#define SHADOWD_FMRI "svc:/application/sge/shadowd:"
#define EXECD_FMRI   "svc:/application/sge/execd:"

static int libsLoaded             = -1;
static int libscfLoaded           = -1;
static int libcontractLoaded      = -1;
/// copy of $SMF_FMRI, made once and never destroyed (other threads may still read FMRI at exit)
static std::string *fmri_copy     = nullptr;
static char *FMRI                 = nullptr;
static int useSMF                 = -1;

pthread_once_t FMRIcontrol        = PTHREAD_ONCE_INIT;
pthread_once_t useSMFcontrol      = PTHREAD_ONCE_INIT;
pthread_once_t libscontrol        = PTHREAD_ONCE_INIT;
pthread_once_t libscfcontrol      = PTHREAD_ONCE_INIT;
pthread_once_t libcontractcontrol = PTHREAD_ONCE_INIT;

/* LIBSCF */
static void* scf_lib = nullptr;
/* Used libscf function pointers */
static scf_error_t (*shared_scf_func__scf_error)();
static const char *(*shared_scf_func__scf_strerror)(scf_error_t);
static scf_simple_prop_t *(*shared_scf_func__scf_simple_prop_get)(scf_handle_t *handle,
     const char *instance, const char *pgname, const char *propname);
static char *(*shared_scf_func__scf_simple_prop_next_astring)(scf_simple_prop_t *prop);
static void (*shared_scf_func__scf_simple_prop_free)(scf_simple_prop_t *prop);
static char *(*shared_scf_func__smf_get_state)(const char *fmri);
static int (*shared_scf_func__smf_disable_instance)(const char *fmri, int flag);

/* LIBCONTRACT */
static void* contract_lib = nullptr;
/* Used libcontract function pointers */
static int (*shared_contract_func__ct_tmpl_activate)(int ctfd);
static int (*shared_contract_func__ct_tmpl_clear)(int ctfd);
static int (*shared_contract_func__ct_tmpl_set_critical)(int ctfd, uint_t flag);
static int (*shared_contract_func__ct_tmpl_set_informative)(int ctfd, uint_t flag);
static int (*shared_contract_func__ct_ctl_abandon)(int ctfd);
static int (*shared_contract_func__ct_status_read)(int ctfd, int flag, ct_stathdl_t *st);
static void (*shared_contract_func__ct_status_free)(ct_stathdl_t st);
static ctid_t(*shared_contract_func__ct_status_get_id)(ct_stathdl_t st);
static int (*shared_contract_func__ct_pr_tmpl_set_fatal)(int ctfd, uint_t flag);
static int (*shared_contract_func__ct_pr_tmpl_set_param)(int ctfd, uint_t flag);


/**
 * @brief Loads func_name symbols from shared library lib_name
 *
 * loads func_name symbols from shared lib lib_name and stores the func_ptr
 *
 * @param lib_ptr pointer to the opened shared lib (dlopen())
 * @param lib_name name of the library (e.g: "libcontract.so") const char *func_name[] - array of library function names to be loaded const void *func_ptr[]  - destination array for each function
 *
 * @return error state 0 - no error 1 - error
 *
 * @note LOCAL helper function
 *
 * @see #init_scf_lib, #init_contract_lib
 */
static int sge_init_lib(void *lib_ptr, const char *lib_name,
                        const char *func_name[], const void *func_ptr[]) {
   DENTER(TOP_LAYER);

   int ret;

   if (lib_ptr == nullptr) {
      lib_ptr = dlopen(lib_name, RTLD_LAZY | RTLD_NODELETE);
      if (lib_ptr != nullptr) {
         int i = 0;
         while (func_name[i] != nullptr) {
             *((int**)(func_ptr[i])) = (int*)dlsym(lib_ptr, func_name[i]);

             if (*((int**)(func_ptr[i])) == nullptr) {
                 DPRINTF("%s: unable to initialize function %s\n", "sge_init_lib", func_name[i]);
                 DRETURN(1);
             } else {
                 DPRINTF("function " SFQ " successfully initialized\n", func_name[i]);
             }
             i++;
         }
         ret = 0;
     } else {
         DPRINTF("Can't open %s library\n", lib_name);
         ret = 1;
     }
 } else {
     ret = 1;
 }
 DRETURN(ret);
}


/**
 * @brief Initialize shared SCF library
 *
 * Stores the required SCF library functions to the appropriate function
 * pointers.
 *
 * @return void
 *
 * @note LOCAL helper function, to be called only in once_libscf_init() as
 *       pthread_once init function
 *
 * @see #once_libscf_init
 */
static void init_scf_lib() {
   DENTER(TOP_LAYER);

   const char *func_name[] = {
           "scf_error",
           "scf_strerror",
           "scf_simple_prop_get",
           "scf_simple_prop_next_astring",
           "scf_simple_prop_free",
           "smf_get_state",
           "smf_disable_instance",
           nullptr};

   const void *func_ptr[] = {
           &shared_scf_func__scf_error,
           &shared_scf_func__scf_strerror,
           &shared_scf_func__scf_simple_prop_get,
           &shared_scf_func__scf_simple_prop_next_astring,
           &shared_scf_func__scf_simple_prop_free,
           &shared_scf_func__smf_get_state,
           &shared_scf_func__smf_disable_instance,
           nullptr};

   if (sge_init_lib(scf_lib, "libscf.so", func_name, func_ptr) == 0) {
      libscfLoaded = 1;
   } else {
      libscfLoaded = 0;
   }
   DRETURN_VOID;
}


/**
 * @brief Initialize shared SCF library
 *
 * Stores the required SCF library functions to the appropriate function
 * pointers.
 *
 * @return result 0 - libscf was not loaded (ERROR) 1 - libscf was loaded (SUCCESS)
 *
 * @note LOCAL helper function, to be called as pthread_once init function
 *
 * @see #sge_smf_init_libs, #sge_smf_temporary_disable_instance
 */
static int once_libscf_init() {
   DENTER(TOP_LAYER);
   /* Init scf lib ONCE */
   if (pthread_once(&libscfcontrol, init_scf_lib) != 0) {
      DPRINTF("once_libscf_init() -> pthread_once call failed: useSMF=%d, libscf=%d, libcontract=%d\n",
              useSMF, libscfLoaded, libcontractLoaded);
      DRETURN(1);
   }
   DPRINTF("once_libscf_init() -> useSMF=%d, libscf=%d, libcontract=%d\n", useSMF, libscfLoaded, libcontractLoaded);
   DRETURN((libscfLoaded == 1) ? 0 : 1);
}


/**
 * @brief Initialize shared CONTRACT library
 *
 * Stores the required CONTRACT library functions to the appropriate function
 * pointers.
 *
 * @return void
 *
 * @note LOCAL helper function, to be called as pthread_once init function
 *
 * @see #sge_smf_init_libs
 */
static void init_contract_lib() {
   DENTER(TOP_LAYER);

   const char *func_name[] = {
           "ct_tmpl_activate",
           "ct_tmpl_clear",
           "ct_tmpl_set_critical",
           "ct_tmpl_set_informative",
           "ct_ctl_abandon",
           "ct_status_read",
           "ct_status_free",
           "ct_status_get_id",
           "ct_pr_tmpl_set_fatal",
           "ct_pr_tmpl_set_param",
           nullptr};

   const void *func_ptr[] = {
           &shared_contract_func__ct_tmpl_activate,
           &shared_contract_func__ct_tmpl_clear,
           &shared_contract_func__ct_tmpl_set_critical,
           &shared_contract_func__ct_tmpl_set_informative,
           &shared_contract_func__ct_ctl_abandon,
           &shared_contract_func__ct_status_read,
           &shared_contract_func__ct_status_free,
           &shared_contract_func__ct_status_get_id,
           &shared_contract_func__ct_pr_tmpl_set_fatal,
           &shared_contract_func__ct_pr_tmpl_set_param,
           nullptr};

   if (sge_init_lib(contract_lib, "libcontract.so", func_name, func_ptr) == 0) {
      libcontractLoaded = 1;
   } else {
      libcontractLoaded = 0;
   }
   DRETURN_VOID;
}


/**
 * @brief Initialize shared SCF library
 *
 * Stores the required SCF library functions to the appropriate function
 * pointers.
 *
 * @return void
 *
 * @note LOCAL helper function, to be called only in as pthread_once init function
 *
 * @see #sge_smf_init_libs
 */
static void init_smf_libs() {
   DENTER(TOP_LAYER);
   /* Init shared libs ONCE */
   once_libscf_init();
   pthread_once(&libcontractcontrol, init_contract_lib);
   if (libscfLoaded && libcontractLoaded) {
      libsLoaded = 1;
   } else {
      libsLoaded = 0;
   }
   DRETURN_VOID;
}


/**
 * @brief Initialize SCF and CONTRACT shared libraries
 *
 * Try once to initialize SCF and CONTRACT shared libraries
 *
 * @return result 0 - loading was successful 1 - loading failed (ERROR)
 *
 * @note MT-NOTES: sge_smf_init_libs is MT-safe because it modifies once
 *       static variables (libsLoaded) and returns it's value next time
 *
 * @see #sge_smf_init_libs, #sge_smf_temporary_disable_instance
 */
int sge_smf_init_libs() {
   DENTER(TOP_LAYER);
   /* Init shared libs ONCE */
   pthread_once(&libscontrol, init_smf_libs);
   DRETURN((libsLoaded == 1) ? 0 : 1);
}


/**
 * @brief Initialize SCF and CONTRACT shared libraries
 *
 * Checks if service's fmri starts with valid sge service name
 *
 * @param fmri service fmri to be validated
 *
 * @return result 0 - invalid fmri (ERROR) 1 - valid fmri (OK)
 *
 * @note LOCAL helper function
 *
 * @see #init_fmri, #get_fmri
 */
static int is_valid_sge_fmri(char *fmri) {
   DENTER(TOP_LAYER);

   /* Test for execd */
   if (strncmp(EXECD_FMRI, fmri, strlen(EXECD_FMRI)) == 0) {
      DRETURN(1);
   }
   /* Test for qmaster */
   if (strncmp(QMASTER_FMRI, fmri, strlen(QMASTER_FMRI)) == 0) {
      DRETURN(1);
   }
   /* Test for shadowd */
   if (strncmp(SHADOWD_FMRI, fmri, strlen(SHADOWD_FMRI)) == 0) {
      DRETURN(1);
   }
   DRETURN(0);
}

/**
 * @brief Initialize shared SCF library
 *
 * Detects service FMRI if process was started over SMF and stores the name
 * to static variable called FMRI.
 *
 * @return void
 *
 * @note LOCAL helper function, to be called only in as pthread_once init function
 *
 * @see #get_fmri
 */
static void init_fmri() {
   DENTER(TOP_LAYER);
   /* Will be set is started over SMF */
   char *temp = getenv("SMF_FMRI");
   /* We explicitly check the fmri for valid service names */
   if (temp && is_valid_sge_fmri(temp)) {
      fmri_copy = ocs::uti::create<std::string>(temp);
      FMRI = fmri_copy->data();
      DPRINTF("init_fmri() - FMRI set to %s\n", (FMRI == nullptr) ? "nullptr" : FMRI);
   }
   DRETURN_VOID;
}


/**
 * @brief Initialize fmri and return the value
 *
 * Once initializes service fmri and always returns the initialized value.
 *
 * @return result nullptr - no FMRI, smf was/can not be used other - valid service fmri of this process
 *
 * @note LOCAL helper function
 *
 * @see #init_use_smf
 */
static char *get_fmri() {
   DENTER(TOP_LAYER);
   if (pthread_once(&FMRIcontrol, init_fmri) != 0) {
      ERROR(MSG_SMF_PTHREAD_ONCE_FAILED_S, "get_fmri()");
   }
   DPRINTF("get_fmri() -> useSMF=%d, FMRI=%s\n", useSMF, (FMRI == nullptr) ? "nullptr" : FMRI);
   DRETURN(FMRI);
}


/**
 * @brief Initialize useSMF variable
 *
 * Initialize useSMF variable. Set to 1 only if system is SMF capable and
 * process was started over SMF. 0 otherwise.
 *
 * @return void
 *
 * @note LOCAL helper function, to be called only in as pthread_once init function
 *
 * @see #sge_smf_used
 */
static void init_use_smf() {
   DENTER(TOP_LAYER);

   struct stat buff;
   int fd, status;

   if (get_fmri() == nullptr) {
      useSMF = 0;
      DRETURN_VOID;
   }
   /* We check if we use SMF */
   fd = open("/etc/svc/volatile/repository_door", O_RDONLY);
   if (fd == -1) {
      /* File does not exist - no SMF */
      useSMF = 0;
   } else {
      status = fstat(fd, &buff);
      if (status == -1) {
         if (errno == ENOENT) {
             /* File does not exist - no SMF */
             useSMF = 0;
         } else {
             ERROR("Repository stat call failed: %s", ocs_strerror(errno));
             useSMF = 0;
             /* What now disable queues or just disable SMF ? */
         }
     } else {
         /* USING SMF ONLY if having sge FMRI and repository_door is really a door */
         useSMF = S_ISDOOR(buff.st_mode);
     }
     close(fd);
 }
 DRETURN_VOID;
}


/**
 * @brief Once initialize useSMF ad return it's value
 *
 * Once initialize useSMF ad return it's value
 *
 * @return result 0 - smf is not being used 1 - smf is being used
 *
 * @note MT-NOTES: sge_smf_used is MT-safe because it modifies once
 *       static variables (useSMF) and returns it's value next time
 *
 * @see #sge_smf_contract_fork
 */
int sge_smf_used() {
   DENTER(TOP_LAYER);
   if (pthread_once(&useSMFcontrol, init_use_smf) != 0) {
      ERROR(MSG_SMF_PTHREAD_ONCE_FAILED_S, "sge_smf_used()");
   }
   DPRINTF("sge_smf_used() -> useSMF=%d\n", useSMF);
   DRETURN(useSMF);
}


/**
 * @brief Initialize contract template
 *
 * Initialize contract template
 *
 * @return result -1 - contract template creation failed other - fd to the contract template
 *
 * @note LOCAL helper function
 *
 * @see #sge_smf_contract_fork
 */
static int contracts_pre_fork() {
   int fd;
   int err = 0;

   /*
 * EB: IMPORTANT: Logging in this function is not allowed
 *
 * Reason: This function is used in sge_peopen().
 *
 *         In multi threaded environments the child might run into a deadlock situation
 *         if it tries to get a lock which was hold by one of the parent threads
 *         before the fork() call.
 *
 *         Therefore between fork() (in this function) and exec() only aync-signal-safe
 *         functions are allowed.
 *
 *         File based operations (like done in logging) are therefore not alled here.
 */

   fd = open64(CTFS_ROOT "/process/template", O_RDWR);
   if (fd == -1) {
      return -1;
   }
   /*
 * Execd doesn't do anything with the new contract.
 * Deliver no events, don't inherit, and allow it to be orphaned.
 */
   err |= shared_contract_func__ct_tmpl_set_critical(fd, 0);
   err |= shared_contract_func__ct_tmpl_set_informative(fd, 0);
   err |= shared_contract_func__ct_pr_tmpl_set_fatal(fd, CT_PR_EV_HWERR);
   err |= shared_contract_func__ct_pr_tmpl_set_param(fd, CT_PR_PGRPONLY);
   if (err || shared_contract_func__ct_tmpl_activate(fd)) {
      close(fd);
      return -1;
   }
   return fd;
}


/**
 * @brief Close template, abandon new contract in parent
 *
 * To be called after fork(). Close the contract templated created in
 * contract_pre_fork(). In parent process we abandon the new contract.
 *
 * @param ctfd contract template fd
 * @param pid result of fork()
 * @param err_str pointer for error message
 * @param err_length max error message length
 *
 * @return result -1 - fork() failed -2 - contracts_post_fork() failed input pid otherwise
 *
 * @note LOCAL helper function
 *
 * @see #sge_smf_contract_fork
 */
static int contracts_post_fork(int ctfd, int pid, char *err_str, int err_length) {
   char path[PATH_MAX]; /* PATH_MAX defined in limits.h */
   int cfd, n;
   ct_stathdl_t st;
   ctid_t latest;

   /*
 * EB: IMPORTANT: Logging in this function is not allowed
 *
 * Reason: This function is used in sge_peopen().
 *
 *         In multi threaded environments the child might run into a deadlock situation
 *         if it tries to get a lock which was hold by one of the parent threads
 *         before the fork() call.
 *
 *         Therefore between fork() (in this function) and exec() only aync-signal-safe
 *         functions are allowed.
 *
 *         File based operations (like done in logging) are therefore not alled here.
 */

   /* Clear active template, abandon latest contract. */
   if (ctfd == -1) {
      return -1;
   }
   shared_contract_func__ct_tmpl_clear(ctfd);
   close(ctfd);
   if (pid == 0) {
      /* We modify the child env not to contain SMF vars (not part of the service) */
#if 0
   /*
    * are the unset functions necessary for smf? touching the environment is a real
    * problem after the fork because the functions which modify the environment are
    * not asyn-signal safe. This might cause a deadlock in the child.
    */
   unsetenv("SMF_FMRI");
   unsetenv("SMF_METHOD");
   unsetenv("SMF_RESTARTER");
#endif
   return pid;
} else if (pid < 0) {
   return pid;
}

/* Parent has to explicitly abandon the new contract */
if ((cfd = open64(CTFS_ROOT "/process/latest", O_RDONLY)) == -1) {
    snprintf(err_str,err_length, MSG_SMF_CONTRACT_CREATE_FAILED_S,
             ocs_strerror(errno));
   return -2;
}
if ((errno = shared_contract_func__ct_status_read(cfd, CTD_COMMON, &st)) != 0) {
    snprintf(err_str, err_length, MSG_SMF_CONTRACT_CREATE_FAILED_S,
             ocs_strerror(errno));
    close(cfd);
   return -2;
}
latest = shared_contract_func__ct_status_get_id(st);
shared_contract_func__ct_status_free(st);
close(cfd);
n = snprintf(path, PATH_MAX, CTFS_ROOT "/all/%ld/ctl", latest);
if (n >= PATH_MAX) {
   snprintf(err_str, err_length, MSG_SMF_CONTRACT_CONTROL_OPEN_FAILED_S,
            ocs_strerror(ENAMETOOLONG));
   return -2;
}
if ((cfd = open64(path, O_WRONLY)) == -1) {
   snprintf(err_str, err_length, MSG_SMF_CONTRACT_CONTROL_OPEN_FAILED_S,
            ocs_strerror(errno));
   return -2;
}
if (shared_contract_func__ct_ctl_abandon(cfd)) {
   snprintf(err_str, err_length, MSG_SMF_CONTRACT_ABANDON_FAILED_US,
            cfd, ocs_strerror(errno));
   close(cfd);
   return -2;
}
close(cfd);
return pid;
}


/**
 * @brief Fork() with child in new contract
 *
 * Once initialize useSMF ad return it's value
 *
 * @param err_str error message
 * @param err_length max error message length
 *
 * @return result -1 - fork failed -2 - contract_pre_fork failed -3 - contract_post_fork failed -4 - smflibs could not be loaded result of fork() otherwise
 *
 * @note MT-NOTES: sge_smf_contract_fork is not MT-safe
 */
int sge_smf_contract_fork(char *err_str, int err_length) {
   int pid;
   int ctfd;

   /*
 * EB: IMPORTANT: Logging in this function is not allowed
 *
 * Reason: This function is used in sge_peopen().
 *
 *         In multi threaded environments the child might run into a deadlock situation
 *         if it tries to get a lock which was hold by one of the parent threads
 *         before the fork() call.
 *
 *         Therefore between fork() (in this function) and exec() only aync-signal-safe
 *         functions are allowed.
 *
 *         File based operations (like done in logging) are therefore not alled here.
 */

   if (sge_smf_used() == 0) {
      pid = fork();
      return pid;
   } else {
      /* Check if shared libs were loaded */
      if (libsLoaded == 0) {
         snprintf(err_str, err_length, MSG_SMF_LOAD_LIB_FAILED);
         return -4;
      }
      /* Create new contract template */
      ctfd = contracts_pre_fork();
      if (ctfd == -1) {
         /* Could not create new contract template */
         snprintf(err_str, err_length, MSG_SMF_CONTRACT_CREATE_FAILED);
         return -2;
      } else {
         pid = fork();
         /* Dispose of the template and immediatelly abandon the contract */
         pid = contracts_post_fork(ctfd, pid, err_str, err_length);
         if (pid == -2) {
            /* post_fork failed */
            return -3;
         }
      }
   }
   return pid;
}


/**
 * @brief Temporary disable smf instance
 *
 * Temporary disable this service instance in smf
 *
 * @return void
 *
 * @note Can be called only if sge_smf_used() return 1 and sge_smf_used() was
 *       previously called.
 *
 *       MT-NOTES: sge_smf_temporary_disable_instance is MT-safe because it
 *       modifies once static variables (libscfLoaded)
 *       changes user id
 *
 * @see `execd_exit_func()`
 */
void sge_smf_temporary_disable_instance() {
   DENTER(TOP_LAYER);

   uid_t old_euid = 0;
   int change_user = 1;
   if (once_libscf_init() != 0) {
      ERROR(MSG_SMF_LOAD_LIBSCF_FAILED_S, "sge_smf_temporary_disable_instance()");
      DRETURN_VOID;
   }
   /* We need to be root */
   if (!sge_is_start_user_superuser()) {
      change_user = 0;
   } else {
      old_euid = geteuid();
      seteuid(SGE_SUPERUSER_UID);
   }
   int ret = shared_scf_func__smf_disable_instance(FMRI, SMF_TEMPORARY);
   if (change_user == 1) {
      seteuid(old_euid);
   }
   if (ret != 0) {
      ERROR(MSG_SMF_DISABLE_FAILED_SSUU, FMRI, shared_scf_func__scf_strerror(shared_scf_func__scf_error()), geteuid(), getuid());
      DRETURN_VOID;
   }
   DPRINTF("Service %s temporary disabled.\n", FMRI);
   DRETURN_VOID;
}


/**
 * @brief Get instance state
 *
 * Get this instance state from SMF.
 *
 * @return the state, malloc() memory of libscf the caller releases with free(); nullptr when it cannot be read
 *
 * @note MT-NOTES: sge_smf_get_instance_state is MT-safe
 *
 * @see #sge_smf_get_instance_next_state
 */
char *sge_smf_get_instance_state() {
 return shared_scf_func__smf_get_state(FMRI);
}


/**
 * @brief Get the next state of this instance
 *
 * Get the state this instance changes to from SMF.
 *
 * @return the next state, malloc() memory the caller releases with free(); nullptr when it cannot be read
 *
 * @note MT-NOTES: sge_smf_get_instance_next_state is MT-safe
 *
 * @see #sge_smf_get_instance_state
 */
char *sge_smf_get_instance_next_state() {
   DENTER(TOP_LAYER);

   scf_simple_prop_t *prop;
   const char *state_str;
   char *ret;

   if ((prop = shared_scf_func__scf_simple_prop_get(nullptr, FMRI, SCF_PG_RESTARTER, SCF_PROPERTY_NEXT_STATE)) == nullptr) {
      DRETURN(nullptr);
   }

   if ((state_str = shared_scf_func__scf_simple_prop_next_astring(prop)) == nullptr) {
      shared_scf_func__scf_simple_prop_free(prop);
      DRETURN(nullptr);
   }

   if ((ret = strdup(state_str)) == nullptr) {
      ERROR("Out of memory");
      shared_scf_func__scf_simple_prop_free(prop);
      DRETURN(nullptr);
   }

   shared_scf_func__scf_simple_prop_free(prop);
   DRETURN(ret);
}

/**
 * @brief Is this instance online without a pending state change?
 *
 * The check before a temporary disable: an instance that SMF is restarting (`svcadm restart`) has a next
 * state and must not be disabled. The next state is only read when the instance is online.
 *
 * @return true when the state is `online` and the next state is `none`
 */
bool ocs_smf_instance_online_without_next_state() {
   // both states are malloc() memory, from libscf and from sge_smf_get_instance_next_state()
   const ocs::uti::c_ptr<char> state{sge_smf_get_instance_state()};
   if (sge_strnullcmp(state.get(), SCF_STATE_STRING_ONLINE) != 0) {
      return false;
   }
   const ocs::uti::c_ptr<char> next_state{sge_smf_get_instance_next_state()};
   return sge_strnullcmp(next_state.get(), SCF_STATE_STRING_NONE) == 0;
}

#else

/** @brief Placeholder so the translation unit is not empty without SMF
 *
 * Built when SMF support is compiled out. Some toolchains reject an object file
 * with no external symbol at all.
 */
void dummy() {
   /* Just a dummy function */
   void();
}

#endif
