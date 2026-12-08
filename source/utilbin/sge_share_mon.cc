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
 * @brief sge_share_mon - watch the share tree and report how the shares are used
 */
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cstring>

#include "uti/ocs_parse_number.h"
#include "uti/sge_dstring.h"
#include "uti/sge_language.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_component.h"
#include "uti/sge_unistd.h"

#include "gdi/ocs_gdi_ClientBase.h"
#include "gdi/ocs_gdi_Request.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_schedd_conf.h"

#include "sched/sge_sharetree_printing.h"

#include "tom/ocs_List.h"
#include "tom/ocs_Select.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_SC.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_UU.h"

#include "msg_smon.h"

/**
 * @brief Free the lists fetched from qmaster
 *
 * @param sharetree the share tree
 * @param users the users
 * @param projects the projects
 * @param usersets the usersets
 * @param config the scheduler configuration
 * @return 0
 */
static int
free_lists(ocs::tom::ListPtr<ocs::tom::STN> &sharetree, ocs::tom::ListPtr<ocs::tom::UU> &users,
           ocs::tom::ListPtr<ocs::tom::PR> &projects, ocs::tom::ListPtr<ocs::tom::US> &usersets,
           ocs::tom::ListPtr<ocs::tom::SC> &config) {
   DENTER(TOP_LAYER);
   sharetree.reset();
   users.reset();
   projects.reset();
   usersets.reset();
   config.reset();

   DRETURN(0);
}

/**
 * @brief Fetch the share tree and the objects it refers to from qmaster with one multi GDI request
 *
 * Exits the process with 2 if there is no share tree and with 3 if a request failed.
 *
 * @param[out] sharetree receives the share tree
 * @param[out] users receives the users
 * @param[out] projects receives the projects
 * @param[out] usersets receives the usersets
 * @param[out] config receives the scheduler configuration
 * @return 0
 */
static int
setup_lists(ocs::tom::ListPtr<ocs::tom::STN> &sharetree, ocs::tom::ListPtr<ocs::tom::UU> &users,
            ocs::tom::ListPtr<ocs::tom::PR> &projects, ocs::tom::ListPtr<ocs::tom::US> &usersets,
            ocs::tom::ListPtr<ocs::tom::SC> &config) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::AN> alp;               /* answer list for individual gdi_multi */
   ocs::gdi::Request gdi_multi{};
   int sharetree_id = 0;
   int sched_conf_id = 0;
   int user_id = 0;
   int project_id = 0;
   int userset_id = 0;
   bool error;

   /* get share tree */
   sharetree_id = gdi_multi.request(&alp, ocs::gdi::Mode::RECORD, ocs::gdi::Target::STN_LIST, ocs::gdi::Command::GET,
                                    ocs::gdi::SubCommand::NONE, nullptr, ocs::tom::Where<ocs::tom::STN>(),
                                    ocs::tom::what_all<ocs::tom::STN>());
   error = answer_list_output(&alp);

   /* get config list */
   if (!error) {
      sched_conf_id = gdi_multi.request(&alp, ocs::gdi::Mode::RECORD, ocs::gdi::Target::SC_LIST,
                                        ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE, nullptr,
                                        ocs::tom::Where<ocs::tom::SC>(), ocs::tom::what_all<ocs::tom::SC>());
      error = answer_list_output(&alp);
   }

   /* get user list */
   if (!error) {
      user_id = gdi_multi.request(&alp, ocs::gdi::Mode::RECORD, ocs::gdi::Target::UU_LIST, ocs::gdi::Command::GET,
                                  ocs::gdi::SubCommand::NONE, nullptr, ocs::tom::Where<ocs::tom::UU>(),
                                  ocs::tom::what_all<ocs::tom::UU>());
      error = answer_list_output(&alp);
   }

   /* get project list */
   if (!error) {
      project_id = gdi_multi.request(&alp, ocs::gdi::Mode::RECORD, ocs::gdi::Target::PR_LIST, ocs::gdi::Command::GET,
                                     ocs::gdi::SubCommand::NONE, nullptr, ocs::tom::Where<ocs::tom::PR>(),
                                     ocs::tom::what_all<ocs::tom::PR>());
      error = answer_list_output(&alp);
   }

   /*
    * get userset list
    * send gdi multi request to qmaster
    */
   if (!error) {
      userset_id = gdi_multi.request(&alp, ocs::gdi::Mode::SEND, ocs::gdi::Target::US_LIST, ocs::gdi::Command::GET,
                                     ocs::gdi::SubCommand::NONE, nullptr, ocs::tom::Where<ocs::tom::US>(),
                                     ocs::tom::what_all<ocs::tom::US>());
      gdi_multi.wait();
      error = answer_list_output(&alp);
   }

   /* if any of the above operations failed, exit */
   if (error) {
      exit(3);
   }

   /* extract the sharetree lists */
   gdi_multi.get_response(&alp, ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE, ocs::gdi::Target::STN_LIST,
                          sharetree_id, sharetree);
   error = answer_list_output(&alp);

   /* if we have no sharetree, output message and exit */
   if (!error) {
      if (sharetree->empty()) {
         fprintf(stderr, "%s\n", MSG_SGESHAREMON_NOSHARETREE);
         sharetree.reset();
         exit(2);
      }
   }

   /* extract sched_conf, users, projects, usersets */
   if (!error) {
      gdi_multi.get_response(&alp, ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE, ocs::gdi::Target::SC_LIST,
                             sched_conf_id, config);
      error = answer_list_output(&alp);
   }
   if (!error) {
      gdi_multi.get_response(&alp, ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE, ocs::gdi::Target::UU_LIST,
                             user_id, users);
      error = answer_list_output(&alp);
   }
   if (!error) {
      gdi_multi.get_response(&alp, ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE, ocs::gdi::Target::PR_LIST,
                             project_id, projects);
      error = answer_list_output(&alp);
   }
   if (!error) {
      gdi_multi.get_response(&alp, ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE, ocs::gdi::Target::US_LIST,
                             userset_id, usersets);
      error = answer_list_output(&alp);
   }

   /* if any of the above operations failed, exit */
   if (error) {
      free_lists(sharetree, users, projects, usersets, config);
      exit(3);
   }

   DRETURN(0);
}


static void
usage() {
   fprintf(stderr, "%s sge_share_mon [-cdfhilmnorsux] [node_names ...]\n", MSG_USAGE);
   fprintf(stderr, "\n");
   fprintf(stderr, "   -c count          %s\n", MSG_SGESHAREMON_c_OPT_USAGE);
   fprintf(stderr, "   -d delimiter      %s\n", MSG_SGESHAREMON_d_OPT_USAGE);
   fprintf(stderr, "   -f field[,field]  %s\n", MSG_SGESHAREMON_f_OPT_USAGE);
   fprintf(stderr, "   -h                %s\n", MSG_SGESHAREMON_h_OPT_USAGE);
   fprintf(stderr, "   -i interval       %s\n", MSG_SGESHAREMON_i_OPT_USAGE);
   fprintf(stderr, "   -l delimiter      %s\n", MSG_SGESHAREMON_l_OPT_USAGE);
   fprintf(stderr, "   -m output_mode    %s\n", MSG_SGESHAREMON_m_OPT_USAGE);
   fprintf(stderr, "   -n                %s\n", MSG_SGESHAREMON_n_OPT_USAGE);
   fprintf(stderr, "   -o output_file    %s\n", MSG_SGESHAREMON_o_OPT_USAGE);
   fprintf(stderr, "   -r delimiter      %s\n", MSG_SGESHAREMON_r_OPT_USAGE);
   fprintf(stderr, "   -s string_format  %s\n", MSG_SGESHAREMON_s_OPT_USAGE);
   fprintf(stderr, "   -t                %s\n", MSG_SGESHAREMON_t_OPT_USAGE);
   fprintf(stderr, "   -u                %s\n", MSG_SGESHAREMON_u_OPT_USAGE);
   fprintf(stderr, "   -x                %s\n", MSG_SGESHAREMON_x_OPT_USAGE);
   fprintf(stderr, "\n");
}

static FILE *
open_output(const char *file_name, const char *mode) {
   FILE *file = stdout;
   
   if (file_name != nullptr) {
      file = fopen(file_name, mode);
      if (file == nullptr) {
         fprintf(stderr, MSG_FILE_COULDNOTOPENXFORY_SS , file_name, mode);
         fprintf(stderr, "\n");
         exit(1);
      }
   }

   return file;
}

static FILE *
close_output(FILE *file) {
   if (file != stdout) {
      FCLOSE(file);
      file = nullptr;
   }
FCLOSE_ERROR:
   return file;
}


/** @brief Entry point of sge_share_mon
 * @param argc argument count
 * @param argv argument vector
 * @return the program's exit status
 */
int main(int argc, char **argv) {
   DENTER_MAIN(TOP_LAYER, "share_mon");

   ocs::tom::ListPtr<ocs::tom::STN> sharetree;
   ocs::tom::ListPtr<ocs::tom::UU> users;
   ocs::tom::ListPtr<ocs::tom::PR> projects;
   ocs::tom::ListPtr<ocs::tom::US> usersets;
   ocs::tom::ListPtr<ocs::tom::SC> config;

   int interval=15;
   int err=0;
   int count=-1;
   int header=0;
   format_t format;
   char *ofile=nullptr;
   const char **names=nullptr;
   bool group_nodes=true;
   bool decay_usage=false;
   int c;
   extern char *optarg;
   extern int optind;
   FILE *outfile = nullptr;
   const char *output_mode = "a";

   dstring output_dstring = DSTRING_INIT;

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   
   format.name_format  = false;
   format.delim        = "\t";
   format.line_delim   = "\n";
   format.rec_delim    = "\n";
   format.str_format   = "%s";
   format.field_names  = nullptr;
   format.format_times = false;
   format.line_prefix  = nullptr;


#ifdef __SGE_COMPILE_WITH_GETTEXT__  
   /* init language output for gettext() , it will use the right language */
   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */


   // -i and -c are parsed strictly since CS-3423: "5s" is no interval, sscanf() took it as 5
   while ((c = getopt(argc, argv, "i:c:f:d:hl:m:no:r:s:tux")) != -1) {
      switch(c) {
	 case 'i':
	    if (!ocs::uti::parse_number(optarg, interval)) {
		fprintf(stderr, MSG_ERROR_XISNOTAVALIDINTERVAL_S , optarg);
		err++;
	    }
	    break;
	 case 'c':
	    if (!ocs::uti::parse_number(optarg, count)) {
		fprintf(stderr, MSG_ERROR_XISNOTAVALIDCOUNT_S , optarg);
		err++;
	    }
	    break;
         case 'f':
            format.field_names = optarg;
            break;
	 case 'o':
	    ofile = optarg;
	    break;
	 case 'd':
	    format.delim = optarg;
	    break;
         case 'h':
            header = 1;
            break;
	 case 'm':
	    output_mode = optarg;
	    break;
	 case 'n':
	    format.name_format = true;
	    break;
	 case 'l':
	    format.line_delim = optarg;
	    break;
	 case 'r':
	    format.rec_delim = optarg;
	    break;
	 case 's':
	    format.str_format = optarg;
	    break;
	 case 't':
	    format.format_times = true;
	    break;
	 case 'u':
	    decay_usage = true;
	    break;
	 case 'x':
	    group_nodes = false;
	    break;
	 case '?':
	    err++;
      }
   }

   if (err) {
      usage();
      sge_exit(1);
   }

   if ((argc - optind) > 0) {
       names = (const char **)&argv[optind];
   }

   if (ocs::gdi::ClientBase::setup_and_enroll(SGE_SHARE_MON, MAIN_THREAD, &alp) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      sge_exit(1);
   }

   if (header) {
      print_hdr(&output_dstring, &format);
   }

   while (count == -1 || count-- > 0) {
      setup_lists(sharetree, users, projects, usersets, config);

      sconf_set_config(config, nullptr);

      sge_sharetree_print(&output_dstring, nullptr, *sharetree, *users, *projects, *usersets, group_nodes, decay_usage,
                          names,
                          &format);

      if (count && strlen(format.rec_delim)) {
	      sge_dstring_sprintf_append(&output_dstring, "%s", format.rec_delim);
      }

      outfile = open_output(ofile, output_mode);
      fwrite(sge_dstring_get_string(&output_dstring), 
             sge_dstring_strlen(&output_dstring), 1, outfile);
      outfile = close_output(outfile);

      free_lists(sharetree, users, projects, usersets, config);
      sge_dstring_clear(&output_dstring);

      if (count) {
         sleep(interval);
      }
   }

   ocs::gdi::ClientBase::shutdown();

   sge_dstring_free(&output_dstring);

   DRETURN(0);
}
