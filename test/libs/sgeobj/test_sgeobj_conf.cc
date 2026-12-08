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

#include "sgeobj/config.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_CF.h"
#include "sgeobj/tom/ocs_tom_CONF.h"
#include "tom/ocs_ElementCore.h"

#include "uti/ocs_ProgName.h"
#include "uti/sge.h"

#include "basis_types.h"

/**
 * @brief Build a CONF element holding the given entry names in the given order
 * @param names the entry names, ended by nullptr
 * @return the configuration
 */
static ocs::tom::ElementPtr<ocs::tom::CONF>
make_conf(const char *names[]) {
   auto conf = ocs::tom::ElementPtr<ocs::tom::CONF>::create();

   conf->set<CONF_name>(ocs::tom::Host(SGE_GLOBAL_NAME));
   for (int i = 0; names[i] != nullptr; i++) {
      ocs::tom::Element<ocs::tom::CF> ep = conf->emplace_back_in<CONF_entries, CF_name>(names[i]);
      ep.set<CF_value>("value");
   }

   return conf;
}

/**
 * @brief Compare the entry names of a configuration against the expected ones
 *
 * Prints both sequences if they differ.
 *
 * @param test the name of the test case, printed on failure
 * @param conf the configuration
 * @param expected the expected entry names, ended by nullptr
 * @return the number of errors found (0 or 1)
 */
static int
check_conf(const char *test, const ocs::tom::ConstElement<ocs::tom::CONF> conf, const char *expected[]) {
   ocs::tom::ConstList<ocs::tom::CF> entries = conf.get<CONF_entries>();
   ocs::tom::ConstElement<ocs::tom::CF> ep;
   int i = 0;

   for (ep = entries.front(); ep; ep = ep.next()) {
      if (expected[i] == nullptr || strcmp(ep.get<CF_name>(), expected[i]) != 0) {
         printf("FAILED: %s\n", test);
         printf("   got:     ");
         for (ep = entries.front(); ep; ep = ep.next()) {
            printf("%s ", ep.get<CF_name>());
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
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   std::vector<std::pair<std::string, std::string>> groups;
   const bool valid = parse_usage_patterns_value(&answer_list, value, groups);

   std::string got_groups;
   for (const std::pair<std::string, std::string> &group : groups) {
      if (!got_groups.empty()) {
         got_groups += ";";
      }
      got_groups += group.first + ":" + group.second;
   }
   const int errors = static_cast<int>(answer_list->size());

   int ret = 0;
   if (valid != expected_valid || got_groups != expected_groups || errors != expected_errors) {
      printf("FAILED: %s\n", test);
      printf("   got:      valid=%d groups=\"%s\" errors=%d\n", valid, got_groups.c_str(), errors);
      printf("   expected: valid=%d groups=\"%s\" errors=%d\n", expected_valid, expected_groups,
             expected_errors);
      answer_list_output(&answer_list);
      ret = 1;
   }
   answer_list.reset();

   return ret;
}

/**
 * @brief Check the normalized form of a rest of the line value
 *
 * @param[in] test name of the test case, printed on failure
 * @param[in] value the value as given
 * @param[in] expected the expected normalized value
 * @return the number of errors found (0 or 1)
 */
static int
check_normalize(const char *test, const char *value, const char *expected) {
   const std::string got = ocs_conf_normalize_rest_of_line(value);
   if (got != expected) {
      printf("FAILED: %s\n   got:      \"%s\"\n   expected: \"%s\"\n", test, got.c_str(), expected);
      return 1;
   }
   return 0;
}

/**
 * @brief Merge a global configuration with the given qmaster_params and execd_params
 * @param qmaster_params the value of qmaster_params
 * @param execd_params the value of execd_params
 * @return true if merge_configuration() succeeded
 */
static bool
merge_params(const char *qmaster_params, const char *execd_params) {
   auto conf = ocs::tom::ElementPtr<ocs::tom::CONF>::create();
   conf->set<CONF_name>(ocs::tom::Host(SGE_GLOBAL_NAME));
   ocs::tom::Element<ocs::tom::CF> ep = conf->emplace_back_in<CONF_entries, CF_name>("qmaster_params");
   ep.set<CF_value>(qmaster_params);
   ep = conf->emplace_back_in<CONF_entries, CF_name>("execd_params");
   ep.set<CF_value>(execd_params);

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   return merge_configuration(&answer_list, QMASTER, "/tmp", *conf, {}).first == 0;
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
      std::string (*get)();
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
      check((bare + " value, a longer key does not overwrite it").c_str(), merge_params("", set.c_str()) && get() == "1k");
      // a longer token first, so a bare key reading past its end would find its remains
      const std::string bare_after_long = bare + "_WITH_A_LONG_SUFFIX=garbage," + bare;
      check((bare + " bare key is empty").c_str(), merge_params("", bare_after_long.c_str()) && get().empty());
      check((bare + " empty value is empty").c_str(), merge_params("", (bare + "=").c_str()) && get().empty());
      check((bare + " is UNDEFINED when not set").c_str(), merge_params("", "") && get() == "UNDEFINED");
   }

   merge_params("", "");
   return ret;
}

/**
 * @brief Write a text into a temporary file and rewind it
 * @param content the text
 * @return the file, nullptr if it could not be created; the caller closes it
 */
static FILE *
file_with(const std::string &content) {
   FILE *fp = tmpfile();
   if (fp != nullptr) {
      if (fwrite(content.data(), 1, content.size(), fp) != content.size()) {
         fclose(fp);
         return nullptr;
      }
      rewind(fp);
   }
   return fp;
}

/**
 * @brief read_config_list() reads lines of any length and skips comments, empty lines and the indentation (CS-3409)
 * @return the number of failed checks
 */
static int
test_read_config_list() {
   int ret = 0;
   const auto check = [&ret](const char *label, const bool ok) {
      if (!ok) {
         printf("FAILED: read_config_list(): %s\n", label);
         ret++;
      }
   };

   // a value longer than the 10000 bytes the callers' buffers had, an indented comment, an empty line
   const std::string long_value(20000, 'v');
   FILE *fp = file_with("  # an indented comment is a comment\n\nname1 value1\n   name2 " + long_value +
                        "\n\"quoted name\" v3\n");
   check("the test file can be written", fp != nullptr);
   if (fp != nullptr) {
      auto [rc, config] = read_config_list(fp, nullptr, false, nullptr, 0);
      fclose(fp);
      check("a file with a long line is read", rc == 0 && config);
      if (config) {
         check("the comment and the empty line give no entry", config->size() == 3);
         const char *value = get_conf_value(nullptr, *config, "name1");
         check("name1 is value1", value != nullptr && strcmp(value, "value1") == 0);
         value = get_conf_value(nullptr, *config, "name2");
         check("the indented name2 has its value of 20000 characters in one piece",
               value != nullptr && long_value == value);
         value = get_conf_value(nullptr, *config, "quoted name");
         check("a quoted name is read", value != nullptr && strcmp(value, "v3") == 0);
      }
   }

   // with the delimiter '=' the indentation is no part of the name any more, as in the usage file of a job
   fp = file_with("  exit_status=7\nsignal=0\n");
   if (fp != nullptr) {
      auto [rc, config] = read_config_list(fp, nullptr, false, "=", 0);
      fclose(fp);
      const char *value = config ? get_conf_value(nullptr, *config, "exit_status") : nullptr;
      check("an indented name=value line is found by its name", rc == 0 && value != nullptr &&
            strcmp(value, "7") == 0);
   }

   // a sub-list in braces
   fp = file_with("outer {\n   inner 1\n}\nlast 2\n");
   if (fp != nullptr) {
      auto [rc, config] = read_config_list(fp, nullptr, true, nullptr, 0);
      fclose(fp);
      check("a sub-list and the entry after it are read", rc == 0 && config && config->size() == 2);
   }
   return ret;
}

/**
 * @brief Run the checks of the configuration ordering, the usage patterns and the rest of the line values
 * @param argc the number of arguments, unused
 * @param argv the arguments, unused
 * @return the number of failed checks
 */
int
main(int argc, char *argv[]) {
   int ret = 0;

   // CS-3252: the attributes that take the rest of the line, and their normalized form
   {
      if (!ocs_conf_is_rest_of_line("execd_params") || !ocs_conf_is_rest_of_line("prolog") ||
          !ocs_conf_is_rest_of_line("jsv_params") || ocs_conf_is_rest_of_line("binding_params") ||
          ocs_conf_is_rest_of_line("mailer") || ocs_conf_is_rest_of_line(nullptr)) {
         printf("FAILED: ocs_conf_is_rest_of_line() classifies an attribute wrongly\n");
         ret++;
      }
      ret += check_normalize("tab between two entries", "A=1\tB=2", "A=1 B=2");
      ret += check_normalize("tabs and blanks around", " \t A=1, B=2 \t\r\n", "A=1, B=2");
      ret += check_normalize("command with tab separated arguments", "/bin/touch\t/tmp/x", "/bin/touch /tmp/x");
      ret += check_normalize("newline and carriage return", "A=1\r\nB=2", "A=1  B=2");
      ret += check_normalize("unchanged value", "A=1 B=2", "A=1 B=2");
      ret += check_normalize("white space only", " \t \n", "");
      ret += check_normalize("empty", "", "");
   }

   // a configuration coming in in an arbitrary order is brought into the defined order
   {
      static const char *in[] = {"topology_file", "loglevel", "mailer", "execd_spool_dir", nullptr};
      static const char *out[] = {"execd_spool_dir", "mailer", "loglevel", "topology_file", nullptr};
      auto conf = make_conf(in);

      conf_sort_entries(*conf);
      ret += check_conf("arbitrary order is sorted", *conf, out);
      conf.reset();
   }

   // a configuration which is already sorted is left alone
   {
      static const char *in[] = {"execd_spool_dir", "mailer", "loglevel", "topology_file", nullptr};
      auto conf = make_conf(in);

      conf_sort_entries(*conf);
      ret += check_conf("sorted order is kept", *conf, in);
      conf.reset();
   }

   // entries which are not known are kept and appended at the end, in the incoming order
   {
      static const char *in[] = {"zzz_unknown", "loglevel", "aaa_unknown", "mailer", nullptr};
      static const char *out[] = {"mailer", "loglevel", "zzz_unknown", "aaa_unknown", nullptr};
      auto conf = make_conf(in);

      conf_sort_entries(*conf);
      ret += check_conf("unknown entries are appended", *conf, out);
      conf.reset();
   }

   // a name appearing more than once keeps all its occurrences, next to each other; a debug build refuses the
   // duplicate at the append (N-H-18), so the checks are suspended for this case
   {
      const ocs::tom::UniqueCheckSuspension suspension;
      static const char *in[] = {"loglevel", "mailer", "loglevel", nullptr};
      static const char *out[] = {"mailer", "loglevel", "loglevel", nullptr};
      auto conf = make_conf(in);

      conf_sort_entries(*conf);
      ret += check_conf("duplicate names are kept", *conf, out);
      conf.reset();
   }

   // entry names are matched case insensitively, just like in merge_configuration()
   {
      static const char *in[] = {"Topology_File", "MAILER", nullptr};
      static const char *out[] = {"MAILER", "Topology_File", nullptr};
      auto conf = make_conf(in);

      conf_sort_entries(*conf);
      ret += check_conf("names are matched case insensitively", *conf, out);
      conf.reset();
   }

   // a configuration without any entry does not cause any harm
   {
      static const char *in[] = {nullptr};
      auto conf = make_conf(in);

      conf_sort_entries(*conf);
      if (conf->get<CONF_entries>()) {
         printf("FAILED: empty configuration - entry list should still be empty\n");
         ret++;
      }
      conf.reset();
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

   // CS-3409: read_config_list() without a fixed-size line buffer
   ret += test_read_config_list();

   if (ret == 0) {
      printf("PASS: test solved!\n");
   } else {
      printf("FAILED: test NOT solved!\n");
   }

   return ret;
}
