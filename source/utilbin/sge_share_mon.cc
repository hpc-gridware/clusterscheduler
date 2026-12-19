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
#include <string>

#include "uti/ocs_ProgName.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_language.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_component.h"
#include "uti/sge_unistd.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "sgeobj/sge_answer.h"

#include "procedure/ocs_ProcedureModel.h"
#include "procedure/sharemon/ocs_ShareMonParameter.h"

#include "msg_smon.h"

/**
 * @brief Fetch one share tree report from qmaster, rendered there by the sge_share_mon procedure (CS-3515)
 *
 * Exits the process with 2 if there is no share tree and with 3 if the request failed.
 *
 * @param parameter the switches that shape the report
 * @param[out] output the report is appended here
 * @return nothing
 */
static void
fetch_report(ocs::ShareMonParameter &parameter, std::string &output) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::ProcedureModel model;

   if (!model.make_snapshot(&alp, parameter)) {
      if (answer_list_has_status(&alp, STATUS_EEXIST)) {
         fprintf(stderr, "%s\n", MSG_SGESHAREMON_NOSHARETREE);
         exit(2);
      }
      answer_list_output(&alp);
      exit(3);
   }
   output.append(model.get_output_text());

   DRETURN_VOID;
}

/**
 * @brief Print the usage of sge_share_mon to stderr
 * @return nothing
 */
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

/**
 * @brief Open the output file
 *
 * Exits the process with 1 if the file cannot be opened.
 *
 * @param file_name the file, nullptr for stdout
 * @param mode the fopen() mode
 * @return the opened file, or stdout
 */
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

/**
 * @brief Close the output file, unless it is stdout
 * @param file the file
 * @return nullptr if the file was closed, @p file if it is stdout or closing it failed
 */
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

   int interval=15;
   int err=0;
   int count=-1;
   int header=0;
   char *ofile=nullptr;
   int c;
   extern char *optarg;
   extern int optind;
   FILE *outfile = nullptr;
   const char *output_mode = "a";

   // reused for every round, so that its capacity carries over
   std::string output;

   ocs::tom::ListPtr<ocs::tom::AN> alp;

   // CS-3515: the formatting switches go to qmaster, which renders the report; the defaults are the parameter's
   ocs::ShareMonParameter parameter(to_cstr(SGE_SHARE_MON));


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
            parameter.set_field_names(optarg);
            break;
	 case 'o':
	    ofile = optarg;
	    break;
	 case 'd':
	    parameter.set_delimiter(optarg);
	    break;
         case 'h':
            header = 1;
            break;
	 case 'm':
	    output_mode = optarg;
	    break;
	 case 'n':
	    parameter.set_name_format(true);
	    break;
	 case 'l':
	    parameter.set_line_delimiter(optarg);
	    break;
	 case 'r':
	    parameter.set_record_delimiter(optarg);
	    break;
	 case 's':
	    parameter.set_string_format(optarg);
	    break;
	 case 't':
	    parameter.set_format_times(true);
	    break;
	 case 'u':
	    parameter.set_decay_usage(true);
	    break;
	 case 'x':
	    parameter.set_group_nodes(false);
	    break;
	 case '?':
	    err++;
      }
   }

   if (err) {
      usage();
      sge_exit(1);
   }

   for (int i = optind; i < argc; i++) {
      parameter.add_node_name(argv[i]);
   }

   if (ocs::gdi::ClientBase::setup_and_enroll(SGE_SHARE_MON, MAIN_THREAD, &alp) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      sge_exit(1);
   }

   // the header comes once, in front of the first report
   parameter.set_header(header != 0);

   while (count == -1 || count-- > 0) {
      fetch_report(parameter, output);
      parameter.set_header(false);

      if (count && !parameter.get_record_delimiter().empty()) {
         output.append(parameter.get_record_delimiter());
      }

      outfile = open_output(ofile, output_mode);
      fwrite(output.data(), output.size(), 1, outfile);
      outfile = close_output(outfile);

      output.clear();

      if (count) {
         sleep(interval);
      }
   }

   ocs::gdi::ClientBase::shutdown();

   DRETURN(0);
}
