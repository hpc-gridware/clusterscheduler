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
 * @brief JSON rendering of `qrstat`
 */

#include "ocs_QRStatViewJSON.h"

#include <format>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_advance_reservation.h"

#include "qrstat/ocs_QRStatViewJSON.h"

/** @brief Build the JSON view
 * @param parameter the call's parameters
 */
ocs::QRStatViewJSON::QRStatViewJSON(const QRStatParameter &parameter) : QRStatViewBase(parameter) {
};

void
ocs::QRStatViewJSON::report_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.indent(indent).append("{\n");

   indent++;
   out.indent(indent).append("\"$schema\": \"https://json-schema.org/draft/2020-12/schema\",\n");
   out.indent(indent)
      .append("\"$id\": \"https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/json-schemas/v9.2/ocs-qrstat-root.schema.json\",\n");

   out.indent(indent).append("\"ars\": [\n");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar) {
      out.append("\n");
   }
   // final close object
   indent--;
   out.indent(indent).append("]\n");
   indent--;
   out.indent(indent).append("}\n");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (first_ar) {
      first_ar = false;
   } else {
      out.append(",\n");
   }

   out.indent(indent).append("{\n");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("}");
   first_ar_attr = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_node_ulong(OutputBuffer &out, const char *name, const uint32_t value) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": ").format("{}", value);
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_node_duration(OutputBuffer &out, const char *name, const uint64_t value) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": ").format("{}", value / 1000000);
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_node_string(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": ").append(raw2quotedJSON(value != nullptr ? value : ""));
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_node_time(OutputBuffer &out, const char *name, uint64_t value) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": \"");
   show_ISO_8601_timestamp(out, value);
   out.append("\"");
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
ocs::QRStatViewJSON::report_ar_node_state(OutputBuffer &out, const char *name, uint32_t state) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": ")
      .append(raw2quotedJSON(ocs_ar_state_letter(static_cast<ar_state_t>(state))));
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_ar_node_boolean(OutputBuffer &out, const char *name, bool value) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": ").append(value ? "true" : "false");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_resource_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"resource_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_resource_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_resource = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_resource_list_node_str(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!first_resource) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_resource = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"value\": ").append(raw2quotedJSON(value)).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_resource_list_node_double(OutputBuffer &out, const char *name, const double value) {
   DENTER(TOP_LAYER);
   if (!first_resource) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_resource = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"value\": ").format("{:g}", value).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_resource_list_node_uint64(OutputBuffer &out, const char *name, const uint64_t value) {
   DENTER(TOP_LAYER);
   if (!first_resource) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_resource = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"value\": ").format("{}", value).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_resource_list_node_bool(OutputBuffer &out, const char *name, const bool value) {
   DENTER(TOP_LAYER);
   if (!first_resource) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_resource = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"value\": ").append(value ? "true" : "false").append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_exec_queue_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"exec_queue_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_exec_queue_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_queue = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_exec_queue_list_node(OutputBuffer &out, const char *name, uint32_t value) {
   DENTER(TOP_LAYER);
   if (!first_queue) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_queue = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"slots\": ").format("{}", value).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_exec_binding_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"exec_binding_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_exec_binding_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_binding = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_exec_binding_list_node(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!first_binding) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_binding = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"binding\": ").append(raw2quotedJSON(value)).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_granted_resource_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"granted_resource_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_granted_resource_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_granted_resource = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_granted_resource_list_node(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (!first_granted_resource) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_granted_resource = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"resource_map\": ").append(raw2quotedJSON(value)).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_granted_parallel_environment_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"granted_parallel_environment\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_granted_parallel_environment_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_binding = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_granted_parallel_environment_node(OutputBuffer &out, const char *name,
                                                              const char *slots_range) {
   DENTER(TOP_LAYER);
   if (!first_binding) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_binding = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"range\": ").append(raw2quotedJSON(slots_range)).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_mail_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"mail_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_mail_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_mail = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_mail_list_node(OutputBuffer &out, const char *name, const char *host) {
   DENTER(TOP_LAYER);
   if (!first_mail) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_mail = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"user\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"host\": ").append(raw2quotedJSON(host)).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_acl_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"acl_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_acl_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_acl = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_acl_list_node(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (!first_acl) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_acl = false;
   }
   out.indent(indent).append(raw2quotedJSON(name));
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_xacl_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (!first_ar_attr) {
      out.append(",\n");
   } else {
      first_ar_attr = false;
   }
   out.indent(indent).append("\"xacl_list\": [");
   indent++;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_xacl_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n");
   out.indent(indent).append("]");
   first_xacl = true;
   DRETURN_VOID;
}

void
ocs::QRStatViewJSON::report_xacl_list_node(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (!first_xacl) {
      out.append(",\n");
   } else {
      out.append("\n");
      first_xacl = false;
   }
   out.indent(indent).append(raw2quotedJSON(name));
   DRETURN_VOID;
}
