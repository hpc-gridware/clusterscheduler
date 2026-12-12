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
/* Error and trace handling for shepherd 
 * Error/Trace files will go to the actual directory at first time 
 * shepherd_error() and trace() are called 
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <cerrno>
#include <sys/types.h>
#include <fcntl.h>
#include <climits>
#include <csignal>
#include <pthread.h>

#if defined(DARWIN) || defined(FREEBSD) || defined(NETBSD)
#  include <sys/param.h>
#  include <sys/mount.h>
#elif defined(LINUX)
#  include <sys/vfs.h>
#else
#  include <sys/types.h>
#  include <sys/statvfs.h>
#endif

#include "uti/sge_dstring.h"
#include "uti/sge_stdio.h"
#include "uti/sge_unistd.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/config_file.h"
#include "uti/sge_string.h"

#include "basis_types.h"
#include "err_trace.h"
#include "qlogin_starter.h"

static FILE *shepherd_error_fp=nullptr;
static FILE *shepherd_exit_status_fp=nullptr;
static FILE *shepherd_trace_fp = nullptr;

typedef enum st_shepherd_file_def {
   st_trace,
   st_exit_status,
   st_error
} st_shepherd_file_t;

static const char *g_shepherd_file_name[3] = {"trace", "exit_status", "error"};
static char  g_shepherd_file_path[3][SGE_PATH_MAX];

static char g_job_owner[SGE_PATH_MAX] = "";
static bool g_keep_files_open = true; /* default: Open files at start and keep
                                                  them open for writing */
static pthread_mutex_t g_trace_mutex;

extern pid_t coshepherd_pid;
extern int   shepherd_state;  /* holds exit status for shepherd_error() */
extern bool  g_new_interactive_job_support;
bool foreground = true; // make shepherd_trace() write to both trace file and stdout for debugging

/* Forward declaration of static functions */

static void  dup_fd(int *src_fd);
static int   set_cloexec(int fd);
static int   sh_str2file(const char *header_str, const char *str, FILE *fp);
static FILE* shepherd_trace_init_intern(st_shepherd_file_t shepherd_file);
static void  shepherd_trace_chown_intern(const char* job_owner, FILE* fp,
                                         st_shepherd_file_t shepherd_file);
static bool  nfs_mounted(const char *path);
static void  shepherd_panic(const char *s);
static bool  shepherd_seteuid(uid_t uid, const char *op);


/******************************************************************************
* "Public" functions 
*******************************************************************************/
/****** shepherd_trace_init/shepherd_trace_exit *******************************
*  NAME
*     shepherd_trace_init() -- Begin shepherd's tracing.
*     shepherd_trace_exit() -- End shepherd's tracing. 
*
*  SYNOPSIS
*    void shepherd_trace_init( void )
*    void shepherd_trace_exit( void )
*
*  FUNCTION
*     Init: Creates or opens trace file.
*     Exit: Closes trace file. Call it as shepherd's last function.
*
*  INPUTS
*     void - none
*
*  RESULT
*     void - none
*******************************************************************************/
void shepherd_trace_init()
{
	if (!shepherd_trace_fp) {
		shepherd_trace_fp = shepherd_trace_init_intern(st_trace);
	}
}

/**
 * @brief Close the shepherd's trace file and the error and exit status files.
 *
 * Switches to root for that when running as root; a failed switch is reported
 * to the panic file (CS-2434).
 */
void shepherd_trace_exit()
{
    int  old_euid = SGE_SUPERUSER_UID;

   /*
    * Work around for CR 6293411:
    * Some NFS Server have a bug. They test permissions on 
    * a already open file pointer again when trying to write
    * to the file.
    * This bug affects us only in case that root has rw-permissions
    * on the NFS mount, otherwise we can write as any user to
    * the trace file.
    * The work around consists of switching to root and back
    * for writing and closing the file.
    */
    if (getuid() == SGE_SUPERUSER_UID) {
        old_euid = geteuid();
        shepherd_seteuid(SGE_SUPERUSER_UID, "shepherd_trace_exit");
     }

	if (shepherd_trace_fp) {
		FCLOSE(shepherd_trace_fp);
FCLOSE_ERROR:
      shepherd_trace_fp=nullptr;
	}

   /*
    * Switch back to admin user?
    */
    if (old_euid != SGE_SUPERUSER_UID) {
	   shepherd_seteuid(old_euid, "shepherd_trace_exit restore");
	}

	shepherd_error_exit();
}

/****** shepherd_trace_chown **************************************************
*  NAME
*     shepherd_trace_chown() -- Change owner of trace file.
*
*  SYNOPSIS
*    void shepherd_trace_chown(const char* job_owner)
*
*  FUNCTION
*    Changes owner and group of trace file to job_owner.
*
*  INPUTS
*     job_owner: Name of the new owner of the file.
*
*  RESULT
*     void - none
*******************************************************************************/
void shepherd_trace_chown(const char* job_owner)
{
	shepherd_trace_chown_intern(job_owner, shepherd_trace_fp, st_trace);
}

/****** err_trace/shepherd_trace_exit() **************************************
*  NAME
*     shepherd_trace_exit() -- End shepherd's tracing. 
*
*  SYNOPSIS
*     static FILE* shepherd_trace_exit()
*
*  FUNCTION
*     Closes the shepherd's trace file.
*     Call it as shepherd's last function.
*
*  INPUTS
*     void - none
*
*  RESULT
*     void - none
*******************************************************************************/
void shepherd_error_init()
{
	if (shepherd_error_fp == nullptr) {
		shepherd_error_fp = shepherd_trace_init_intern(st_error);
	}
	if (shepherd_exit_status_fp == nullptr) {
		shepherd_exit_status_fp = shepherd_trace_init_intern(st_exit_status);
	}
}

/**
 * @brief Close the shepherd's error and exit status files.
 *
 * Switches to root for that when running as root; a failed switch is reported
 * to the panic file (CS-2434).
 */
void shepherd_error_exit()
{
    int  old_euid = SGE_SUPERUSER_UID;

   /*
    * Work around for CR 6293411:
    * See shepherd_trace_exit() for details.
    */
   if (getuid() == SGE_SUPERUSER_UID) {
      old_euid = geteuid();
      shepherd_seteuid(SGE_SUPERUSER_UID, "shepherd_error_exit");
   }

   /*
    * Close file handles
    */
	if (shepherd_error_fp) {
		FCLOSE_IGNORE_ERROR(shepherd_error_fp);
      shepherd_error_fp = nullptr;
	}
	if (shepherd_exit_status_fp) {
		FCLOSE_IGNORE_ERROR(shepherd_exit_status_fp);
      shepherd_exit_status_fp = nullptr;
	}

   /*
    * Switch back to admin user?
    */
   if (old_euid != SGE_SUPERUSER_UID) {
      shepherd_seteuid(old_euid, "shepherd_error_exit restore");
   }
}

/****** shepherd_error_chown **************************************************
*  NAME
*     shepherd_error_chown() -- Change owner of error and exit_status files. 
*
*  SYNOPSIS
*    void shepherd_error_chown(const char* job_owner)
*
*  FUNCTION
*    Changes owner and group of error and exit_status file to job_owner.
*
*  INPUTS
*     job_owner: Name of the new owner of the file.
*
*  RESULT
*     void - none
*******************************************************************************/
void shepherd_error_chown(const char* job_owner)
{
	shepherd_trace_chown_intern(job_owner, shepherd_error_fp, st_error);
	shepherd_trace_chown_intern(job_owner, shepherd_exit_status_fp, st_exit_status);
}

/****** shepherd_trace ********************************************************
*  NAME
*     shepherd_trace() -- Write line to trace file.
*
*  SYNOPSIS
*     int shepherd_trace(const char *format, ...) 
*
*  FUNCTION
*     Writes a line to the trace file, preceding it with a date, time, uid
*     and pid stamp.
*
*  INPUTS
*     format: The format string of the line to be written to the error file.
*     ...: The parameters to the format string. See printf(3c).
*
*  RESULT
*     int - 0 if successful, 1 if an error occurred.
*******************************************************************************/
int shepherd_trace(const char *format, ...) 
{
   dstring     ds;
   dstring     message = DSTRING_INIT;
   char        buffer[128];
   char        header_str[256];
   int         ret=1;
   int         old_cancelstate;
   struct stat statbuf;

   /* Protect the trace file pointer with a mutex */
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_cancelstate);
   pthread_mutex_lock(&g_trace_mutex);

   /* File was closed (e.g. by an exec()) but fp was not set to nullptr */
   if (shepherd_trace_fp 
       && fstat(fileno(shepherd_trace_fp), &statbuf) == -1	 
       && errno == EBADF) {
      shepherd_trace_fp = nullptr;
   }

   if (shepherd_trace_fp == nullptr) {
      shepherd_trace_fp = shepherd_trace_init_intern(st_trace);
   }

   if (shepherd_trace_fp != nullptr) {
      sge_dstring_init(&ds, buffer, sizeof(buffer));

      snprintf(header_str, sizeof(header_str), "%s [" uid_t_fmt ":" pid_t_fmt "]: ", sge_ctime64(0, &ds), geteuid(), getpid());
     
      if (format != nullptr) {
         va_list     ap;

         va_start(ap, format);
         sge_dstring_vsprintf(&message, format, ap);
         va_end(ap);

      	ret = sh_str2file(header_str, sge_dstring_get_string(&message), shepherd_trace_fp);

         if (foreground) {
            printf("%s%s\n", header_str, sge_dstring_get_string(&message));
            fflush(stdout);
         }
         sge_dstring_free(&message);
      }
      /* There are cases where we have to open and close the files 
       * for every write.
       */
      if (!g_keep_files_open) {
         shepherd_trace_exit();
      }
      ret=0;	
   }

   pthread_mutex_unlock(&g_trace_mutex);
   pthread_setcancelstate(old_cancelstate, nullptr);
   return ret;
}

/** @brief Write a line to the error file, and optionally end the shepherd
 *
 * The message goes to the trace file as well, so the trace stays a complete account. The line is preceded with
 * a date, time, uid and pid stamp, also on stderr in the foreground, where the stamp is set even when the error
 * file cannot be opened. The exit status written is #shepherd_state.
 *
 * @param do_exit If true, this function calls exit(2).
 * @param format The format string of the line to be written to the error file.
 * @param ... The parameters to the format string. See printf(3c).
 * @return nothing; does not return when do_exit is set
 */
void shepherd_error(int do_exit, const char *format, ...)
{
   dstring     ds;
   dstring     message = DSTRING_INIT;
   char        buffer[128];
   char        header_str[256];
	struct stat statbuf;

   if (format != nullptr) {
      va_list     ap;

      va_start(ap, format);
      sge_dstring_vsprintf(&message, format, ap);
      va_end(ap);
   }

   // the message is text, never a format: a '%' in it, e.g. from a path or a value of the job, is written as it
   // is (CS-3487); without a message there is nothing to trace
   if (const char *message_str = sge_dstring_get_string(&message); message_str != nullptr) {
      shepherd_trace("%s", message_str);
   }

	/* File was closed (e.g. by an exec()) but fp was not set to nullptr */
	if (shepherd_error_fp 
	    && fstat(fileno(shepherd_error_fp), &statbuf) == -1
		 && errno==EBADF) {
		shepherd_error_fp = nullptr;
	}
	if (shepherd_error_fp == nullptr) {
		shepherd_error_fp = shepherd_trace_init_intern(st_error);
	}
   // the header also prefixes the message on stderr, so it is set even when the error file cannot be opened
   sge_dstring_init(&ds, buffer, sizeof(buffer));
   snprintf(header_str, sizeof(header_str), "%s [" uid_t_fmt ":" pid_t_fmt "]: ", sge_ctime64(0, &ds), geteuid(),
            getpid());
	if (shepherd_error_fp != nullptr) {
      sh_str2file(header_str, sge_dstring_get_string(&message), shepherd_error_fp);
   }

   if (foreground) {
      fprintf(stderr, "%s%s\n", header_str, sge_dstring_get_string(&message));
   }

	/* File was closed (e.g. by an exec()) but fp was not set to nullptr */
	if (shepherd_exit_status_fp 
	    && fstat(fileno(shepherd_exit_status_fp), &statbuf) == -1
	    && errno==EBADF ) {
		shepherd_exit_status_fp = nullptr;
	}
	if (shepherd_exit_status_fp == nullptr) {
		shepherd_exit_status_fp = shepherd_trace_init_intern(st_exit_status);
	}
	if (shepherd_exit_status_fp != nullptr) {
      snprintf(header_str, sizeof(header_str), "%d", shepherd_state);
      sh_str2file(header_str, nullptr, shepherd_exit_status_fp);
	}
	
   if (coshepherd_pid > 0) {
      sge_switch2start_user();
      kill(coshepherd_pid, SIGTERM);
      sge_switch2admin_user();
   }   
     
   if (!g_new_interactive_job_support && 
      search_conf_val("qrsh_control_port") != nullptr) {
      char local_buffer[1024];
      snprintf(local_buffer, sizeof(local_buffer), "1:%s", sge_dstring_get_string(&message));
      write_to_qrsh(local_buffer);
   }
   sge_dstring_free(&message);

   if (do_exit) {
		/* close all trace files before exit */
	   shepherd_trace_exit();
      exit(shepherd_state);
	}
   /* There are cases where we have to open and close the files 
    * for every write.
    */
   if (!g_keep_files_open) {
      shepherd_error_exit();
   }
}

/**
 * @brief Write a failed password entry lookup of a user to the error file and exit.
 *
 * The message says whether the user does not exist or the lookup itself failed, e.g.
 * because NIS or LDAP was not reachable.
 *
 * @param user         user name that was looked up
 * @param lookup_error 0 if the user does not exist, else the error code of the lookup
 *                     as returned by sge_getpwnam_r()
 */
void shepherd_error_user_lookup(const char *user, int lookup_error) {
   const char *name = user != nullptr ? user : "<nullptr>";
   if (lookup_error != 0) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      shepherd_error(1, "can't get password entry for user \"%s\": %s", name,
                     sge_strerror(lookup_error, &dstr_error));
   } else {
      shepherd_error(1, "user \"%s\" does not exist", name);
   }
}

/** @brief Write a plain string to the error file, without format processing, and end the shepherd
 *
 * For text that may itself contain `%`, e.g. the error texts of the configuration file functions: the text is
 * an argument of shepherd_error(), never its format (CS-3487).
 *
 * @param text the message; nullptr writes an empty message
 */
void shepherd_error_ptr(const char *text)
{
   shepherd_error(1, "%s", text != nullptr ? text : "");
}

/**
 * @brief Write the exit status to the exit_status file.
 *
 * Switches to root while writing when running as root; a failed switch is
 * reported to the panic file (CS-2434).
 *
 * @param exit_status the exit status of the shepherd
 */
void shepherd_write_exit_status(const char *exit_status)
{
	struct stat statbuf;
#if 1
	int old_euid = SGE_SUPERUSER_UID;
#endif

	if (exit_status != nullptr) {

#if 1 /* on filesystems where root is mapped to nobody this will not work */
		/* set euid=0. Local files: root can write to every file.
		 * NFS files: everyone is allowed to write to exit_status file.
		 */
      if (getuid() == SGE_SUPERUSER_UID) {
         old_euid = geteuid();
         shepherd_seteuid(SGE_SUPERUSER_UID, "shepherd_write_exit_status");
      }
#endif
		/* File was closed (e.g. by an exec()) but fp was not set to nullptr */
		if (shepherd_exit_status_fp 
	    	 && fstat(fileno(shepherd_exit_status_fp), &statbuf) == -1
	    	 && errno == EBADF) {
			shepherd_exit_status_fp = nullptr;
		}
		if (!shepherd_exit_status_fp) {
			shepherd_exit_status_fp = shepherd_trace_init_intern(st_exit_status);
		}
		if (shepherd_exit_status_fp) {
   		sh_str2file(exit_status, nullptr, shepherd_exit_status_fp);
		} else {
         shepherd_trace("could not write exit_status file\n");
      }
#if 1
		if (old_euid != SGE_SUPERUSER_UID) {
			shepherd_seteuid(old_euid, "shepherd_write_exit_status restore");
		}
#endif
      /* There are cases where we have to open and close the files
       * for every write.
       */
      if (!g_keep_files_open) {
         shepherd_error_exit();
      }
	}
}

/**
 * @brief Collect the file descriptors of the trace, error and exit_status files
 *
 * Fills the caller's array with the file descriptors of those of the trace, error and
 * exit_status files which are currently open. This is the keep_open list which
 * sge_close_all_fds() needs in order to close every other file descriptor of the process,
 * e.g. before the job is started.
 *
 * @param fds - int array with room for at least 3 entries
 * @return number of file descriptors written to fds
 *
 * @see uti/sge_os/sge_close_all_fds()
 */
int get_shepherd_trace_fds(int *fds) {
   int nr_of_fds = 0;

   if (shepherd_trace_fp != nullptr) {
      fds[nr_of_fds++] = fileno(shepherd_trace_fp);
   }
   if (shepherd_error_fp != nullptr) {
      fds[nr_of_fds++] = fileno(shepherd_error_fp);
   }
   if (shepherd_exit_status_fp != nullptr) {
      fds[nr_of_fds++] = fileno(shepherd_exit_status_fp);
   }

   return nr_of_fds;
}

int get_shepherd_trace_fp() {
	return fileno(shepherd_trace_fp);
}

/****** count_exit_status *****************************************************
*  NAME
*     count_exit_status() -- Return the number of lines in the exit status file
*
*  SYNOPSIS
*     int count_exit_status()
*
*  FUNCTION
*     Returns the number of lines in the exit_status file.
*     Each pe_start, prolog, job, epilog and pe_stop write a line to the
*     exit_status file.
*     This function is used to detect where the shepherd fails.
*
*  INPUTS
*     void - none
*
*  RESULT
*     int - Number of lines in the exit_status file.
*******************************************************************************/
int count_exit_status()
{
   int n = 0;
   SGE_STRUCT_STAT sbuf;
   char buf[1024];

   if (!SGE_STAT("exit_status", &sbuf) && sbuf.st_size) {
      FILE *fp;
      int dummy;

      if ((fp = fopen("exit_status", "r"))) {
         while (fgets(buf, sizeof(buf), fp)) {
            if (sscanf(buf, "%d\n", &dummy) == 1) {
               n++;
            }
         }
         FCLOSE(fp);
      } 
   }
FCLOSE_ERROR:
   return n;
}


/**********************************/
/* Static functions */

static void dup_fd(int *src_fd)
{
	int dup_fd[3];

	dup_fd[0] = dup(*src_fd);
	dup_fd[1] = dup(*src_fd);
	dup_fd[2] = dup(*src_fd);

	close(*src_fd);
	close(dup_fd[0]);
	close(dup_fd[1]);

	*src_fd = dup_fd[2];
}
	
static int set_cloexec(int fd)
{
	int oldflags;

	oldflags = fcntl(fd, F_GETFD, 0);
	if(oldflags < 0) {
		return 0;
	} 

	oldflags |= FD_CLOEXEC;
   fcntl(fd, F_SETFD, oldflags);

	return 1;
}

/**
 * @brief Write a line, optionally with a header, to one of the shepherd's files.
 *
 * Switches to root while writing when running as root; a failed switch is
 * reported to the panic file (CS-2434).
 *
 * @param header_str optional header, may be nullptr
 * @param str        the text to write, may be nullptr
 * @param fp         the open file
 * @return 0 on success, 1 on error
 */
static int sh_str2file(const char *header_str, const char *str, FILE* fp) 
{
	int     ret = 1;
   int     ret_fp = -1;
   int     ret_fl = EOF;
   dstring ds;
   char    buffer[128];
   uid_t   old_euid = SGE_SUPERUSER_UID;

	if (fp) {
      /*
       * Work around for CR 6293411:
       * See shepherd_trace_exit() for details.
       */
      if (getuid() == SGE_SUPERUSER_UID) {
         old_euid = geteuid();
         shepherd_seteuid(SGE_SUPERUSER_UID, "sh_str2file");
      }

   	if (!str && !header_str) {
      	ret_fp = fprintf(fp, "function sh_str2file() called with "
                              "nullptr arguments\n");
      } else if (!header_str && str) {
      	ret_fp = fprintf(fp, "%s\n", str);
   	} else if (header_str && !str) {
      	ret_fp = fprintf(fp, "%s\n", header_str);
   	} else {
      	ret_fp = fprintf(fp, "%s%s\n", header_str, str);
      }

      if (ret_fp >= 0) {
		   ret_fl = fflush(fp);
         if (ret_fl == 0) {
		      ret = 0;
         }
      }
      /*
       * Switch back to admin user?
       */
      if (old_euid != SGE_SUPERUSER_UID) {
         shepherd_seteuid(old_euid, "sh_str2file restore");
         old_euid = SGE_SUPERUSER_UID;
      }

      /*
       * PANIC! Can't write to trace/error/exit_status file!
       */
      if (ret_fp < 0) {
         sge_dstring_init(&ds, buffer, sizeof(buffer));
         sge_dstring_sprintf(&ds, "fprintf(%p,%s,%s) failed: %s",
                             static_cast<void *>(fp), header_str?header_str:"<null>", 
                             str?str:"<null>", strerror(errno));
         shepherd_panic(buffer);
      }
      if(ret_fl != 0) {
         sge_dstring_init(&ds, buffer, sizeof(buffer));
         sge_dstring_sprintf(&ds, "fflush(%p) failed: %s",
                             static_cast<void *>(fp), strerror(errno));
         shepherd_panic(buffer);
      }
	}
   return ret;
}

/**
 * @brief Open one of the shepherd's files (trace, error, exit status).
 *
 * Opens the file and sets the FD_CLOEXEC flag so it is closed automatically
 * by an exec(). Must be called with euid = admin user to work properly. When
 * the switch back from root fails, the file is closed again and nullptr is
 * returned (CS-2434).
 *
 * @param shepherd_file which of the shepherd files to open
 * @return the file pointer, or nullptr on error
 */
static FILE* shepherd_trace_init_intern(st_shepherd_file_t shepherd_file)
{
   static char     path[SGE_PATH_MAX];
   static bool     called = false;
   SGE_STRUCT_STAT statbuf;
   dstring         ds;
   char            buffer[SGE_PATH_MAX+128];
   char            tmppath[SGE_PATH_MAX];
   dstring         dstr_tmppath;
   int             fd       = -1;
   FILE            *fp      = nullptr;
   int             do_chown = 0;

   sge_dstring_init(&dstr_tmppath, tmppath, sizeof(tmppath));

  	/* 
  	 *  after changing into the jobs cwd we need an 
  	 *  absolute path to the error/trace file 
  	 */
	if (!called) {
      if (getcwd(path, sizeof(path)) == nullptr) {
         sge_dstring_init(&ds, buffer, sizeof(buffer));
         sge_dstring_sprintf(&ds, "getcwd() failed: %s", strerror(errno));
         shepherd_panic(buffer);
	   }
		called=true;
	}

  	sge_dstring_sprintf(&dstr_tmppath, "%s/%s", path, g_shepherd_file_name[shepherd_file]);
   sge_strlcpy(g_shepherd_file_path[shepherd_file], tmppath, SGE_PATH_MAX);

	/* If the file does not exist, create it. Otherwise just open it. */
	if (SGE_STAT(tmppath, &statbuf)) {
	  fd = SGE_OPEN3(tmppath, O_RDWR | O_CREAT | O_APPEND, 0644);
      if (fd<0) {
         sge_dstring_init(&ds, buffer, sizeof(buffer));
         sge_dstring_sprintf(&ds, "creat(%s) failed: %s", tmppath, strerror(errno));
         shepherd_panic(buffer);
      }

      if (getuid() == SGE_SUPERUSER_UID) {
         /* We must give the file to the job owner later */
			do_chown = 1;
		} else {
         /* We are not root, so we have to own all files anyway. */
         do_chown = 0;
		}
	} else {
      /* The file already exists. We get here when
       * a) a exec() failed or
       * b) after the execution of prolog/job, when the job/epilog
       * tries to init the error/exit status files.
       *
       * In a root system we can just open the file, because we are either
       * root or the job user who owns the file.
       * In a admin user system we must set our euid to root to open it, then
       * it is the same as the root system.
       * In a test user system we are the owner of the file and can open it.
       *
       * When we are root (masked or not), we gave this file to the
       * prolog user/job user right after its creation. But we can have
       * 3 different users for prolog, job and epilog, so we must give
       * the file here to the next user.
       * This must be done via shepherd_trace_chown() in the shepherd
       * before we switch to this user there.
       * It can't be done here because we don't know if we are in 
       * case a) (exec failed) or case b) (after execution of prolog/job).
       */
      int  old_euid = SGE_SUPERUSER_UID;

      /*
       * Work around for CR 6293411:
       * See shepherd_trace_exit() for details.
       */
      if (getuid() == SGE_SUPERUSER_UID) {
         old_euid = geteuid();
         shepherd_seteuid(SGE_SUPERUSER_UID, "shepherd_trace_init_intern");
      }

      fd = SGE_OPEN2(tmppath, O_RDWR | O_APPEND);
      if (fd<0) {
         sge_dstring_init(&ds, buffer, sizeof(buffer));
         sge_dstring_sprintf(&ds, "open(%s) failed: %s",
                             tmppath, strerror(errno));
         shepherd_panic(buffer);
      }
      do_chown = 0;

      /*
       * Switch back to admin user?
       */
      if (old_euid != SGE_SUPERUSER_UID) {
         if (!shepherd_seteuid(old_euid, "shepherd_trace_init_intern restore") && fd >= 0) {
            close(fd);
            fd = -1;
         }
      }
	}

	/* Something went wrong. */
	if (fd<0) {
		return nullptr;
	}

	/* To avoid blocking stdin, stdout or stderr, dup the fd until it is >= 3 */
	if (fd<3) {
		dup_fd(&fd);
	}

	/* Set FD_CLOEXEC flag to automatically close the file in an exec() */
	if (!set_cloexec(fd)) {
      shepherd_panic("set_cloexec() failed");
		return nullptr;
	}

   /*
	 * Now open a FILE* from the file descriptor, so we can use fprintf().
    */
	fp = fdopen(fd, "a");
   if (!fp) {
      sge_dstring_init(&ds, buffer, sizeof(buffer));
      sge_dstring_sprintf(&ds, "can't open %s file \"%s\": %s\n",
				              g_shepherd_file_name[shepherd_file], tmppath, 
                          strerror(errno));
      shepherd_panic(buffer);
      return nullptr;
   }
	if (do_chown && strlen(g_job_owner) > 0) {
		shepherd_trace_chown_intern(g_job_owner, fp, shepherd_file);
	}
	return fp;
}

static void shepherd_panic(const char *s)
{
   FILE *panic_fp;
   char panic_file[255];

   snprintf(panic_file, sizeof(panic_file), "/tmp/shepherd." pid_t_fmt, getpid());
   panic_fp = fopen(panic_file, "a");
   if (panic_fp) {
      dstring ds;
      char buffer[128];

      sge_dstring_init(&ds, buffer, sizeof(buffer));
      fprintf(panic_fp, "%s [" uid_t_fmt ":" uid_t_fmt " " pid_t_fmt "]: PANIC: %s\n",
           sge_ctime64(0, &ds), getuid(), geteuid(), getpid(), s);
      FCLOSE(panic_fp);
   }
FCLOSE_ERROR:
   return;
}

/**
 * @brief Switch the effective user id and report a failure to the shepherd panic file
 *
 * A failed switch used to be ignored, leaving the shepherd at the wrong privilege level without any trace
 * (CS-2434). The switch is made with ocs_seteuid(), which in the shepherd changes the effective user id of the
 * calling thread only: the trace, error and exit_status files are written by every thread of the shepherd, and a
 * process-wide switch around a write would change the identity of another thread that is just signalling the job
 * or talking to systemd as root (CS-3410).
 *
 * @param uid the effective user id to switch to
 * @param op  short description of the caller, written into the panic message
 * @return true on success, false if the switch failed
 */
static bool shepherd_seteuid(const uid_t uid, const char *op)
{
   if (ocs_seteuid(uid) != 0) {
      char buffer[256];

      snprintf(buffer, sizeof(buffer), "seteuid(" uid_t_fmt ") failed (%s): %s",
               uid, op, strerror(errno));
      shepherd_panic(buffer);
      return false;
   }
   return true;
}

/**
 * @brief Hand a shepherd file over to the job user.
 *
 * As root the file is chowned to the job user; when that fails (root is a
 * normal user on an NFS mount) or the job user is unknown, it is made
 * writable for everyone instead. When the switch to root fails, nothing is
 * changed (CS-2434).
 *
 * @note In an admin user system, this function must be called as admin user!
 *
 * @param job_owner     name of the job user
 * @param fp            the open shepherd file
 * @param shepherd_file which shepherd file this is
 */
static void shepherd_trace_chown_intern(const char* job_owner, FILE* fp,
                                        st_shepherd_file_t shepherd_file)
{
	int   fd;
	uid_t jobuser_id;
   gid_t jobuser_gid;
   char  buffer[1024];
	int   old_euid = SGE_SUPERUSER_UID;

	if (fp && strlen(job_owner) > 0) {
		fd = fileno(fp);
      
      /* If uid != 0, the system is installed as a test user system.
       * We don't have to change any file ownerships there. */
		if(getuid() == SGE_SUPERUSER_UID) {
			/* root */
			/* Callers include shepherd_trace_init_intern (line 844) which
			 * passes g_job_owner itself; strcpy(g_job_owner, g_job_owner)
			 * is UB per POSIX (overlapping ranges) and ASan trips on it.
			 * sge_strlcpy is a byte-by-byte forward copy that handles the
			 * dst == src case cleanly and also bounds-checks. */
			sge_strlcpy(g_job_owner, job_owner, SGE_PATH_MAX);
			if(sge_user2uid(job_owner, &jobuser_id, &jobuser_gid, 1) == 0) {
				/* Now try to give the file to the job user. root (and later
             * the admin user) will still be able to write to it through
             * the open file descriptor.
             * We must do this as root, because only root has the permissons
             * to change the ownership of a file. 
 	 	 	 	 */
				old_euid = geteuid();
            if (!shepherd_seteuid(SGE_SUPERUSER_UID, "shepherd_trace_chown_intern")) {
               /* Without root neither the chown nor the 0666 fallback below
                * must run: the fallback would make the file world-writable
                * because of a failed privilege switch (CS-2434). The failure
                * was written to the panic file. */
               return;
            }

            /* Have to use chown() here, because fchown() has some bugs
             * on True64 and Irix.
             */
            if (chown(g_shepherd_file_path[shepherd_file],
                      jobuser_id, jobuser_gid) != 0) {
               /* chown failed. This means that user root is a normal user
                * for the file system (due to NFS rights). So we have no
                * other chance than open the file for writing for everyone.
                * We must do this as file owner = admin user.
                */
               shepherd_seteuid(old_euid, "shepherd_trace_chown_intern restore (chown failed)");
               if (fchmod(fd, 0666) == -1) {
                  snprintf(buffer, sizeof(buffer), "can't fchmod(fd, 0666): %s\n", strerror(errno));
                  shepherd_panic(buffer);
                  return;
               }
            } else {
               /* chown worked. But when we can chown but are on a NFS
                * mounted drive (which means root has all privileges on this
                * mounted drive), we cannot append from two places
                * (shepherd and son/job) to the shepherd files. So we
                * have to open and close the files for every write, which
                * is possible because we are root with all privileges
                * and we give the ownership to the
                * prolog/pe_start/job/pe_stop/epilog user.
                */
               if (g_keep_files_open && nfs_mounted(".")) {
                  g_keep_files_open = false;
               }
            }
				shepherd_seteuid(old_euid, "shepherd_trace_chown_intern restore");
         } else {
            /* Can't get jobuser_id -> grant access for everyone */
            if (fchmod(fd, 0666)==-1) {
               snprintf(buffer, sizeof(buffer), "could not fchmod(): %s", strerror(errno));
               shepherd_panic(buffer);
            }
         }
		}
	} 
}

static bool nfs_mounted(const char *path)
{
   bool ret=true;

#if defined(LINUX) || defined(DARWIN) || defined(FREEBSD) || (defined(NETBSD) && !defined(ST_RDONLY))
   struct statfs buf;
   statfs(path, &buf);
#else
   struct statvfs buf;
   statvfs(path, &buf);
#endif
  
#if defined (DARWIN) || defined(FREEBSD) || defined(NETBSD)
   ret = (strcmp("nfs", buf.f_fstypename) == 0) ? true : false;
#elif defined(LINUX)
   ret = (buf.f_type == 0x6969);
#else
   ret = (strncmp("nfs", buf.f_basetype, 3) == 0) ? true : false;
#endif
   return ret;
}

