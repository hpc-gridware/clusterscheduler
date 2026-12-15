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
 * @brief The shepherd's three report files: trace, error and exit_status
 *
 * @see err_trace.h for why the shepherd reports through files at all.
 */
/* Error and trace handling for shepherd 
 * Error/Trace files will go to the actual directory at first time 
 * shepherd_error() and trace() are called 
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <cinttypes>
#include <cstdarg>
#include <string>

#include <pthread.h>
#include <unistd.h>
#include <sys/types.h>
#include <fcntl.h>

#if defined(DARWIN) || defined(FREEBSD) || defined(NETBSD)
#  include <sys/param.h>
#  include <sys/mount.h>
#elif defined(LINUX)
#  include <sys/vfs.h>
#else
#  include <sys/types.h>
#  include <sys/statvfs.h>
#endif

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_io.h"
#include "uti/sge_stdio.h"
#include "uti/sge_unistd.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/config_file.h"
#include "uti/sge_string.h"
#include "uti/ocs_strerror.h"

#include "basis_types.h"
#include "err_trace.h"
#include "qlogin_starter.h"

static FILE *shepherd_error_fp=nullptr;
static FILE *shepherd_exit_status_fp=nullptr;
static FILE *shepherd_trace_fp = nullptr;

/** @brief Which of the shepherd's three files an operation is about
 *
 * Used as an index into `g_shepherd_file_name` and `g_shepherd_file_path`, so
 * the order has to match those tables.
 */
typedef enum st_shepherd_file_def {
   st_trace,         ///< `trace` - what the shepherd did, step by step
   st_exit_status,   ///< `exit_status` - one line per phase that ran
   st_error          ///< `error` - why the job could not be started
} st_shepherd_file_t;

static const char *g_shepherd_file_name[3] = {"trace", "exit_status", "error"};
static char  g_shepherd_file_path[3][SGE_PATH_MAX];

static char g_job_owner[SGE_PATH_MAX] = "";
static bool g_keep_files_open = true; /* default: Open files at start and keep
                                                  them open for writing */
static pthread_mutex_t g_trace_mutex = PTHREAD_MUTEX_INITIALIZER;

extern int   shepherd_state;  ///< holds exit status for shepherd_error()
extern bool  g_new_interactive_job_support;   ///< Whether the built-in interactive job support is in use
bool foreground = true; ///< make shepherd_trace() write to both trace file and stdout for debugging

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
/** @brief Begin the shepherd's tracing: create or open the trace file
 *
 * Idempotent - the file is opened once and then kept open.
 *
 * @see shepherd_trace_exit(), which must be the shepherd's last call.
 */
void shepherd_trace_init() {
   if (!shepherd_trace_fp) {
		shepherd_trace_fp = shepherd_trace_init_intern(st_trace);
	}
}

/** @brief End the shepherd's tracing and close the trace file
 *
 * Must be the shepherd's last call.
 */
void shepherd_trace_exit() {
   int old_euid = SGE_SUPERUSER_UID;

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

/** @brief Change owner of trace file
 *
 * Called once the shepherd has dropped to the job owner, so that the user can
 * read their own trace file afterwards.
 *
 * @param job_owner Name of the new owner of the file.
 */
void shepherd_trace_chown(const char *job_owner) {
   shepherd_trace_chown_intern(job_owner, shepherd_trace_fp, st_trace);
}

/** @brief Create or open the error and exit_status files
 *
 * Idempotent, like shepherd_trace_init().
 *
 * @note The banner this block replaces described `shepherd_trace_exit()`,
 *       which is a different function further up. The description was wrong,
 *       not the placement.
 */
void shepherd_error_init() {
   if (shepherd_error_fp == nullptr) {
		shepherd_error_fp = shepherd_trace_init_intern(st_error);
	}
	if (shepherd_exit_status_fp == nullptr) {
		shepherd_exit_status_fp = shepherd_trace_init_intern(st_exit_status);
	}
}

/** @brief Close the error and exit_status files */
void shepherd_error_exit() {
   int old_euid = SGE_SUPERUSER_UID;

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

/** @brief Change owner of error and exit_status files
 * @param job_owner Name of the new owner of the file.
 */
void shepherd_error_chown(const char *job_owner) {
   shepherd_trace_chown_intern(job_owner, shepherd_error_fp, st_error);
	shepherd_trace_chown_intern(job_owner, shepherd_exit_status_fp, st_exit_status);
}

/** @brief Write a line to the trace file
 *
 * The line is stamped with date, time, uid and pid. With #foreground set it
 * also goes to stdout.
 *
 * @param format The format string of the line to be written to the error file.
 * @param ... The parameters to the format string. See printf(3c).
 * @return 0 if successful, 1 if an error occurred.
 */
int shepherd_trace(const char *format, ...) {
   char        time_buf[128];
   char        header_str[256];
   int         ret=1;
   int         old_cancelstate;
   struct stat statbuf;

   /* Protect the trace file pointer with a mutex */
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_cancelstate);
   ocs::uti::ScopedMutex guard("trace_mutex", &g_trace_mutex);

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
      // the time stamp goes into a fixed buffer: the shepherd traces after fork() and on its way to a panic
      ocs_ctime64_to(time_buf, sizeof(time_buf), 0);
      snprintf(header_str, sizeof(header_str), "%s [" uid_t_fmt ":" pid_t_fmt "]: ", time_buf, geteuid(), getpid());
     
      if (format != nullptr) {
         va_list     ap;
         std::string message;

         va_start(ap, format);
         ocs::uti::vsprintf_append(message, format, ap);
         va_end(ap);

      	ret = sh_str2file(header_str, message.c_str(), shepherd_trace_fp);

         if (foreground) {
            printf("%s%s\n", header_str, message.c_str());
            fflush(stdout);
         }
      }
      /* There are cases where we have to open and close the files 
       * for every write.
       */
      if (!g_keep_files_open) {
         shepherd_trace_exit();
      }
      ret=0;	
   }

   guard.unlock();
   pthread_setcancelstate(old_cancelstate, nullptr);
   return ret;
}

/** @brief Write a line to the error file, and optionally end the shepherd
 *
 * The message goes to the trace file as well, so the trace stays a complete
 * account. The exit status written is #shepherd_state.
 *
 * @param do_exit If true, this function calls exit(2).
 * @param format The format string of the line to be written to the error file.
 * @param ... The parameters to the format string. See printf(3c).
 * @return nothing; does not return when do_exit is set
 */
void shepherd_error(int do_exit, const char *format, ...) {
   std::string message;
   char        time_buf[128];
   char        header_str[256];
	struct stat statbuf;

   if (format != nullptr) {
      va_list     ap;

      va_start(ap, format);
      ocs::uti::vsprintf_append(message, format, ap);
      va_end(ap);
   }
   // without a format there is no message, the consumers below get nullptr as before
   const char *message_str = format != nullptr ? message.c_str() : nullptr;

   // the message is text, never a format: a '%' in it, e.g. from a path or a value of the job, is written as it
   // is (CS-3487); without a message there is nothing to trace
   if (message_str != nullptr) {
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
   ocs_ctime64_to(time_buf, sizeof(time_buf), 0);
   snprintf(header_str, sizeof(header_str), "%s [" uid_t_fmt ":" pid_t_fmt "]: ", time_buf, geteuid(), getpid());
	if (shepherd_error_fp != nullptr) {
      sh_str2file(header_str, message_str, shepherd_error_fp);
   }

   if (foreground) {
      fprintf(stderr, "%s%s\n", header_str, message_str);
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
	
   if (!g_new_interactive_job_support && 
      search_conf_val("qrsh_control_port") != nullptr) {
      char local_buffer[1024];
      snprintf(local_buffer, sizeof(local_buffer), "1:%s", message_str);
      write_to_qrsh(local_buffer);
   }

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
      shepherd_error(1, "can't get password entry for user \"%s\": %s", name,
                     ocs_strerror(lookup_error));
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
void shepherd_error_ptr(const char *text) {
   shepherd_error(1, "%s", text != nullptr ? text : "");
}

/** @brief Append one exit status to the exit_status file
 *
 * One line per phase that ran, which is what count_exit_status() later counts.
 *
 * @param exit_status The exit status of the shepherd.
 */
void shepherd_write_exit_status(const char *exit_status) {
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

/** @brief Collect the descriptors of the shepherd's three report files
 *
 * Fills the caller's array with the descriptors of those of the trace, error and
 * exit_status files which are currently open. This is the keep_open list which
 * sge_close_all_fds() needs in order to close every other descriptor of the process,
 * e.g. before the job is started.
 *
 * @param fds int array with room for at least 3 entries
 * @return number of file descriptors written to fds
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

/** @brief The descriptor of the open trace file
 * @return the descriptor, or -1 when the trace file is not open
 */
int get_shepherd_trace_fp() {
	return fileno(shepherd_trace_fp);
}

/** @brief How many phases of the job have finished
 *
 * `pe_start`, `prolog`, the job itself, `epilog` and `pe_stop` each append a
 * line, so the count says how far the shepherd got before it failed.
 *
 * The lines are read with ocs_read_line() and parsed with ocs::uti::parse_number() (CS-3409): a line of any
 * length is one line, and a line with text after the number is not counted any more.
 *
 * @return Number of lines in the exit_status file.
 */
int count_exit_status() {
   int n = 0;
   SGE_STRUCT_STAT sbuf;

   if (!SGE_STAT("exit_status", &sbuf) && sbuf.st_size) {
      FILE *fp;

      if ((fp = fopen("exit_status", "r"))) {
         std::string line;
         while (ocs_read_line(fp, line)) {
            if (int status = 0; ocs::uti::parse_number(line, status)) {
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

static void dup_fd(int *src_fd) {
   int dup_fd[3];

	dup_fd[0] = dup(*src_fd);
	dup_fd[1] = dup(*src_fd);
	dup_fd[2] = dup(*src_fd);

	close(*src_fd);
	close(dup_fd[0]);
	close(dup_fd[1]);

	*src_fd = dup_fd[2];
}

static int set_cloexec(int fd) {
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
 * @brief Write one line to a shepherd file and flush it
 *
 * The line is header_str followed by str; either may be nullptr. As root the write is done
 * with euid root and the effective uid is switched back afterwards, see shepherd_seteuid() for
 * why this switch does not affect the other threads of the shepherd. A failed write or flush
 * is reported with shepherd_panic().
 *
 * @param header_str text written first, or nullptr
 * @param str        text written after header_str, or nullptr
 * @param fp         the open file to write to, nothing is written if nullptr
 * @return 0 if the line was written and flushed, 1 otherwise
 */
static int sh_str2file(const char *header_str, const char *str, FILE *fp) {
   int     ret = 1;
   int     ret_fp = -1;
   int     ret_fl = EOF;
   // the panic text, a fixed stack buffer without heap allocation on the way to shepherd_panic(); snprintf()
   // cuts it at 127 characters, as before CS-3463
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
         snprintf(buffer, sizeof(buffer), "fprintf(%p,%s,%s) failed: %s",
                  static_cast<void *>(fp), header_str?header_str:"<null>",
                  str?str:"<null>", ocs_strerror(errno));
         shepherd_panic(buffer);
      }
      if(ret_fl != 0) {
         snprintf(buffer, sizeof(buffer), "fflush(%p) failed: %s",
                  static_cast<void *>(fp), ocs_strerror(errno));
         shepherd_panic(buffer);
      }
	}
   return ret;
}

/**
 * @brief Open one of the shepherd's files (trace, exit_status or error) for appending
 *
 * The file is created in the current working directory on the first call, which is the
 * job's spool directory; its absolute path is kept in g_shepherd_file_path. The FD_CLOEXEC
 * flag is set so that the file is closed on exec(). Must be called with euid admin user.
 * A failing system call is reported with shepherd_panic().
 *
 * @param shepherd_file which file to open
 * @return the file pointer of the opened file, nullptr on error
 */
static FILE *shepherd_trace_init_intern(st_shepherd_file_t shepherd_file) {
   static char     path[SGE_PATH_MAX];
   static bool     called = false;
   SGE_STRUCT_STAT statbuf;
   // the panic text, a fixed stack buffer without heap allocation, see below; snprintf() cuts it at
   // SGE_PATH_MAX + 127 characters, as before CS-3463
   char            buffer[SGE_PATH_MAX+128];
   char            tmppath[SGE_PATH_MAX];
   int             fd       = -1;
   FILE            *fp      = nullptr;
   int             do_chown = 0;

  	/* 
  	 *  after changing into the jobs cwd we need an 
  	 *  absolute path to the error/trace file 
  	 */
	if (!called) {
      if (getcwd(path, sizeof(path)) == nullptr) {
         snprintf(buffer, sizeof(buffer), "getcwd() failed: %s", ocs_strerror(errno));
         shepherd_panic(buffer);
	   }
		called=true;
	}

   // a stack buffer, no heap: this runs in the child before exec and on the way to shepherd_panic();
   // CS-3569: a path that does not fit is refused, a cut one would open, create and chown another file
   const int path_length = snprintf(tmppath, sizeof(tmppath), "%s/%s", path, g_shepherd_file_name[shepherd_file]);
   if (path_length < 0 || static_cast<size_t>(path_length) >= sizeof(tmppath)) {
      snprintf(buffer, sizeof(buffer), "the path of the shepherd file %s in %s is too long",
               g_shepherd_file_name[shepherd_file], path);
      shepherd_panic(buffer);
      return nullptr;
   }
   sge_strlcpy(g_shepherd_file_path[shepherd_file], tmppath, SGE_PATH_MAX);

	/* If the file does not exist, create it. Otherwise just open it. */
	if (SGE_STAT(tmppath, &statbuf)) {
	  fd = SGE_OPEN3(tmppath, O_RDWR | O_CREAT | O_APPEND, 0644);
      if (fd<0) {
         snprintf(buffer, sizeof(buffer), "creat(%s) failed: %s", tmppath, ocs_strerror(errno));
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
         snprintf(buffer, sizeof(buffer), "open(%s) failed: %s",
                  tmppath, ocs_strerror(errno));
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
      snprintf(buffer, sizeof(buffer), "can't open %s file \"%s\": %s\n",
               g_shepherd_file_name[shepherd_file], tmppath,
               ocs_strerror(errno));
      shepherd_panic(buffer);
      return nullptr;
   }
	if (do_chown && strlen(g_job_owner) > 0) {
		shepherd_trace_chown_intern(g_job_owner, fp, shepherd_file);
	}
	return fp;
}

/** @brief Append a line to the shepherd panic file /tmp/shepherd.PID
 *
 * The last resort when the trace or error file cannot be written. It must not allocate: it runs in the
 * shepherd, also after fork(), and on a failure path, so the time stamp goes into a fixed stack buffer.
 *
 * @param s the message to write
 * @return nothing
 */
static void shepherd_panic(const char *s) {
   FILE *panic_fp;
   char panic_file[255];

   snprintf(panic_file, sizeof(panic_file), "/tmp/shepherd." pid_t_fmt, getpid());
   panic_fp = fopen(panic_file, "a");
   if (panic_fp) {
      char time_buf[128];

      ocs_ctime64_to(time_buf, sizeof(time_buf), 0);
      fprintf(panic_fp, "%s [" uid_t_fmt ":" uid_t_fmt " " pid_t_fmt "]: PANIC: %s\n",
           time_buf, getuid(), geteuid(), getpid(), s);
      FCLOSE(panic_fp);
   }
FCLOSE_ERROR:
   return;
}

/**
 * @brief Switch the effective user id and log a failure to the shepherd panic file
 *
 * The process is not left silently at the wrong privilege level. The switch is made with ocs_seteuid(),
 * which in the shepherd changes the effective user id of the calling thread only: the trace, error and
 * exit_status files are written by every thread of the shepherd, and a process-wide switch around a
 * write would change the identity of another thread that is just signalling the job or talking to
 * systemd as root (CS-3410).
 *
 * @param uid the effective user id to switch to
 * @param op  name of the operation, written into the panic message
 * @return true if the switch succeeded, false otherwise
 */
static bool shepherd_seteuid(const uid_t uid, const char *op) {
   if (ocs_seteuid(uid) != 0) {
      char buffer[256];

      snprintf(buffer, sizeof(buffer), "seteuid(" uid_t_fmt ") failed (%s): %s",
               uid, op, ocs_strerror(errno));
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
static void shepherd_trace_chown_intern(const char *job_owner, FILE *fp,
                                        st_shepherd_file_t shepherd_file) {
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
                  snprintf(buffer, sizeof(buffer), "can't fchmod(fd, 0666): %s\n", ocs_strerror(errno));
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
               snprintf(buffer, sizeof(buffer), "could not fchmod(): %s", ocs_strerror(errno));
               shepherd_panic(buffer);
            }
         }
		}
	}
}

static bool nfs_mounted(const char *path) {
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
