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
 *  Portions of this software are Copyright (c) 2011 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief fstype - report the file system type of a directory
 *
 * Used to decide whether a spool or job directory is on NFS, which changes
 * how the daemons handle locking and file visibility.
 */

#include <cstdio>
#include <cerrno>
#include <cstring>
#include "uti/sge_io.h"
#include <string>
#include "uti/ocs_strerror.h"

#if defined(DARWIN) || defined(FREEBSD) || defined(NETBSD)
#  include <sys/param.h>
#  include <sys/mount.h>
#elif defined(LINUX)
#  include <sys/vfs.h>
#  include <string_view>
#  include "sge_string.h"
#  include "uti/ocs_Tokenizer.h"
#else
#  include <sys/types.h>
#  include <sys/statvfs.h>
#endif

#if defined(SOLARIS)
#include <kstat.h>
#include <nfs/nfs.h>
#include <nfs/nfs_clnt.h>
#endif

/**
 * @brief Print the file system type of a directory
 *
 * On Linux an NFS mount is looked up in /etc/mtab to tell NFSv4 ("nfs4") from older versions ("nfs"). The
 * mount table is read with ocs_read_line() (CS-3409), so a line can have any length; before, a line longer
 * than 8 KiB was split.
 *
 * @param argc argument count
 * @param argv argument vector, argv[1] is the directory
 * @return 0 when the type was printed, 1 on a usage error or an unreadable mount table, 2 when the
 *         directory cannot be examined
 */
int main(int argc, char *argv[]) {

   int ret=1;

   if (argc < 2) {
      printf("Usage: fstype <directory>\n");
      return 1;
   } else {
#if defined(LINUX)
   struct statfs buf;
   FILE *fd = nullptr;
   ret = statfs(argv[1], &buf);
#elif defined(DARWIN) || defined(FREEBSD) || (defined(NETBSD) && !defined(ST_RDONLY))
   struct statfs buf;
   ret = statfs(argv[1], &buf);
#else
   struct statvfs buf;
   ret = statvfs(argv[1], &buf);
#endif

   if(ret!=0) {
      printf("Error: %s\n", ocs_strerror(errno));
      return 2;
   }

#if defined (DARWIN) || defined(FREEBSD) || defined(NETBSD)
   printf("%s\n", buf.f_fstypename);
#elif defined(LINUX)
   /* 0x6969 is NFS_SUPER_MAGIC (see statfs(2) man page) */
   if (buf.f_type == 0x6969) {
      /*
       * Linux is not able to detect the right nfs version form the statfs struct.
       * f_type always returns nfs, even when it's a nfs4. We are looking into
       * the /etc/mtab file until we found a better solution to do this.
       */
      fd = fopen("/etc/mtab", "r");
      if (fd == nullptr) {
         fprintf(stderr, "file system type could not be detected\n");
         printf("unknown fs\n");
         return 1;
      } else {
         bool found_line = false;
         sge_strip_trailing_blanks(argv[1]);
         sge_strip_slash_at_eol(argv[1]);

         const std::string_view path{argv[1]};
         std::string buffer;
         while (ocs_read_line(fd, buffer)) {
            ocs::uti::Tokenizer tok{buffer, " \t"};
            [[maybe_unused]] const auto exported = tok.next(); // where the file system is exported from
            const auto mountpoint = tok.next();                // where it is mounted to
            const auto fstype = tok.next();                    // type of the exported file system

            /* search only in valid lines that contain NFS4 mounts */
            if (mountpoint && fstype && *fstype == "nfs4") {
               /* the mountpoint at the start of the given path: this is it */
               if (path.starts_with(*mountpoint)) {
                  found_line = true;
                  printf("%.*s\n", static_cast<int>(fstype->size()), fstype->data());
                  break;
               }
            }
         }

         fclose(fd);
         if (!found_line) { /*if type could not be detected via /etc/mtab, then we have to print out "nfs"*/
            printf("nfs\n");
         }
      }
   } else {
      if (buf.f_type == 0x52654973) {
         printf("reiserfs\n");
      } else if (buf.f_type == 0x2fc12fc1) {
         printf("zfs\n");
      } else if (buf.f_type == 0xef53) {
         printf("ext4\n");
      } else if (buf.f_type == 0x58465342) {
         printf("xfs\n");
      } else if (buf.f_type == 0x1021994) {
         printf("tmpfs\n");
      } else {
         printf("0x%lx\n", (long unsigned int)buf.f_type);
      }
   }
#else
   printf("%s\n", buf.f_basetype);
#endif
   }
   return 0;
}
