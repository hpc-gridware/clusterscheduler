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

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "cull/cull.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/cull/sge_all_listsL.h"

#include "uti/sge.h"
#include "uti/sge_component.h"
#include "uti/sge_stdlib.h"

#include "basis_types.h"

/**
 * Builds a CONF_Type element holding the given entry names in the given order.
 */
static lListElem *
make_conf(const char *names[]) {
   lListElem *conf = lCreateElem(CONF_Type);

   lSetHost(conf, CONF_name, SGE_GLOBAL_NAME);
   for (int i = 0; names[i] != nullptr; i++) {
      lListElem *ep = lAddSubStr(conf, CF_name, names[i], CONF_entries, CF_Type);
      lSetString(ep, CF_value, "value");
   }

   return conf;
}

/**
 * Compares the entry names of a configuration against the expected ones and prints
 * both sequences if they differ. Returns the number of errors found.
 */
static int
check_conf(const char *test, lListElem *conf, const char *expected[]) {
   const lList *entries = lGetList(conf, CONF_entries);
   const lListElem *ep;
   int i = 0;

   for_each_ep(ep, entries) {
      if (expected[i] == nullptr || strcmp(lGetString(ep, CF_name), expected[i]) != 0) {
         printf("FAILED: %s\n", test);
         printf("   got:     ");
         for_each_ep(ep, entries) {
            printf("%s ", lGetString(ep, CF_name));
         }
         printf("\n   expected:");
         for (int j = 0; expected[j] != nullptr; j++) {
            printf("%s ", expected[j]);
         }
         printf("\n");
         return 1;
      }
      i++;
   }

   if (expected[i] != nullptr) {
      printf("FAILED: %s - configuration is missing entries, starting at %s\n", test, expected[i]);
      return 1;
   }

   return 0;
}

/**
 * @brief Parse a usage_patterns value and compare the outcome against the expected one.
 *
 * @param[in] test name of the test case, printed on failure
 * @param[in] value the usage_patterns value to parse
 * @param[in] expected_valid expected return value of parse_usage_patterns_value()
 * @param[in] expected_groups expected groups, written as name:expression;... ("" for none)
 * @param[in] expected_errors expected number of error messages in the answer list
 * @return the number of errors found (0 or 1)
 */
static int
check_usage_patterns(const char *test, const char *value, bool expected_valid,
                     const char *expected_groups, int expected_errors) {
   lList *answer_list = nullptr;
   std::vector<std::pair<std::string, std::string>> groups;
   const bool valid = parse_usage_patterns_value(&answer_list, value, groups);

   std::string got_groups;
   for (const std::pair<std::string, std::string> &group : groups) {
      if (!got_groups.empty()) {
         got_groups += ";";
      }
      got_groups += group.first + ":" + group.second;
   }
   const int errors = static_cast<int>(lGetNumberOfElem(answer_list));

   int ret = 0;
   if (valid != expected_valid || got_groups != expected_groups || errors != expected_errors) {
      printf("FAILED: %s\n", test);
      printf("   got:      valid=%d groups=\"%s\" errors=%d\n", valid, got_groups.c_str(), errors);
      printf("   expected: valid=%d groups=\"%s\" errors=%d\n", expected_valid, expected_groups,
             expected_errors);
      answer_list_output(&answer_list);
      ret = 1;
   }
   lFreeList(&answer_list);

   return ret;
}

/**
 * @brief Merge a global configuration with the given qmaster_params and execd_params
 * @param qmaster_params the value of qmaster_params
 * @param execd_params the value of execd_params
 * @return true if merge_configuration() succeeded
 */
static bool
merge_params(const char *qmaster_params, const char *execd_params) {
   lListElem *conf = lCreateElem(CONF_Type);
   lSetHost(conf, CONF_name, SGE_GLOBAL_NAME);
   lListElem *ep = lAddSubStr(conf, CF_name, "qmaster_params", CONF_entries, CF_Type);
   lSetString(ep, CF_value, qmaster_params);
   ep = lAddSubStr(conf, CF_name, "execd_params", CONF_entries, CF_Type);
   lSetString(ep, CF_value, execd_params);

   lList *answer_list = nullptr;
   lList *merged = nullptr;
   const bool ok = merge_configuration(&answer_list, QMASTER, "/tmp", conf, nullptr, &merged) == 0;
   lFreeList(&merged);
   lFreeList(&answer_list);
   lFreeElem(&conf);
   return ok;
}

/**
 * @brief Return a resource limit of execd_params as text
 * @param get the getter of the limit, it returns a copy that the caller frees
 * @return the text of the limit
 */
static std::string
get_limit(void (*get)(char **)) {
   char *value = nullptr;
   get(&value);
   std::string ret = value != nullptr ? value : "<null>";
   sge_free(&value);
   return ret;
}

/**
 * @brief The 14 prefix keys of qmaster_params and execd_params match as whole words only (CS-3408)
 *
 * For every key: a value is taken, the bare key and the key with an empty value give the empty value, and a
 * longer key with the same prefix that follows does not overwrite the value.
 *
 * @return the number of errors found
 */
static int
test_prefix_keys() {
   int ret = 0;
   const auto check = [&ret](const char *test, const bool ok) {
      if (!ok) {
         printf("FAILED: %s\n", test);
         ret++;
      }
   };

   // integer keys: the value, then the bare key and the empty value, which give 0
   struct IntKey {
      const char *key;
      long (*get)();
   };
   const IntKey int_keys[] = {
      {"MAX_DYN_EC", [] { return static_cast<long>(mconf_get_max_dynamic_event_clients()); }},
      {"SCHEDULER_TIMEOUT", [] { return static_cast<long>(mconf_get_scheduler_timeout()); }},
      {"PTF_MAX_PRIORITY", mconf_get_ptf_max_priority},
      {"PTF_MIN_PRIORITY", mconf_get_ptf_min_priority},
   };
   for (const auto &[key, get] : int_keys) {
      const bool qmaster = strncmp(key, "PTF_", 4) != 0;
      const std::string set = std::string(key) + "=7," + key + "X=9";
      const std::string bare = key;
      // a longer token first, so a bare key reading past its end would find its remains
      const std::string bare_after_long = bare + "_WITH_A_LONG_SUFFIX=9999," + bare;
      const std::string empty = std::string(key) + "=";
      const auto merge = [qmaster](const std::string &params) {
         return qmaster ? merge_params(params.c_str(), "") : merge_params("", params.c_str());
      };
      check((bare + " value, a longer key does not overwrite it").c_str(), merge(set) && get() == 7);
      check((bare + " bare key is 0").c_str(), merge(bare_after_long) && get() == 0);
      check((bare + " empty value is 0").c_str(), merge(empty) && get() == 0);
   }

   check("KEEP_ACTIVE value, a longer key does not overwrite it",
         merge_params("", "KEEP_ACTIVE=true,KEEP_ACTIVEX=error") && mconf_get_keep_active() == KEEP_ACTIVE_TRUE);
   check("KEEP_ACTIVE bare key is false", merge_params("", "KEEP_ACTIVE_WITH_A_LONG_SUFFIX=true,KEEP_ACTIVE") &&
                                          mconf_get_keep_active() == KEEP_ACTIVE_FALSE);
   check("KEEP_ACTIVE empty value is false",
         merge_params("", "KEEP_ACTIVE=") && mconf_get_keep_active() == KEEP_ACTIVE_FALSE);

   check("USAGE_COLLECTION value, a longer key does not overwrite it",
         merge_params("", "USAGE_COLLECTION=PDC,USAGE_COLLECTIONX=HYBRID") &&
         mconf_get_usage_collection() == USAGE_COLLECTION_PDC);
   check("USAGE_COLLECTION bare key is none",
         merge_params("", "USAGE_COLLECTION_WITH_A_LONG_SUFFIX=PDC,USAGE_COLLECTION") &&
         mconf_get_usage_collection() == USAGE_COLLECTION_NONE);
   check("USAGE_COLLECTION empty value is none",
         merge_params("", "USAGE_COLLECTION=") && mconf_get_usage_collection() == USAGE_COLLECTION_NONE);

   // resource limit keys: the value as text, the bare key and the empty value give an empty text
   struct LimitKey {
      const char *key;
      void (*get)(char **);
   };
   const LimitKey limit_keys[] = {
      {"S_DESCRIPTORS", mconf_get_s_descriptors}, {"H_DESCRIPTORS", mconf_get_h_descriptors},
      {"S_MAXPROC", mconf_get_s_maxproc}, {"H_MAXPROC", mconf_get_h_maxproc},
      {"S_MEMORYLOCKED", mconf_get_s_memorylocked}, {"H_MEMORYLOCKED", mconf_get_h_memorylocked},
      {"S_LOCKS", mconf_get_s_locks}, {"H_LOCKS", mconf_get_h_locks},
   };
   for (const auto &[key, get] : limit_keys) {
      const std::string bare = key;
      const std::string set = bare + "=1k," + bare + "X=2k";
      check((bare + " value, a longer key does not overwrite it").c_str(),
            merge_params("", set.c_str()) && get_limit(get) == "1k");
      // a longer token first, so a bare key reading past its end would find its remains
      const std::string bare_after_long = bare + "_WITH_A_LONG_SUFFIX=garbage," + bare;
      check((bare + " bare key is empty").c_str(),
            merge_params("", bare_after_long.c_str()) && get_limit(get).empty());
      check((bare + " empty value is empty").c_str(),
            merge_params("", (bare + "=").c_str()) && get_limit(get).empty());
      check((bare + " is UNDEFINED when not set").c_str(),
            merge_params("", "") && get_limit(get) == "UNDEFINED");
   }

   merge_params("", "");
   return ret;
}

int
main(int argc, char *argv[]) {
   int ret = 0;

   // a configuration coming in in an arbitrary order is brought into the defined order
   {
      static const char *in[] = {"topology_file", "loglevel", "mailer", "execd_spool_dir", nullptr};
      static const char *out[] = {"execd_spool_dir", "mailer", "loglevel", "topology_file", nullptr};
      lListElem *conf = make_conf(in);

      conf_sort_entries(conf);
      ret += check_conf("arbitrary order is sorted", conf, out);
      lFreeElem(&conf);
   }

   // a configuration which is already sorted is left alone
   {
      static const char *in[] = {"execd_spool_dir", "mailer", "loglevel", "topology_file", nullptr};
      lListElem *conf = make_conf(in);

      conf_sort_entries(conf);
      ret += check_conf("sorted order is kept", conf, in);
      lFreeElem(&conf);
   }

   // entries which are not known are kept and appended at the end, in the incoming order
   {
      static const char *in[] = {"zzz_unknown", "loglevel", "aaa_unknown", "mailer", nullptr};
      static const char *out[] = {"mailer", "loglevel", "zzz_unknown", "aaa_unknown", nullptr};
      lListElem *conf = make_conf(in);

      conf_sort_entries(conf);
      ret += check_conf("unknown entries are appended", conf, out);
      lFreeElem(&conf);
   }

   // a name appearing more than once keeps all its occurrences, next to each other
   {
      static const char *in[] = {"loglevel", "mailer", "loglevel", nullptr};
      static const char *out[] = {"mailer", "loglevel", "loglevel", nullptr};
      lListElem *conf = make_conf(in);

      conf_sort_entries(conf);
      ret += check_conf("duplicate names are kept", conf, out);
      lFreeElem(&conf);
   }

   // entry names are matched case insensitively, just like in merge_configuration()
   {
      static const char *in[] = {"Topology_File", "MAILER", nullptr};
      static const char *out[] = {"MAILER", "Topology_File", nullptr};
      lListElem *conf = make_conf(in);

      conf_sort_entries(conf);
      ret += check_conf("names are matched case insensitively", conf, out);
      lFreeElem(&conf);
   }

   // a configuration without any entry does not cause any harm
   {
      static const char *in[] = {nullptr};
      lListElem *conf = make_conf(in);

      conf_sort_entries(conf);
      if (lGetList(conf, CONF_entries) != nullptr) {
         printf("FAILED: empty configuration - entry list should still be empty\n");
         ret++;
      }
      lFreeElem(&conf);
   }

   // usage_patterns: valid groups are returned in configuration order
   ret += check_usage_patterns("usage_patterns valid", "agent:agent_*|tok*;gpu:nvidia*", true,
                               "agent:agent_*|tok*;gpu:nvidia*", 0);
   ret += check_usage_patterns("usage_patterns nullptr", nullptr, true, "", 0);
   ret += check_usage_patterns("usage_patterns empty", "", true, "", 0);
   ret += check_usage_patterns("usage_patterns empty entries", ";gpu:nvidia*;;", true, "gpu:nvidia*", 0);
   ret += check_usage_patterns("usage_patterns names which only contain a reserved name",
                               "rusage_x:a*;my_usage:b*;eusage2:c*", true,
                               "rusage_x:a*;my_usage:b*;eusage2:c*", 0);

   // usage_patterns: reserved group names are rejected, also in other case, the rest is kept
   ret += check_usage_patterns("usage_patterns reserved names",
                               "agent:agent_*;usage:usg_*;rusage:rus_*;eusage:eus_*;gpu:nvidia*", false,
                               "agent:agent_*;gpu:nvidia*", 3);
   ret += check_usage_patterns("usage_patterns reserved names in other case", "RUsage:a*;EUSAGE:b*;Usage:c*",
                               false, "", 3);

   // usage_patterns: a group name given twice is rejected, the first group is kept
   ret += check_usage_patterns("usage_patterns duplicate name", "gpu:nvidia*;gpu:amd*", false,
                               "gpu:nvidia*", 1);
   ret += check_usage_patterns("usage_patterns duplicate name in other case", "gpu:nvidia*;GPU:amd*", false,
                               "gpu:nvidia*", 1);

   // usage_patterns: entries which are not name:expression are rejected
   ret += check_usage_patterns("usage_patterns syntax", "gpu;:nvidia*;gpu:;agent:agent_*", false,
                               "agent:agent_*", 3);

   // CS-3408: prefix keys of qmaster_params and execd_params
   ret += test_prefix_keys();

   if (ret == 0) {
      printf("PASS: test solved!\n");
   } else {
      printf("FAILED: test NOT solved!\n");
   }

   return ret;
}
