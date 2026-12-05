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
 * @brief JSON rendering of `qhost`
 */

#include <ostream>
#include <iomanip>
#include <chrono>
#include <format>
#include <string>

#include "uti/sge_rmon_macros.h"

#include "ocs_QHostViewJSON.h"

void
ocs::QHostViewJSON::start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"$schema\": \"https://json-schema.org/draft/2020-12/schema\",\n").indent(indent)
      .append(R"("$id": "https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/json-schemas/v9.2/ocs-qhost-root.schema.json")");
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   // terminate resource list
   if (resource_list_open) {
      out.append("\n").indent(indent).append("]");
      resource_list_open = false;
   }

   // close job objects that are still open
   if (job_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      job_open = false;
   }

   // close job list
   if (job_list_open) {
      out.append("\n").indent(indent).append("]");
      job_list_open = false;
   }

   // close queue objects that are still open
   if (queue_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      queue_open = false;
   }

   // close queue list
   if (queue_list_open) {
      out.append("\n").indent(indent).append("]");
      queue_list_open = false;
   }

   // close host objects that are still open
   if (host_open) {
      indent--;
      out.append("\n").indent(indent).append("}");
      indent--;
      host_open = false;
   }

   // close host list
   if (host_list_open) {
      out.append("\n").indent(indent).append("]");
      host_list_open = false;
   }


   // final close object
   out.append("\n}\n");
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::host_start(OutputBuffer &out, const char* host_name) {
   DENTER(TOP_LAYER);
   bool first_host = false;

   // start the host list
   if (!host_list_open) {
      out.append(",\n").indent(indent).append("\"hosts\": [\n");
      host_list_open = true;
      first_host = true;
   }

   if (resource_list_open) {
      out.append("\n").indent(indent).append("]");
      resource_list_open = false;
   }

   // close job objects that are still open
   if (job_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      job_open = false;
   }

   // close job list
   if (job_list_open) {
      out.append("\n").indent(indent).append("]");
      job_list_open = false;
   }

   // close queue objects that are still open
   if (queue_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      queue_open = false;
   }

   // close queue list
   if (queue_list_open) {
      out.append("\n").indent(indent).append("]");
      queue_list_open = false;
   }

   // close host objects that are still open
   if (host_open) {
      indent--;
      out.append("\n").indent(indent).append("}");
      indent--;
      host_open = false;
   }

   // start a new host object
   indent++;
   if (!first_host) {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");
   host_open = true;

   // show the hostname as host attribute
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(host_name));
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::host_end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::host_value(OutputBuffer &out, const char *format_str, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ").append(raw2quotedJSON(value));
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::host_value(OutputBuffer &out, const char *format_str, const char* name, const uint64_t value) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ").format("{}", value);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::host_value(OutputBuffer &out, const char *format_str, const char* name, const double value) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ").format("{:g}", value);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::queue_start(OutputBuffer &out, const char *format_str, const char *qname) {
   DENTER(TOP_LAYER);
   bool first_queue = false;

   // terminate resource list
   if (resource_list_open) {
      out.append("\n").indent(indent).append("]");
      resource_list_open = false;
   }

   // start the queue list
   if (!queue_list_open) {
      out.append(",\n").indent(indent).append("\"queues\": [\n");
      queue_list_open = true;
      first_queue = true;
   }

   // close job objects that are still open
   if (job_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      job_open = false;
   }

   // close job list
   if (job_list_open) {
      out.append("\n").indent(indent).append("]");
      job_list_open = false;
   }

   // close queue that is still open
   if (queue_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      queue_open = false;
   }

   // open a new queue object
   indent++;
   if (!first_queue) {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");
   queue_open = true;

   // show the queue name as attribute
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(qname));
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::queue_end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::queue_value(OutputBuffer &out, const char* qname, const char *format_str, const char* name,
                                const char *value) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ").append(raw2quotedJSON(value));
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::queue_value(OutputBuffer &out, const char* qname, const char *format_str, const char* name,
                                const uint32_t value) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ").format("{}", value);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::job_start(OutputBuffer &out, const char *format_str, const uint32_t jid) {
   DENTER(TOP_LAYER);
   bool first_queue = false;

   // terminate resource list
   if (resource_list_open) {
      out.append("\n");
      out.indent(indent).append("]");
      resource_list_open = false;
   }

   // start the queue list
   if (!job_list_open) {
      out.append(",\n");
      out.indent(indent).append("\"jobs\": [\n");
      job_list_open = true;
      first_queue = true;
   }

   // close job that is still open
   if (job_open) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      indent--;
      job_open = false;
   }

   // open a new queue object
   indent++;
   if (!first_queue) {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");
   job_open = true;

   // show the jobs ID as attribute
   indent++;
   out.indent(indent).append("\"id\": ").format("{}", jid);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::job_end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                              const char *value) {
   DENTER(TOP_LAYER);
   if (name != nullptr && value != nullptr) {
      out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ").append(raw2quotedJSON(value));
   }
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                              const uint64_t value, const bool as_timestamp) {
   DENTER(TOP_LAYER);
   if (name != nullptr) {
      out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ");
      if (as_timestamp) {
         out.append("\"");
         show_ISO_8601_timestamp(out, value);
         out.append("\"");
      } else {
         out.format("{}", value);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Write a floating point value of a job as a member of the job object
 *
 * The value is written with the precision of the plain output: the format of the plain column is applied and
 * the padding is stripped, so the JSON output shows exactly the digits qhost shows (CS-913).
 *
 * @param out buffer to write to
 * @param jid the job id, unused
 * @param format_str the std::format specification of the plain column, or nullptr for full precision
 * @param name the member name; nothing is written for nullptr
 * @param value the value
 */
void
ocs::QHostViewJSON::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                              const double value) {
   DENTER(TOP_LAYER);
   if (name != nullptr) {
      out.append(",\n").indent(indent).append(raw2quotedJSON(name)).append(": ");
      if (format_str != nullptr) {
         out.append(format_plain_value(format_str, value));
      } else {
         out.format("{:g}", value);
      }
   }
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::resource_value(OutputBuffer &out, const char* dominance, const char* name, const char* value,
                                   const char *details, const bool as_string) {
   DENTER(TOP_LAYER);
   bool first_resource = false;

   // start the queue list
   if (!resource_list_open) {
      out.append(",\n").indent(indent).append("\"resources\": [\n");
      resource_list_open = true;
      first_resource = true;
   }

   // open a new queue object
   indent++;
   if (!first_resource) {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");

   // show the jobs ID as attribute
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name ? name : "")).append(",\n");
   if (as_string) {
      out.indent(indent).append("\"value\": ").append(raw2quotedJSON(value ? value : "")).append(",\n");
   } else {
      out.indent(indent).append("\"value\": ").append(value ? value : "0").append(",\n");
   }
   if (details != nullptr) {
      out.indent(indent).append("\"details\": ").append(raw2quotedJSON(details ? details : "")).append(",\n");
   }
   out.indent(indent).append("\"dominance\": ").append(raw2quotedJSON(dominance ? dominance : "")).append("\n");

   // close the resource
   indent--;
   out.indent(indent).append("}");
   indent--;
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::resource_value(OutputBuffer &out, const char* dominance, const char* name, const uint64_t value,
                                   const char *details, const bool as_string) {
   DENTER(TOP_LAYER);
   bool first_resource = false;

   // start the queue list
   if (!resource_list_open) {
      out.append(",\n").indent(indent).append("\"resources\": [\n");
      resource_list_open = true;
      first_resource = true;
   }

   // open a new queue object
   indent++;
   if (!first_resource) {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");

   // show the jobs ID as attribute
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   if (as_string) {
      out.indent(indent).append(R"("value": ")").format("{}", value).append("\",\n");
   } else {
      out.indent(indent).append("\"value\": ").format("{}", value).append(",\n");
   }
   if (details != nullptr) {
      out.indent(indent).append("\"details\": ").append(raw2quotedJSON(details)).append(",\n");
   }
   out.indent(indent).append("\"dominance\": ").append(raw2quotedJSON(dominance)).append("\n");

   // close the resource
   indent--;
   out.indent(indent).append("}");
   indent--;
   DRETURN_VOID;
}

void
ocs::QHostViewJSON::resource_value(OutputBuffer &out, const char* dominance, const char* name, const double value,
                                   const char *details, const bool as_string) {
   DENTER(TOP_LAYER);
   bool first_resource = false;

   // start the queue list
   if (!resource_list_open) {
      out.append(",\n").indent(indent).append("\"resources\": [\n");
      resource_list_open = true;
      first_resource = true;
   }

   // open a new queue object
   indent++;
   if (!first_resource) {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");

   // show the jobs ID as attribute
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   if (as_string) {
      out.indent(indent).append(R"("value": ")").format("{:g}", value).append("\",\n");
   } else {
      out.indent(indent).append("\"value\": ").format("{:g}", value).append(",\n");
   }
   if (details != nullptr) {
      out.indent(indent).append("\"details\": ").append(raw2quotedJSON(details)).append(",\n");
   }
   out.indent(indent).append("\"dominance\": ").append(raw2quotedJSON(dominance)).append("\n");

   // close the resource
   indent--;
   out.indent(indent).append("}");
   indent--;
   DRETURN_VOID;
}
