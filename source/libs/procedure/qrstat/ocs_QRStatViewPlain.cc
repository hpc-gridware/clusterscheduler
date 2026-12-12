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
 * @brief Plain text rendering of `qrstat`
 */

#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_FormatText.h"

#include "sgeobj/sge_advance_reservation.h"

#include "qrstat/ocs_QRStatViewPlain.h"

#include <format>
#include <string>

/** @brief Build the plain text view
 * @param parameter the call's parameters
 */
ocs::QRStatViewPlain::QRStatViewPlain(const QRStatParameter &parameter) : QRStatViewBase(parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
};

void
ocs::QRStatViewPlain::report_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_ar_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);

   if (!show_summary) {
      out.append(80, '-').append('\n');
   } else if (!header_printed) {
      // the header is written in place; its length gives the length of the line of dashes below it
      const size_t header_start = out.size();
      out.format("{:<9.9} ", ocs::ascii_width("ar-id"))
         .format("{:<10.10} ", ocs::ascii_width("name"))
         .format("{:<12.12} ", ocs::ascii_width("owner"))
         .format("{:<5.5} ", ocs::ascii_width("state"))
         .format("{:<19.19} ", ocs::ascii_width("start-at"))
         .format("{:<19.19} ", ocs::ascii_width("end-at"))
         .format("{:<12.12}", ocs::ascii_width("duration"));

      const size_t length = out.size() - header_start;
      out.append("\n").append(length, '-').append("\n");

      header_printed = true;
   }

   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_ar_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_ar_node_ulong(OutputBuffer &out, const char *name, uint32_t value) {
   DENTER(TOP_LAYER);
   if (show_summary) {
      out.format("{:9} ", value);
   } else {
      out.format("{:<30.30} ", ocs::ascii_width(name)).format("{}", value).append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_ar_node_duration(OutputBuffer &out, const char *name, uint64_t value) {
   DENTER(TOP_LAYER);
   const uint32_t value32 = sge_gmt64_to_gmt32(value);

   const int days    = value32 / 86400;
   const int hours   = (value32 / 3600) % 24;
   const int minutes = (value32 / 60) % 60;
   const int seconds = value32 % 60;

   if (!show_summary) {
      out.format("{:<30} ", ocs::ascii_width(name ? name : ""));
   }
   if (days > 0) {
      out.format("{}:{:02}:{:02}:{:02}", days, hours, minutes, seconds);
   } else {
      out.format("{:02}:{:02}:{:02}", hours, minutes, seconds);
   }
   if (!show_summary) {
      out.append("\n");
   }

   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_ar_node_string(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);

   if (value == nullptr) {
      value = "";
   }
   if (show_summary) {
      if (strcmp("owner", name) == 0) {
         out.format("{:<12.12} ", ocs::ascii_width(value));
      } else if (strcmp("name", name) == 0) {
         out.format("{:<10.10} ", ocs::ascii_width(value));
      } else if (strcmp("message", name) == 0) {
         out.append("\n       ").append(value);
      }
   } else {
      out.format("{:<30.30} ", ocs::ascii_width(name)).append(value).append("\n");
   }
   DRETURN_VOID;
}

/** @brief Write a time attribute of an advance reservation as plain text
 *
 * In the summary only the start and the end time are printed, as a column without microseconds; otherwise every
 * time attribute is printed as a line of its own.
 *
 * @param out buffer to write to
 * @param name the name of the attribute
 * @param value the time in microseconds since the epoch
 * @return nothing
 */
void
ocs::QRStatViewPlain::report_ar_node_time(OutputBuffer &out, const char *name, uint64_t value) {
   DENTER(TOP_LAYER);
   if (show_summary) {
      if (strcmp("start_time", name) == 0 || strcmp("end_time", name) == 0) {
         out.format("{:<19.19} ", ocs::ascii_width(ocs_ctime64_short(value)));
      }
   } else {
      out.format("{:<30.30} ", ocs::ascii_width(name)).append(ocs_ctime64(value)).append("\n");
   }
   DRETURN_VOID;
}

/**
 * @brief Report the state of an advance reservation as its letter
 *
 * @param out buffer to write to
 * @param name the name of the attribute
 * @param state the AR state (`ar_state_t`)
 * @return nothing
 */
void
ocs::QRStatViewPlain::report_ar_node_state(OutputBuffer &out, const char *name, uint32_t state) {
   DENTER(TOP_LAYER);
   const char *state_letter = ocs_ar_state_letter(static_cast<ar_state_t>(state));
   if (show_summary) {
      out.format("{:<5.5} ", ocs::ascii_width(state_letter));
   } else {
      out.format("{:<30.30} ", ocs::ascii_width(name)).append(state_letter).append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_resource_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("resource_list"));
      first_resource = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_resource_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_resource_list_node_str(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_resource ? "" : ",").append(name).append("=").append(value);
      if (first_resource) {
         first_resource = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_resource_list_node_double(OutputBuffer &out, const char *name, const double value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_resource ? "" : ",").append(name).append("=").format("{:g}", value);
      if (first_resource) {
         first_resource = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_resource_list_node_uint64(OutputBuffer &out, const char *name, const uint64_t value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_resource ? "" : ",").append(name).append("=").format("{}", value);
      if (first_resource) {
         first_resource = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_resource_list_node_bool(OutputBuffer &out, const char *name, const bool value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_resource ? "" : ",").append(name).append("=").format("{}", static_cast<int>(value));
      if (first_resource) {
         first_resource = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_ar_node_boolean(OutputBuffer &out, const char *name, const bool value) {
   DENTER(TOP_LAYER);
   const char* chvalue = value ? "true" : "false";

   if (show_summary) {
      out.append("       ").append(chvalue);
   } else {
      out.format("{:<30.30} ", ocs::ascii_width(name)).append(chvalue).append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_exec_queue_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("exec_queue_list"));
      first_exec_queue = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_exec_queue_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_exec_queue_list_node(OutputBuffer &out, const char *name, uint32_t value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_exec_queue ? "" : ",").append(name).append("=").format("{}", value);
      if (first_exec_queue) {
         first_exec_queue = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_exec_binding_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("exec_binding_list"));
      first_exec_queue = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_exec_binding_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_exec_binding_list_node(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_exec_queue ? "" : ", ").append(name).append("=").append(value);
      if (first_exec_queue) {
         first_exec_queue = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_granted_resource_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      first_granted_resource = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_granted_resource_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary && !first_granted_resource) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_granted_resource_list_node(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      // the label on the first line only, the rest indented to the same column
      if (first_granted_resource) {
         out.format("{:<30.30} ", ocs::ascii_width("granted_resources_list"));
         first_granted_resource = false;
      } else {
         out.append("\n").format("{:<30.30} ", ocs::ascii_width(""));
      }
      out.append(name).append(": ").append(value);
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_granted_parallel_environment_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("granted_parallel_environment"));
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_granted_parallel_environment_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_granted_parallel_environment_node(OutputBuffer &out, const char *name,
                                                               const char *slots_range) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(name).append(" slots ").append(slots_range);
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_mail_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("mail_list"));
      first_mail = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_mail_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_mail_list_node(OutputBuffer &out, const char *name, const char *host) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_mail ? "" : ",").append(name ? name : "").append("@").append(host ? host : "");
      if (first_mail) {
         first_mail = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_acl_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("acl_list"));
      first_acl = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_acl_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_acl_list_node(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_acl ? "" : ",").append(name);
      if (first_acl) {
         first_acl = false;
      }
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_xacl_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.format("{:<30.30} ", ocs::ascii_width("xacl_list"));
      first_xacl = true;
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_xacl_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void
ocs::QRStatViewPlain::report_xacl_list_node(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (!show_summary) {
      out.append(first_xacl ? "" : ",").append(name);
      if (first_xacl) {
         first_xacl = false;
      }
   }
   DRETURN_VOID;
}
