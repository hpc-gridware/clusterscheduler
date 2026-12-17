/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Plain text rendering of `qstat -j`
 */

#include <ostream>
#include <string>
#include <string_view>
#include <format>
#include <utility>
#include <vector>

#include "uti/ocs_Bits.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_time.h"
#include "uti/ocs_FormatText.h"
#include "uti/ocs_string_format.h"

#include "tom/ocs_Types.h"

#include "sgeobj/ocs_BindingIo.h"
#include "sgeobj/ocs_GrantedResources.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_mesobj.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/sge_path_alias.h"
#include "sgeobj/sge_qref.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/sge_usage.h"
#include "sgeobj/sge_grantedres.h"

#include "sched/sge_schedd_text.h"

#include "qstat/ocs_QStatParameter.h"
#include "qstat/job/ocs_QStatJobViewPlain.h"
#include "qstat/msg_qstat.h"

#include "parse_qsub.h"
#include "sgeobj/ocs_parse_util.h"
#include "sgeobj/ocs_BindingStrategy.h"
#include "sgeobj/ocs_BindingType.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_BN.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CX.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_ID.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JRE.h"
#include "sgeobj/tom/ocs_tom_JRS.h"
#include "sgeobj/tom/ocs_tom_MES.h"
#include "sgeobj/tom/ocs_tom_MR.h"
#include "sgeobj/tom/ocs_tom_PA.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "sgeobj/tom/ocs_tom_QIM.h"
#include "sgeobj/tom/ocs_tom_QR.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_ULNG.h"
#include "sgeobj/tom/ocs_tom_VA.h"

/** @brief Write a list of complex entries as `name=value` pairs
 * @param out buffer to write to
 * @param cel the complex entries
 * @param indent leading whitespace for a continuation line
 * @param separator what goes between two entries
 */
void ocs::QStatJobViewPlain::show_ce_type_list(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::CE> cel,
                                               const char *indent, const char *separator) {
   DENTER(TOP_LAYER);

   bool first = true;
   for (const ocs::tom::ConstElement<ocs::tom::CE> ce : cel) {
      if (first) {
         first = false;
      } else {
         out.append(separator).append(indent);
      }

      const char *name = ce.get<CE_name>();
      if (const char *s = ce.get<CE_stringval>()) {
         out.append(name).append('=').append(s);
      } else {
         out.append(name);
      }
   }

   DRETURN_VOID;
}

/** @brief Report one job in plain text without going through a view object
 *
 * Kept for the callers that have a job but no view - `qalter -w v` and the job
 * verification path.
 *
 * @param out buffer to write to
 * @param ilp the scheduler job info list, holding the reasons a job is not running
 * @param job the job (`JB`)
 * @param flags which parts of the listing were requested
 */
void ocs::QStatJobViewPlain::show_job_details(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::SME> ilp,
                                              const ocs::tom::ConstElement<ocs::tom::JB> job, const int flags) {
   DENTER(TOP_LAYER);
   // create dummy params and view so that we can call virtual methods in this static function
   const ProcedureParameter parameter("", nullptr);
   QStatJobViewPlain view(parameter);

   view.show_job(out, ilp, job, flags);
   DRETURN_VOID;
}

/** @brief Report the hold change of one qalter request in plain text, without a view object
 *
 * The requests of `qalter -verify` hold the same fields, except for the tasks the hold change applies to, which
 * come from each job id. qalter shows the first request with show_job_details() and then the hold change of every
 * request with this function, one row each.
 *
 * @param out buffer to write to
 * @param request the qalter request (`JB`), a reduced job; one without tasks reports nothing
 * @return none
 */
void ocs::QStatJobViewPlain::show_hold_change(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> request) {
   DENTER(TOP_LAYER);
   // create dummy params and view so that we can call the member in this static function
   const ProcedureParameter parameter("", nullptr);
   QStatJobViewPlain view(parameter);

   view.report_hold_change(out, request);
   DRETURN_VOID;
}


/**
 * @brief Report why the pending jobs are not running, as plain text
 *
 * The global messages of the scheduler come first. The job related messages
 * are then merged by message number - a job id named twice for the same
 * number is dropped - and printed as the message text followed by its job ids.
 * The merged list replaces the message list of the model. The message list and
 * the job ids are meant to be sorted, but both sort orders lack their '%' and
 * sort by nothing.
 *
 * @param out buffer to write to
 * @param parameter the call's parameters
 * @param model the fetched lists; its message list is replaced by the merged one
 * @return none
 */
void
ocs::QStatJobViewPlain::show_reasons(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model) {
   DENTER(TOP_LAYER);

   if (const auto sme = model.ilp->front(); sme != nullptr) {
      int first_row = 1;

      /* print global schduling info */
      bool first_run = true;
      for (const auto mes : sme.get<SME_global_message_list>()) {
         if (first_run) {
            out.format("{:<{}} {}\n", ocs::ascii_width(MSG_SCHEDD_SCHEDULINGINFO), left_width,
                       mes.get<MES_message>());
            first_run = false;
         } else {
            out.format("{:<{}} {}\n", ocs::ascii_width(""), left_width, mes.get<MES_message>());
         }
      }

      // the messages are summarized in the order they were stored in; a sort by MES_message_number would change
      // the output (the lPSortList(mlp, "I+", ...) that stood here lacked the '%' and sorted by no key)
      auto mlp = sme.get<SME_message_list>();

      /*
       * Remove all jids which have more than one entry for a MES_message_number
       * After this step the MES_messages are not correct anymore
       * We do not need this messages for the summary output
       */
      {
         auto new_list = ocs::tom::ListPtr<ocs::tom::MES>::create("filtered message list");
         auto flt_nxt_msg = mlp.front();

         while (flt_nxt_msg != nullptr) {
            const auto flt_msg = flt_nxt_msg;

            bool found_msg = false;
            flt_nxt_msg = flt_msg.next();
            for (const auto ref_msg : *new_list) {
               if (ref_msg.get<MES_message_number>() == flt_msg.get<MES_message_number>()) {
                  const auto flt_jids = flt_msg.get<MES_job_number_list>();
                  const auto ref_jids = ref_msg.get<MES_job_number_list>();
                  auto flt_nxt_jid = flt_jids.front();
                  while (flt_nxt_jid != nullptr) {
                     const auto flt_jid = flt_nxt_jid;
                     flt_nxt_jid = flt_jid.next();

                     bool found_jid = false;
                     for (const auto ref_jid : ref_jids) {
                        if (ref_jid.get<ULNG_value>() == flt_jid.get<ULNG_value>()) {
                           flt_jids.erase(flt_jid);
                           found_jid = true;
                           break;
                        }
                     }
                     if (!found_jid) {
                        auto moved_jid = flt_jids.extract(flt_jid);
                        // a message without a job list cannot take it; the id is dropped, as before
                        if (ref_jids != nullptr) {
                           ref_jids.push_back(std::move(moved_jid));
                        }
                     }
                  }
                  found_msg = true;
               }
            }
            if (!found_msg) {
               new_list->push_back(mlp.extract(flt_msg));
            }
         }
         const auto filtered = *new_list;
         sme.set<SME_message_list>(std::move(new_list));
         mlp = filtered;
      }

      std::string text;
      uint32_t last_jid = 0;
      uint32_t last_mid = 0;
      int ids_per_line = 0;
      int initialized = 0;
      first_run = true;
      for (const auto mes : mlp) {
         // the job ids keep their stored order as well, see above
         for (const auto jid_ulng : mes.get<MES_job_number_list>()) {
            bool skip = false;
            bool header = false;
            const uint32_t mid = mes.get<MES_message_number>();
            const uint32_t jid = jid_ulng.get<ULNG_value>();

            if (initialized) {
               if (last_mid == mid && last_jid == jid) {
                  skip = true;
               } else if (last_mid != mid) {
                  header = true;
               }
            } else {
               initialized = 1;
               header = true;
            }
            if (text.size() >= MAX_LINE_LEN || ids_per_line >= MAX_IDS_PER_LINE || header) {
               out.append(text);
               text.clear();
               ids_per_line = 0;
               first_row = 0;
            }

            if (header) {
               if (!first_run) {
                  out.append("\n\n");
               } else {
                  first_run = false;
               }
               out.append(sge_schedd_text(mid + SCHEDD_INFO_OFFSET)).append('\n');
               first_row = 1;
            }

            if (!skip) {
               if (ids_per_line == 0) {
                  text += first_row ? "\t" : ",\n\t";
               } else {
                  text += ",\t";
               }
               text += std::to_string(jid);
               ids_per_line++;
            }

            last_jid = jid;
            last_mid = mid;
         }
      }
      if (!text.empty()) {
         out.append(text).append('\n');
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Begin the report: nothing in plain text
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief End the report: nothing in plain text
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief Begin the list of jobs: nothing in plain text
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief End the list of jobs: nothing in plain text
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_jobs_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief Separate one job from the next with a line of `=`
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_job_separator(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   out.append("==============================================================\n");
   DRETURN_VOID;
}

/**
 * @brief Begin one job: nothing in plain text
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_job_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief End the current job: nothing in plain text
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatJobViewPlain::report_job_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief Report the job number, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param flags which parts of the listing were requested
 */
void ocs::QStatJobViewPlain::report_job_id(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                           int flags) {
   DENTER(TOP_LAYER);
   if (!ocs::uti::has_all(flags, FLG_QALTER)) {
      uint32_t jid = job.get<JB_job_number>();
      if (jid > 0) {
         out.format("{:<{}} {}\n", ocs::ascii_width("job_number:"), left_width, jid);
      } else {
         out.format("{:<{}} {}\n", ocs::ascii_width("job_number:"), left_width, MSG_JOB_UNASSIGNED);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the scheduling category the job was sorted into, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_category_id(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_category_id>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("category_id:"), left_width,
                 job.get<JB_category_id>());
   }
   DRETURN_VOID;
}

/**
 * @brief Report the job script as it was spooled, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_exec_file(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_exec_file>()) {
      if (const char *exec_file = job.get<JB_exec_file>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("exec_file:"), left_width, exec_file);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report when the job was submitted, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_submission_time(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_submission_time>()) {
      if (const uint64_t time_value = job.get<JB_submission_time>(); time_value > 0) {
         out.format("{:<{}} {}\n", ocs::ascii_width("submission_time:"), left_width,
                    ocs_ctime64(time_value));
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the deadline of a deadline job, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_deadline_time(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_deadline>()) {
      if (const uint64_t time_value = job.get<JB_deadline>(); time_value > 0) {
         out.format("{:<{}} {}\n", ocs::ascii_width("deadline:"), left_width,
                    ocs_ctime64(time_value));
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the command line the job was submitted with, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_submit_cmd_line(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_submission_command_line>()) {
      if (const char *str = job.get<JB_submission_command_line>(); str != nullptr) {
         out.format("{:<{}} {}\n", ocs::ascii_width("submit_cmd_line:"), left_width, str);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the command line after defaults and `sge_request` files were applied, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_effective_submit_cmd_line(OutputBuffer &out,
                                                              const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_submission_command_line>()) {
      if (const char *str = job.get<JB_submission_command_line>(); str != nullptr) {
         // the command is the first word of the command line
         ocs::uti::Tokenizer tok{str, " "};
         if (const std::optional<std::string> command = tok.next_string()) {
            out.format("{:<{}} {}\n", ocs::ascii_width("effective_submit_cmd_line:"), left_width,
                       ocs_job_effective_command_line(job, command->c_str()));
         }
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the submitting user and group, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ownership(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_owner>()) {
      if (const char *owner = job.get<JB_owner>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("owner:"), left_width, owner);
      } else {
         out.format("{:<{}} {}\n", ocs::ascii_width("owner:"), left_width, "");
      }
   }

   if (job.has<JB_uid>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("uid:"), left_width, (int) job.get<JB_uid>());
   }

   if (job.has<JB_group>()) {
      if (const char *group = job.get<JB_group>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("group:"), left_width, group);
      } else {
         out.format("{:<{}} {}\n", ocs::ascii_width("group:"), left_width, "");
      }
   }

   if (job.has<JB_gid>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("gid:"), left_width, job.get<JB_gid>());
   }

   if (job.has<JB_grp_list>()) {
      out.format("{:<{}} ", ocs::ascii_width("groups:"), left_width);
#if defined(WITH_EXTENSIONS)
      ocs::tom::ConstList<ocs::tom::ST> grp_list = job.get<JB_grp_list>();

      if (grp_list == nullptr) {
         out.append("NONE");
      } else {
         bool first = true;

         for (ocs::tom::ConstElement<ocs::tom::ST> grp_elem : grp_list) {
            if (first) {
               first = false;
            } else {
               out.append(',');
            }
            out.format("{}({})", grp_elem.get<ST_id>(), grp_elem.get<ST_name>());
         }
      }
#else
      out.append("NOT-AVAILABLE-IN-OCS");
#endif
      out.append('\n');
   }
   DRETURN_VOID;
}

/**
 * @brief Report the parts of the environment the system itself sets, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_env_core(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   const char *name[] = {"O_HOME", "O_LOGNAME", "O_PATH", "O_SHELL", "O_TZ", "O_WORKDIR", "O_HOST", nullptr};
   const char *fmt_string[] = {
      "sge_o_home:", "sge_o_log_name:", "sge_o_path:", "sge_o_shell:", "sge_o_tz:", "sge_o_workdir:", "sge_o_host:",
      nullptr
   };
   int i = -1;

   while (name[++i] != nullptr) {
      const std::string fullname = std::string(VAR_PREFIX) + name[i];
      if (const char *value = job_get_env_string(job, fullname.c_str())) {
         out.format("{:<{}} {}\n", ocs::ascii_width(fmt_string[i]), left_width, value);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the earliest time the job may start, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_execution_time(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_execution_time>()) {
      if (const uint64_t time_value = job.get<JB_execution_time>(); time_value > 0) {
         out.format("{:<{}} {}\n", ocs::ascii_width("execution_time:"), left_width,
                    ocs_ctime64(time_value));
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the accounting string, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_account(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_account>()) {
      if (const char *account = job.get<JB_account>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("account:"), left_width, account);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the checkpointing environment, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_checkpoint(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_checkpoint_name>()) {
      if (const char *ckpt_name = job.get<JB_checkpoint_name>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("checkpoint_object:"), left_width, ckpt_name);
      }
   }

   if (job.has<JB_checkpoint_attr>()) {
      if (uint32_t ckpt_attr = job.get<JB_checkpoint_attr>()) {
         out.format("{:<{}} ", ocs::ascii_width("checkpoint_attr:"), left_width);
         out.append(job_get_ckpt_attr(ckpt_attr));
         out.append('\n');
      }
   }

   if (job.has<JB_checkpoint_interval>()) {
      if (uint32_t ckpt_int = job.get<JB_checkpoint_interval>()) {
         out.format("{:<{}} {} seconds\n", ocs::ascii_width("checkpoint_interval:"), left_width, ckpt_int);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the working directory, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_cwd(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_cwd>()) {
      if (const char *cwd = job.get<JB_cwd>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("cwd:"), left_width, cwd);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the path aliases in effect, as plain text
 *
 * Shown only for a job that holds a working directory, as before; the working directory itself is reported by
 * report_cwd().
 *
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_path_aliases(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_cwd>()) {
      if (job.has<JB_path_aliases>()) {
         if (ocs::tom::ConstList<ocs::tom::PA> path_aliases = job.get<JB_path_aliases>()) {
            delis[0] = " ";
            int fields[] = {PA_origin, PA_submit_host, PA_exec_host, PA_translation, 0};
            out.format("{:<{}} ", ocs::ascii_width("path_aliases:"), left_width);
            uni_print_list(out, path_aliases, fields, delis, FLG_NO_DELIS_STRINGS);
         }
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the prefix that marks directives in the job script, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_directive_prefix(OutputBuffer &out,
                                                     const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_directive_prefix>()) {
      if (const char *prefix = job.get<JB_directive_prefix>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("directive_prefix:"), left_width, prefix);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report where standard input comes from, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_stdin_path_list(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_stdin_path_list>()) {
      if (ocs::tom::ConstList<ocs::tom::PN> list = job.get<JB_stdin_path_list>()) {
         delis[0] = ":";
         int fields[] = {PN_host, PN_file_host, PN_path, PN_file_staging, 0};
         out.format("{:<{}} ", ocs::ascii_width("stdin_path_list:"), left_width);
         uni_print_list(out, list, fields, delis, FLG_NO_DELIS_STRINGS);
         out.append('\n');
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report where standard output goes, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_stdout_path_list(OutputBuffer &out,
                                                     const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_stdout_path_list>()) {
      if (ocs::tom::ConstList<ocs::tom::PN> list = job.get<JB_stdout_path_list>()) {
         delis[0] = ":";
         int fields[] = {PN_host, PN_file_host, PN_path, PN_file_staging, 0};
         out.format("{:<{}} ", ocs::ascii_width("stdout_path_list:"), left_width);
         uni_print_list(out, list, fields, delis, FLG_NO_DELIS_STRINGS);
         out.append('\n');
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report where standard error goes, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_stderr_path_list(OutputBuffer &out,
                                                     const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_stderr_path_list>()) {
      if (ocs::tom::ConstList<ocs::tom::PN> path_list = job.get<JB_stderr_path_list>()) {
         delis[0] = ":";
         int fields[] = {PN_host, PN_file_host, PN_path, PN_file_staging, 0};
         out.format("{:<{}} ", ocs::ascii_width("stderr_path_list:"), left_width);
         uni_print_list(out, path_list, fields, delis, FLG_NO_DELIS_STRINGS);
         out.append('\n');
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report whether the job reserves resources while it waits, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_reserve(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_reserve>()) {
      if (const bool reserve = job.get<JB_reserve>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("reserve:"), left_width, reserve ? "y" : "n");
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report whether standard error is merged into standard output, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_merge_stderr(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_merge_stderr>()) {
      if (const bool merge = job.get<JB_merge_stderr>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("merge:"), left_width, merge ? "y" : "n");
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the hard and soft resource requests, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_request_set_list(OutputBuffer &out,
                                                     const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_request_set_list>()) {
      ocs::tom::ConstList<ocs::tom::JRS> jrs_list = job.get<JB_request_set_list>();
      for (ocs::tom::ConstElement<ocs::tom::JRS> jrs : jrs_list) {
         uint32_t scope = jrs.get<JRS_scope>();

         if (ocs::tom::ConstList<ocs::tom::CE> lp = jrs.get<JRS_hard_resource_list>()) {
            std::string str_attrib = get_scope_list_name(scope, JRS_hard_resource_list, true);

            out.format("{:<{}} ", ocs::ascii_width(str_attrib), left_width);
            show_ce_type_list(out, lp, "", ",");
            out.append('\n');
         }

         if (ocs::tom::ConstList<ocs::tom::CE> lp = jrs.get<JRS_soft_resource_list>()) {
            std::string str_attrib = get_scope_list_name(scope, JRS_soft_resource_list, true);

            out.format("{:<{}} ", ocs::ascii_width(str_attrib), left_width);
            show_ce_type_list(out, lp, "", ",");
            out.append('\n');
         }

         if (ocs::tom::ConstList<ocs::tom::QR> lp = jrs.get<JRS_hard_queue_list>()) {
            std::string str_attrib = get_scope_list_name(scope, JRS_hard_queue_list, true);
            delis[0] = " ";

            int fields[] = {QR_name, 0};
            out.format("{:<{}} ", ocs::ascii_width(str_attrib), left_width);
            uni_print_list(out, lp, fields, delis, FLG_NO_DELIS_STRINGS);
         }

         if (ocs::tom::ConstList<ocs::tom::QR> lp = jrs.get<JRS_soft_queue_list>()) {
            std::string str_attrib = get_scope_list_name(scope, JRS_soft_queue_list, true);
            delis[0] = " ";

            int fields[] = {QR_name, 0};
            out.format("{:<{}} ", ocs::ascii_width(str_attrib), left_width);
            uni_print_list(out, lp, fields, delis, FLG_NO_DELIS_STRINGS);
         }

         const char *allocation_rule = jrs.get<JRS_allocation_rule>();
         if (allocation_rule != nullptr) {
            std::string str_attrib = get_scope_list_name(scope, JRS_allocation_rule, true);

            out.format("{:<{}} {}\n", ocs::ascii_width(str_attrib), left_width, allocation_rule);
         }
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report which job events trigger a mail, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_mail_options(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_mail_options>()) {
      if (const uint32_t mail_options = job.get<JB_mail_options>()) {
         std::string mailopt;
         ocs_mailopt_append(mailopt, mail_options);
         out.format("{:<{}} {}\n", ocs::ascii_width("mail_options:"), left_width, mailopt);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report who is mailed about the job, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_mail_list(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_mail_list>()) {
      if (ocs::tom::ConstList<ocs::tom::MR> mail_list = job.get<JB_mail_list>()) {
         int fields[] = {MR_user, MR_host, 0};
         delis[0] = "@";
         out.format("{:<{}} ", ocs::ascii_width("mail_list:"), left_width);
         uni_print_list(out, mail_list, fields, delis, FLG_NO_DELIS_STRINGS);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report whether the job is warned before it is signalled, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_notify(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_notify>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("notify:"), left_width, job.get<JB_notify>() ? "TRUE" : "FALSE");
   }
   DRETURN_VOID;
}

/**
 * @brief Report the job name, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_name(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_job_name>()) {
      // a job without a name prints the label alone
      out.format("{:<{}} ", ocs::ascii_width("job_name:"), left_width).append(job.get<JB_job_name>()).append('\n');
   }
   DRETURN_VOID;
}

/**
 * @brief Report the priority the job was submitted with, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_priority(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_priority>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("priority:"), left_width,
                 static_cast<int>(job.get<JB_priority>()) - BASE_PRIORITY);
   }
   DRETURN_VOID;
}

/**
 * @brief Report the share the job was submitted with, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_job_share(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_jobshare>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("jobshare:"), left_width,
                 job.get<JB_jobshare>());
   }
   DRETURN_VOID;
}

/**
 * @brief Report whether the job may be restarted after a failure, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_restart(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_restart>()) {
      if (const uint32_t restart = job.get<JB_restart>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("restart:"), left_width, (restart == 2) ? "n" : "y");
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the shell the job runs under, per host, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_shell_list(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_shell_list>()) {
      if (ocs::tom::ConstList<ocs::tom::PN> list = job.get<JB_shell_list>()) {
         delis[0] = ":";
         constexpr int fields[] = {PN_host, PN_path, 0};
         out.format("{:<{}} ", ocs::ascii_width("shell_list:"), left_width);
         uni_print_list(out, list, fields, delis, FLG_NO_DELIS_STRINGS);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Emit the job's environment (JB_env_list) in plain qstat -j output.
 *
 * SECURITY (CS-2355, MEDIUM-QSTAT-001): the environment is printed verbatim
 * (after splitting off the internal VAR_PREFIX variables) with no redaction, so
 * secrets captured at submit time — e.g. via qsub -V (AWS_SECRET_ACCESS_KEY,
 * *_TOKEN, *_PASSWORD, …) — are shown to any user permitted to qstat -j this
 * job. Whether and how to redact (denylist and/or owner/manager gating) is a
 * pending site-policy decision tracked in CS-2355; no redaction is applied here
 * yet. If this is changed, change the JSON view too
 * (QStatJobViewJSON::report_env_list); the XML view currently emits nothing.
 *
 * @param[in,out] out output buffer
 * @param[in]     job job element to report
 */
void ocs::QStatJobViewPlain::report_env_list(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_env_list>()) {
      if (ocs::tom::ConstList<ocs::tom::VA> env_list = job.get<JB_env_list>()) {
         // the variables with VAR_PREFIX are not shown: they are split off a copy, since the job is the caller's
         const auto list = env_list.clone();
         ocs::tom::ListPtr<ocs::tom::VA> do_not_print;
         var_list_split_prefix_vars(*list, do_not_print, VAR_PREFIX);

         if (list->empty()) {
            out.format("{:<{}} {}\n", ocs::ascii_width("env_list:"), left_width, "NONE");
         } else {
            delis[0] = "=";
            constexpr int fields[] = {VA_variable, VA_value, 0};
            out.format("{:<{}} ", ocs::ascii_width("env_list:"), left_width);
            uni_print_list(out, *list, fields, delis, FLG_NO_DELIS_STRINGS | FLG_NO_VALUE_AS_EMPTY);
            out.append('\n');
         }
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the verification mode the job was submitted with, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_verify(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_verify>()) {
      if (job.get<JB_verify>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("verify:"), left_width, "-verify");
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the arguments passed to the job script, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_job_args(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_job_args>()) {
      if (ocs::tom::ConstList<ocs::tom::ST> list = job.get<JB_job_args>(); list != nullptr) {
         delis[0] = "";
         int fields[] = {ST_name, 0};
         out.format("{:<{}} ", ocs::ascii_width("job_args:"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the tasks of an array job that were selected, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_job_identifier_list(OutputBuffer &out,
                                                        const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_job_identifier_list>()) {
      if (ocs::tom::ConstList<ocs::tom::ID> list = job.get<JB_job_identifier_list>()) {
         // the identifiers are ID elements, as the JSON view reads them
         int fields[] = {ID_str, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("job_identifier_list:"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the size of the spooled job script, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_script_size(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_script_size>()) {
      if (const uint32_t size = job.get<JB_script_size>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("script_size:"), left_width, size);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the name of the job script, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_script_file(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_script_file>()) {
      if (const char *file = job.get<JB_script_file>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("script_file:"), left_width, file);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the job script itself, for a script read from standard input, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_script_ptr(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_script_ptr>()) {
      if (const char *file = job.get<JB_script_ptr>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("script_ptr:"), left_width, file);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the parallel environment and the slot range requested, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_pe(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_pe>()) {
      if (const char *pe = job.get<JB_pe>()) {
         // a list without ranges prints nothing behind "range: "
         out.format("{:<{}} {} range: ", ocs::ascii_width("parallel_environment:"), left_width, pe)
            .append(ocs_range_list_text(job.get<JB_pe_range>(), true, false, false))
            .append('\n');
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the jobs this one was asked to wait for, as they were named, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_jid_request_list(OutputBuffer &out,
                                                     const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_jid_request_list>()) {
      if (ocs::tom::ConstList<ocs::tom::JRE> list = job.get<JB_jid_request_list>()) {
         int fields[] = {JRE_job_name, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("jid_request_list (req):"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the jobs this one is still waiting for, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_jid_predecessor_list(OutputBuffer &out,
                                                         const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_jid_predecessor_list>()) {
      if (ocs::tom::ConstList<ocs::tom::JRE> list = job.get<JB_jid_predecessor_list>()) {
         int fields[] = {JRE_job_number, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("jid_predecessor_list:"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the jobs waiting for this one, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_jid_successor_list(OutputBuffer &out,
                                                       const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_jid_successor_list>()) {
      if (ocs::tom::ConstList<ocs::tom::JRE> list = job.get<JB_jid_successor_list>()) {
         int fields[] = {JRE_job_number, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("jid_successor_list:"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the array dependencies as they were named, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ja_ad_request_list(OutputBuffer &out,
                                                       const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ja_ad_request_list>()) {
      if (ocs::tom::ConstList<ocs::tom::JRE> list = job.get<JB_ja_ad_request_list>()) {
         int fields[] = {JRE_job_name, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("ja_ad_request_list (req):"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the array jobs whose tasks this one is waiting for, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ja_ad_predecessor_list(OutputBuffer &out,
                                                           const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ja_ad_predecessor_list>()) {
      if (ocs::tom::ConstList<ocs::tom::JRE> list = job.get<JB_ja_ad_predecessor_list>()) {
         int fields[] = {JRE_job_number, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("ja_ad_predecessor_list:"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the array jobs whose tasks wait for this one, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ja_ad_successor_list(OutputBuffer &out,
                                                         const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ja_ad_successor_list>()) {
      if (ocs::tom::ConstList<ocs::tom::JRE> list = job.get<JB_ja_ad_successor_list>()) {
         int fields[] = {JRE_job_number, 0};
         delis[0] = "";
         out.format("{:<{}} ", ocs::ascii_width("ja_ad_successor_list:"), left_width);
         uni_print_list(out, list, fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report which queues the job could run in, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_verify_suitable_queues(OutputBuffer &out,
                                                           const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_verify_suitable_queues>()) {
      if (const uint32_t vsq = job.get<JB_verify_suitable_queues>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("verify_suitable_queues:"), left_width, vsq);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the soft wallclock limit, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_soft_wallclock_gmt(OutputBuffer &out,
                                                       const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_soft_wallclock_gmt>()) {
      if (const uint64_t time_value = job.get<JB_soft_wallclock_gmt>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("soft_wallclock_gmt:"), left_width,
                    ocs_ctime64(time_value));
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the hard wallclock limit, as plain text
 * @param out buffer to write to
 * @param job the job
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_hard_wallclock_gmt(OutputBuffer &out,
                                                       const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_hard_wallclock_gmt>()) {
      if (const uint64_t time_value = job.get<JB_hard_wallclock_gmt>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("hard_wallclock_gmt:"), left_width,
                    ocs_ctime64(time_value));
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the job version, which counts how often the job was modified, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_version(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_version>()) {
      if (uint32_t version = job.get<JB_version>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("version:"), left_width, version);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the tickets a manager granted the job, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_override_tickets(OutputBuffer &out,
                                                     const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_override_tickets>()) {
      if (uint32_t tickets = job.get<JB_override_tickets>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("override_tickets:"), left_width, tickets);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the advance reservation the job runs in, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ar(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ar>()) {
      if (uint32_t ar_id = job.get<JB_ar>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("ar_id:"), left_width, ar_id);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the project the job is accounted to, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_project(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_project>()) {
      if (const char *project = job.get<JB_project>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("project:"), left_width, project);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the department the submitting user belongs to, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_department(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_department>()) {
      if (const char *dept = job.get<JB_department>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("department:"), left_width, dept);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report whether the client waits for the job, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_sync_options(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_sync_options>()) {
      if (job.get<JB_sync_options>()) {
         std::string sync_flags = job_get_sync_options_string(job);
         out.format("{:<{}} {}\n", ocs::ascii_width("sync_options:"), left_width, sync_flags);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the task range of an array job, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ja_structure(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ja_structure>()) {
      if (job_is_array(job)) {
         const auto [start, end, step] = job_get_submit_task_ids(job);
         out.format("{:<{}} {}-{}:{}\n", ocs::ascii_width("job-array tasks:"), left_width, start, end, step);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report how many tasks of an array job have not started yet, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_pending_tasks(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ja_n_h_ids>()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("pending_tasks:"), left_width, count_pending_tasks(job));
   }
   DRETURN_VOID;
}

/**
 * @brief Report how many tasks of an array job may run at once, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_ja_task_concurrency(OutputBuffer &out,
                                                        const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_ja_task_concurrency>()) {
      if (uint32_t tc = job.get<JB_ja_task_concurrency>()) {
         out.format("{:<{}} {}\n", ocs::ascii_width("task_concurrency:"), left_width, tc);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the job context, as plain text
 *
 * A job the qmaster has not seen yet, the one `qsub -verify` shows, holds its context switches as instructions in
 * `JB_context_change` (CS-3058); the row shows the context the job gets once they are applied (CS-3601). A qalter
 * request holds no `JB_context` and shows no row here; its instructions are its context change.
 *
 * @param out buffer to write to
 * @param job the job
 * @return none
 */
void ocs::QStatJobViewPlain::report_ctx_list(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_context>()) {
      ocs::tom::ListPtr<ocs::tom::VA> effective;
      ocs::tom::ConstList<ocs::tom::VA> list = job.get<JB_context>();
      if (job.has<JB_context_change>() && job.get<JB_context_change>()) {
         effective = ocs_context_get_effective(job);
         list = effective ? effective.get() : ocs::tom::ConstList<ocs::tom::VA>();
      }
      if (list) {
         constexpr int fields[] = {VA_variable, VA_value, 0};
         delis[0] = "=";
         out.format("{:<{}} ", ocs::ascii_width("context:"), left_width);
         uni_print_list(out, list, fields, delis, FLG_NO_DELIS_STRINGS);
         out.append('\n');
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report the context change of a qalter request, as plain text
 *
 * The request holds the instructions of `-ac`, `-dc` and `-sc` in the order given, each switch a marker (`+`,
 * `-`, `=`) followed by its variables (CS-3058). The row names one group per marker, as the change applies them:
 *
 *     context_change:        add a=1,b=2; delete c; set x=1
 *
 * A `set` without variables clears the context and is shown as `set NONE`; an `add` or `delete` without
 * variables changes nothing and is left out.
 *
 * @param out buffer to write to
 * @param job the qalter request
 * @return none
 */
void ocs::QStatJobViewPlain::report_context_change(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (!job.has<JB_context_change>()) {
      DRETURN_VOID;
   }
   const ocs::tom::ConstList<ocs::tom::CX> change = job.get<JB_context_change>();
   if (!change) {
      DRETURN_VOID;
   }

   // the groups as "<operation> <variables>"; a request without a leading marker replaces the context (set_context())
   std::vector<std::pair<char, std::string>> groups;
   for (const auto change_ep : change) {
      const char *name = change_ep.get<CX_variable>();
      if (name == nullptr) {
         continue;
      }
      if (*name == '+' || *name == '-' || *name == '=') {
         groups.emplace_back(*name, std::string{});
         continue;
      }
      if (groups.empty()) {
         groups.emplace_back('=', std::string{});
      }
      std::string &variables = groups.back().second;
      if (!variables.empty()) {
         variables += ',';
      }
      variables += name;
      // a deleted variable has no value; a variable added without one is shown by its name alone
      if (const char *value = change_ep.get<CX_value>(); value != nullptr && groups.back().first != '-') {
         variables += '=';
         variables += value;
      }
   }

   std::string text;
   for (const auto &[mode, variables] : groups) {
      if (variables.empty() && mode != '=') {
         continue;
      }
      if (!text.empty()) {
         text += "; ";
      }
      text += mode == '+' ? "add " : mode == '-' ? "delete " : "set ";
      text += variables.empty() ? "NONE" : variables;
   }
   if (!text.empty()) {
      out.format("{:<{}} {}\n", ocs::ascii_width("context_change:"), left_width, text);
   }
   DRETURN_VOID;
}

/**
 * @brief Report the hold change of a qalter request, as plain text
 *
 * The tasks of the request carry the `-h` value in `JAT_hold`, the same for every task: a command (add, remove or
 * set) and the hold types it addresses. The row names both, the job and the tasks the change applies to - the
 * task ranges given with the job id, or none for the whole job:
 *
 *     hold_change:           add user hold on job 12 tasks 1-10:2
 *     hold_change:           remove user,operator,system hold on job 13
 *
 * A job given by name or pattern is named as given, also the `*` of a request for the jobs of users (`-u`).
 *
 * @param out buffer to write to
 * @param job the qalter request
 * @return none
 */
void ocs::QStatJobViewPlain::report_hold_change(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (!job.has<JB_ja_tasks>()) {
      DRETURN_VOID;
   }
   const ocs::tom::ConstList<ocs::tom::JAT> tasks = job.get<JB_ja_tasks>();
   if (!tasks || tasks.empty()) {
      DRETURN_VOID;
   }

   const uint32_t hold = tasks.front().get<JAT_hold>();
   const uint32_t target = hold & MINUS_H_TGT_ALL;
   const uint32_t command = ocs::uti::clear_bits(hold, MINUS_H_TGT_ALL);

   std::string text;
   if (command == MINUS_H_CMD_SUB) {
      text = "remove ";
   } else if (command == MINUS_H_CMD_SET) {
      text = "set hold to ";
   } else {
      text = "add ";
   }

   static constexpr std::pair<uint32_t, const char *> target_names[] = {
      {MINUS_H_TGT_USER, "user"},
      {MINUS_H_TGT_OPERATOR, "operator"},
      {MINUS_H_TGT_SYSTEM, "system"},
      {MINUS_H_TGT_JA_AD, "array_dependency"}
   };
   bool first = true;
   for (const auto &[bit, name] : target_names) {
      if (ocs::uti::has_all(target, bit)) {
         if (!first) {
            text += ',';
         }
         text += name;
         first = false;
      }
   }
   if (first) {
      text += "NONE";
   }
   if (command != MINUS_H_CMD_SET) {
      text += " hold";
   }

   // the job: its number, or the name or pattern of a request by name (":<given>:<new name>", see qalter)
   if (const uint32_t job_number = job.get<JB_job_number>(); job_number > 0) {
      text += " on job ";
      ocs::uti::append_number(text, job_number);
   } else if (const char *name = job.get<JB_job_name>(); name != nullptr && *name == ':') {
      const std::string_view given{name + 1};
      text += " on job ";
      text += given.substr(0, given.find(':'));
   } else {
      text += " on all jobs";
   }

   // the task ranges given with the job id, or none for the whole job
   ocs::tom::ConstList<ocs::tom::RN> ranges;
   if (job.has<JB_ja_structure>()) {
      ranges = job.get<JB_ja_structure>();
   }
   if (ranges && !ranges.empty()) {
      // ocs_range_list_append() puts a comma before a range when the text is not empty
      text += " tasks ";
      text += ocs_range_list_text(ranges, false, false, false);
   }

   out.format("{:<{}} {}\n", ocs::ascii_width("hold_change:"), left_width, text);
   DRETURN_VOID;
}

/**
 * @brief Report the requested core binding, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_binding(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (job.has<JB_binding>()) {
      const auto binding_elem = job.get<JB_binding>();
      std::string binding_param;;
      BindingIo::binding_print_to_string(binding_elem, binding_param);
      out.format("{:<{}} {}\n", ocs::ascii_width("binding:"), left_width, binding_param);
   }
   DRETURN_VOID;
}

/**
 * @brief Begin the tasks of the current job, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_task_list_started(OutputBuffer &out,
                                                      const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief End the task list, as plain text
 * @param out buffer to write to
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_task_list_finished(OutputBuffer &out,
                                                       const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief Begin one task, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_started(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                 const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief End the current task, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_finished(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                  const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief Report the task number, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_id(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                            const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/**
 * @brief Report the state of the task, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_state(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                               const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   uint32_t task_number = task.get<JAT_task_number>();

   char state_string[8];
   const uint32_t state = jatask_combine_state_and_status_for_output(job, task);
   job_get_state_string(state_string, state);

   out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("job_state"), left_width_short, task_number, mid_width,
              state_string);
   DRETURN_VOID;
}

/**
 * @brief Report the resources the task has consumed, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_task_usage(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                               const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);

   /* jobs whose job start orders were not processed to the end due to a qmaster/schedd collision appear
    * in the JB_ja_tasks list but are not running - thus we may not print usage for those */
   if (task.get<JAT_status>() != JRUNNING && task.get<JAT_status>() != JTRANSFERING) {
      DRETURN_VOID;
   }

   // Collect data
   Usage usage = {};
   accumulate_usage(task, usage);

   // Show data
   const std::string vmem_string = ocs_double_memory(usage.vmem);
   const std::string maxvmem_string = ocs_double_memory(usage.maxvmem);
   const std::string rss_string = ocs_double_memory(usage.rss);
   const std::string maxrss_string = ocs_double_memory(usage.maxrss);

   const uint32_t task_number = task.get<JAT_task_number>();
   out.format("{:<{}} {:>{}}: ", ocs::ascii_width("usage"), left_width_short, task_number, mid_width);
   out.format(
      "wallclock={},cpu={},mem={:<5.5f} GBs,io={:<5.5f},ioops={:.0f},iow={},vmem={},maxvmem={},rss={},maxrss={}",
      ocs_double_time(usage.wallclock, true), ocs_double_time(usage.cpu, true),
      usage.mem, usage.io, usage.ioops, ocs_double_time(usage.iow, true),
      (usage.vmem == 0.0) ? "N/A" : vmem_string.c_str(),
      (usage.maxvmem == 0.0) ? "N/A" : maxvmem_string.c_str(),
      (usage.rss == 0.0) ? "N/A" : rss_string.c_str(),
      (usage.maxrss == 0.0) ? "N/A" : maxrss_string.c_str());

   if (usage.have_mem_details) {
      out.format(",pss={},maxpss={},pmem={},smem={}", ocs_double_memory(usage.pss), ocs_double_memory(usage.maxpss),
                 ocs_double_memory(usage.pmem), ocs_double_memory(usage.smem));
   }
   out.append('\n');
   DRETURN_VOID;
}

/**
 * @brief Report the cores the task was bound to, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_exec_binding_list(OutputBuffer &out,
                                                           const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                           const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   uint32_t task_number = task.get<JAT_task_number>();

   // show binding information
   if (task.get<JAT_status>() == JRUNNING || task.get<JAT_status>() == JTRANSFERING) {
      ocs::tom::ConstList<ocs::tom::GRU> granted_resources = task.get<JAT_granted_resources_list>();
      out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("exec_binding_list"), left_width_short, task_number,
                 mid_width, GrantedResources::to_string(granted_resources));
   }
   DRETURN_VOID;
}

/**
 * @brief Report the queue instances the task runs in, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_exec_queue_list(OutputBuffer &out,
                                                         const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                         const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);

   // show granted host list
   // If we do not have the list then skip the output
   if (task.has<JAT_granted_destin_identifier_list>()) {
      delis[0] = "=";
      ocs::tom::ConstList<ocs::tom::JG> gdil_org = task.get<JAT_granted_destin_identifier_list>();
      int queue_fields[] = {JG_qname, JG_slots, 0};
      uint32_t task_number = task.get<JAT_task_number>();
      out.format("{:<{}} {:>{}}: ", ocs::ascii_width("exec_queue_list"), left_width_short, task_number, mid_width);
      uni_print_list(out, gdil_org, queue_fields, delis, 0);
   }
   DRETURN_VOID;
}

/**
 * @brief Report the hosts the task runs on, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_exec_host_list(OutputBuffer &out,
                                                        const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                        const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   uint32_t task_number = task.get<JAT_task_number>();

   // show granted host list
   // If we do not have the list then skip the output
   if (task.has<JAT_granted_destin_identifier_list>()) {
      delis[0] = "=";
      ocs::tom::ConstList<ocs::tom::JG> gdil_org = task.get<JAT_granted_destin_identifier_list>();

      // get the list of granted hosts and make it unique
      // skip tasks that have not been scheduled so far
      if (const auto gdil_unique = gdil_make_host_unique(gdil_org)) {
         // print the task number and the list of granted hosts
         const int host_fields[] = {JG_qhostname, JG_slots, 0};
         out.format("{:<{}} {:>{}}: ", ocs::ascii_width("exec_host_list"), left_width_short, task_number,
                    mid_width);
         uni_print_list(out, gdil_unique.get(), host_fields, delis, 0);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report when the task started, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_task_start_time(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                    const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   uint32_t task_number = task.get<JAT_task_number>();
   out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("start_time"), left_width_short, task_number, mid_width,
              ocs_ctime64(task.get<JAT_start_time>()));
   DRETURN_VOID;
}

/**
 * @brief Report when the task finished, as plain text
 *
 * CS-1908 retention: emit end_time only for retained finished ja_tasks
 * (JAT_status == JFINISHED). For live/pending rows the field is either 0 or
 * an execd-side h_rt projection that would be misleading here.
 *
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 * @return nothing
 */
void ocs::QStatJobViewPlain::report_task_end_time(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                  const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   if (task.get<JAT_status>() != JFINISHED) {
      DRETURN_VOID;
   }
   uint32_t task_number = task.get<JAT_task_number>();
   out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("end_time"), left_width_short, task_number, mid_width,
              ocs_ctime64(task.get<JAT_end_time>()));
   DRETURN_VOID;
}

/**
 * @brief Report the devices the task may access on its hosts, as plain text
 *
 * One line per task, host=(path:mode ...) per host, see gru_list_get_devices_string(); left out
 * when the task has no devices.
 *
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void
ocs::QStatJobViewPlain::report_task_granted_devices(OutputBuffer &out,
                                                 const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                 const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   const std::string devices =
         gru_list_get_devices_string(task.get<JAT_granted_resources_list>(), task_host_names(task));
   if (!devices.empty()) {
      out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("granted_devices"), left_width_short,
                 task.get<JAT_task_number>(), mid_width, devices);
   }
   DRETURN_VOID;
}

/**
 * @brief Report the resource map ids the task was granted, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_resource_map(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                      const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   std::string task_resources;
   std::string id_buffer;

   /* go through all RSMAP resources for the particular task and create a string */
   bool is_first_remap = true;
   for (ocs::tom::ConstElement<ocs::tom::GRU> resu : task.get<JAT_granted_resources_list>()) {
      if (static_cast<GrantedResources::Type>(resu.get<GRU_type>()) ==
          GrantedResources::Type::GRU_RESOURCE_MAP_TYPE) {
         const char *name = resu.get<GRU_name>();
         const char *host = resu.get<GRU_host>();
         ocs::tom::ConstList<ocs::tom::RESL> ids = resu.get<GRU_resource_map_list>();

         if (name != nullptr && ids != nullptr && host != nullptr) {
            if (is_first_remap) {
               is_first_remap = false;
            } else {
               task_resources.push_back(',');
            }
            task_resources.append(name);
            task_resources.push_back('=');
            task_resources.append(host);
            task_resources.append("=(");
            id_buffer.clear();
            task_resources.append(granted_res_get_id_string(id_buffer, ids));
            task_resources.push_back(')');
         }
      }
   }
   /* print out granted resources */
   uint32_t task_number = task.get<JAT_task_number>();
   // nothing written means no resource map; every entry written contains at least "=(" and is never empty
   out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("resource_map"), left_width_short, task_number, mid_width,
              !task_resources.empty() ? task_resources.c_str() : "NONE");
   DRETURN_VOID;
}

/**
 * @brief Report why the task failed, as plain text
 * @param out buffer to write to
 * @param job the job
 * @param task the array task the row is about
 */
void ocs::QStatJobViewPlain::report_task_error_reason(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                                      const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);
   uint32_t task_number = task.get<JAT_task_number>();
   for (ocs::tom::ConstElement<ocs::tom::QIM> mesobj : task.get<JAT_message_list>()) {
      if (const char *message = mesobj.get<QIM_message>()) {
         out.format("{:<{}} {:>{}}: {}\n", ocs::ascii_width("error_reason"), left_width_short, task_number,
                    mid_width, message);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Report why the job has not been scheduled yet, as plain text
 * @param out buffer to write to
 * @param ilp the scheduler job info list (`SME`), holding the reasons a job is not running
 * @param job the job
 */
void ocs::QStatJobViewPlain::report_schedd_job_info(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::SME> ilp,
                                                    const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   if (const ocs::tom::ConstElement<ocs::tom::SME> sme = ilp.front(); sme != nullptr) {
      // Local lambda to print a message with correct prefix/indent
      bool first_run = true;
      auto print_sched_message = [&](const char *msg) {
         if (first_run) {
            out.format("{:<{}} {}\n", ocs::ascii_width(MSG_SCHEDD_SCHEDULINGINFO), left_width, msg);
            first_run = false;
         } else {
            out.format("{:<{}} {}\n", ocs::ascii_width(""), left_width, msg);
         }
      };

      /* global scheduling info */
      for (ocs::tom::ConstElement<ocs::tom::MES> mes : sme.get<SME_global_message_list>()) {
         print_sched_message(mes.get<MES_message>());
      }

      /* job scheduling info */
      const uint32_t jid = job.get<JB_job_number>();
      for (ocs::tom::ConstElement<ocs::tom::MES> mes : sme.get<SME_message_list>()) {
         for (ocs::tom::ConstElement<ocs::tom::ULNG> mes_jid : mes.get<MES_job_number_list>()) {
            if (mes_jid.get<ULNG_value>() == jid) {
               print_sched_message(mes.get<MES_message>());
            }
         }
      }
   }
   DRETURN_VOID;
}
