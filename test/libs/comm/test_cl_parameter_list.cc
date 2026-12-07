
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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Module test of the commlib name/value parameter list (CS-3262)
 *
 * Pins the behaviour of cl_parameter_list.cc before step 8b of the commlib redesign replaces its container
 * (since step 5c the elements hold std::string):
 *   - PARAM-01 append keeps the order and copies name and value, and a name appended twice is held twice;
 *   - PARAM-02 remove takes out the first element of a name and reports a missing name;
 *   - PARAM-03 the parameter string is "name=value" joined by ':', the empty string for an empty list;
 *   - PARAM-04 the rejected arguments, and the cleanup of a list that still holds parameters.
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "uti/sge_stdlib.h"

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_parameter_list.h"

#include "ocs_module_test.h"

namespace {

   /** @brief One expected list element, name and value */
   using Parameter = std::pair<std::string, std::string>;

   /**
    * @brief Whether the list holds exactly these parameters, in this order, in both directions
    * @param list_p the list
    * @param expected the parameters from first to last
    * @return true if count, forward walk and backward walk match
    */
   bool
   holds(cl_raw_list_t *list_p, const std::vector<Parameter> &expected) {
      if (cl_raw_list_get_elem_count(list_p) != expected.size()) {
         return false;
      }
      size_t i = 0;
      for (auto *elem = cl_parameter_list_get_first_elem(list_p); elem != nullptr;
           elem = cl_parameter_list_get_next_elem(elem)) {
         if (i >= expected.size() || elem->parameter != expected[i].first || elem->value != expected[i].second) {
            return false;
         }
         ++i;
      }
      if (i != expected.size()) {
         return false;
      }
      for (auto *elem = cl_parameter_list_get_least_elem(list_p); elem != nullptr;
           elem = cl_parameter_list_get_last_elem(elem)) {
         if (i == 0 || elem->parameter != expected[i - 1].first) {
            return false;
         }
         --i;
      }
      return i == 0;
   }

   /**
    * @brief The parameter string of a list
    * @param list_p the list
    * @param result receives the result code of cl_parameter_list_get_param_string()
    * @return the string, "<nullptr>" if none was handed out
    */
   std::string
   param_string(cl_raw_list_t *list_p, int &result) {
      char *text = nullptr;
      result = cl_parameter_list_get_param_string(list_p, &text, 1);
      std::string copy = text != nullptr ? text : "<nullptr>";
      sge_free(&text);
      return copy;
   }

   /**
    * @brief PARAM-01: append
    * @return nothing
    */
   void
   test_append() {
      cl_raw_list_t *list = nullptr;
      CHECK(1, "setup gives an empty list", cl_parameter_list_setup(&list, "parameter_list") == CL_RETVAL_OK &&
                                            holds(list, {}));
      std::string name = "param1";
      std::string value = "val1";
      CHECK(2, "three appends, with and without the list lock, keep the order",
            cl_parameter_list_append_parameter(list, name.c_str(), value.c_str(), 1) == CL_RETVAL_OK &&
            cl_parameter_list_append_parameter(list, "param2", "val2", 0) == CL_RETVAL_OK &&
            cl_parameter_list_append_parameter(list, "param3", "val3", 1) == CL_RETVAL_OK &&
            holds(list, {{"param1", "val1"}, {"param2", "val2"}, {"param3", "val3"}}));
      name = "changed";
      value = "changed";
      CHECK(3, "the list holds its own copies of name and value",
            holds(list, {{"param1", "val1"}, {"param2", "val2"}, {"param3", "val3"}}));
      CHECK(4, "a name appended again is held a second time, nothing is replaced",
            cl_parameter_list_append_parameter(list, "param1", "other", 1) == CL_RETVAL_OK &&
            holds(list, {{"param1", "val1"}, {"param2", "val2"}, {"param3", "val3"}, {"param1", "other"}}));
      CHECK(5, "an empty name and an empty value are accepted",
            cl_parameter_list_append_parameter(list, "", "", 1) == CL_RETVAL_OK &&
            cl_raw_list_get_elem_count(list) == 5 && cl_parameter_list_get_least_elem(list)->parameter.empty());
      cl_parameter_list_cleanup(&list);
   }

   /**
    * @brief PARAM-02: remove
    * @return nothing
    */
   void
   test_remove() {
      cl_raw_list_t *list = nullptr;
      cl_parameter_list_setup(&list, "parameter_list");
      cl_parameter_list_append_parameter(list, "param1", "val1", 1);
      cl_parameter_list_append_parameter(list, "param2", "val2", 1);
      cl_parameter_list_append_parameter(list, "param3", "val3", 1);
      cl_parameter_list_append_parameter(list, "param2", "again", 1);

      CHECK(11, "removing a name takes out its first element only",
            cl_parameter_list_remove_parameter(list, "param2", 1) == CL_RETVAL_OK &&
            holds(list, {{"param1", "val1"}, {"param3", "val3"}, {"param2", "again"}}));
      CHECK(12, "removing it again takes out the second element",
            cl_parameter_list_remove_parameter(list, "param2", 0) == CL_RETVAL_OK &&
            holds(list, {{"param1", "val1"}, {"param3", "val3"}}));
      CHECK(13, "removing a name the list does not hold is CL_RETVAL_UNKNOWN_PARAMETER and changes nothing",
            cl_parameter_list_remove_parameter(list, "param2", 1) == CL_RETVAL_UNKNOWN_PARAMETER &&
            holds(list, {{"param1", "val1"}, {"param3", "val3"}}));
      CHECK(14, "names are compared exactly, a prefix does not match",
            cl_parameter_list_remove_parameter(list, "param", 1) == CL_RETVAL_UNKNOWN_PARAMETER &&
            cl_parameter_list_remove_parameter(list, "PARAM1", 1) == CL_RETVAL_UNKNOWN_PARAMETER);
      CHECK(15, "removing the first and the last element empties the list",
            cl_parameter_list_remove_parameter(list, "param1", 1) == CL_RETVAL_OK &&
            cl_parameter_list_remove_parameter(list, "param3", 1) == CL_RETVAL_OK && holds(list, {}) &&
            cl_parameter_list_get_first_elem(list) == nullptr && cl_parameter_list_get_least_elem(list) == nullptr);
      cl_parameter_list_cleanup(&list);
   }

   /**
    * @brief PARAM-03: the parameter string
    * @return nothing
    */
   void
   test_param_string() {
      cl_raw_list_t *list = nullptr;
      cl_parameter_list_setup(&list, "parameter_list");
      int result = CL_RETVAL_UNKNOWN;

      std::string text = param_string(list, result);
      CHECK(21, "an empty list gives the empty string", result == CL_RETVAL_OK && text.empty());
      cl_parameter_list_append_parameter(list, "param1", "val1", 1);
      text = param_string(list, result);
      CHECK(22, "one parameter gives \"param1=val1\"", result == CL_RETVAL_OK && text == "param1=val1");
      cl_parameter_list_append_parameter(list, "param2", "", 1);
      cl_parameter_list_append_parameter(list, "param3", "val3", 1);
      text = param_string(list, result);
      CHECK(23, "parameters are joined by ':' in list order, an empty value stays empty",
            result == CL_RETVAL_OK && text == "param1=val1:param2=:param3=val3");
      cl_parameter_list_remove_parameter(list, "param2", 1);
      text = param_string(list, result);
      CHECK(24, "a removed parameter is gone from the string",
            result == CL_RETVAL_OK && text == "param1=val1:param3=val3");

      char preset[] = "preset";
      char *set = preset;
      CHECK(25, "an output pointer that is already set is CL_RETVAL_PARAMS and is left alone",
            cl_parameter_list_get_param_string(list, &set, 1) == CL_RETVAL_PARAMS && set == preset);
      CHECK(26, "a missing list or output pointer is CL_RETVAL_PARAMS",
            cl_parameter_list_get_param_string(nullptr, &set, 1) == CL_RETVAL_PARAMS &&
            cl_parameter_list_get_param_string(list, nullptr, 1) == CL_RETVAL_PARAMS);
      cl_parameter_list_cleanup(&list);
   }

   /**
    * @brief PARAM-04: rejected arguments and the cleanup
    * @return nothing
    */
   void
   test_arguments_and_cleanup() {
      cl_raw_list_t *list = nullptr;
      cl_parameter_list_setup(&list, "parameter_list");
      cl_parameter_list_append_parameter(list, "param1", "val1", 1);
      CHECK(31, "append with a nullptr list, name or value is CL_RETVAL_PARAMS and appends nothing",
            cl_parameter_list_append_parameter(nullptr, "p", "v", 1) == CL_RETVAL_PARAMS &&
            cl_parameter_list_append_parameter(list, nullptr, "v", 1) == CL_RETVAL_PARAMS &&
            cl_parameter_list_append_parameter(list, "p", nullptr, 1) == CL_RETVAL_PARAMS &&
            holds(list, {{"param1", "val1"}}));
      CHECK(32, "remove with a nullptr list or name is CL_RETVAL_PARAMS",
            cl_parameter_list_remove_parameter(nullptr, "param1", 1) == CL_RETVAL_PARAMS &&
            cl_parameter_list_remove_parameter(list, nullptr, 1) == CL_RETVAL_PARAMS &&
            holds(list, {{"param1", "val1"}}));
      cl_raw_list_t *kept = list;
      CHECK(33, "setup into a pointer that is already set is CL_RETVAL_PARAMS and keeps the list",
            cl_parameter_list_setup(&list, "other") == CL_RETVAL_PARAMS && list == kept);
      CHECK(34, "cleanup frees a list that still holds parameters",
            cl_parameter_list_cleanup(&list) == CL_RETVAL_OK && list == nullptr);
      CHECK(35, "cleanup of a nullptr list is CL_RETVAL_PARAMS",
            cl_parameter_list_cleanup(&list) == CL_RETVAL_PARAMS &&
            cl_parameter_list_cleanup(nullptr) == CL_RETVAL_PARAMS);
      CHECK(36, "element navigation from nullptr gives nullptr",
            cl_parameter_list_get_next_elem(nullptr) == nullptr &&
            cl_parameter_list_get_last_elem(nullptr) == nullptr &&
            cl_parameter_list_get_first_elem(nullptr) == nullptr);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"PARAM-01", "parameter list append (CS-3262)",
       "cl_parameter_list_append_parameter() appends a copy of name and value at the end and never replaces an "
       "element of the same name",
       {"append three parameters", "change the caller's strings", "append a name again", "append empty strings"},
       "the list holds the copies in append order, the repeated name twice",
       {}, {1, 2, 3, 4, 5}, test_append},
      {"PARAM-02", "parameter list remove (CS-3262)",
       "cl_parameter_list_remove_parameter() removes the first element whose name matches exactly",
       {"fill the list with a name twice", "remove it twice, then a missing name and near misses",
        "remove the rest"},
       "one element per removal, CL_RETVAL_UNKNOWN_PARAMETER for a name not held, the list ends empty",
       {}, {11, 12, 13, 14, 15}, test_remove},
      {"PARAM-03", "parameter string (CS-3262)",
       "cl_parameter_list_get_param_string() hands out the list as name=value pairs joined by ':'",
       {"take the string of an empty list, of one, three and two parameters",
        "pass a set output pointer and nullptr arguments"},
       "the strings are exact, the bad arguments are CL_RETVAL_PARAMS and leave the output pointer alone",
       {}, {21, 22, 23, 24, 25, 26}, test_param_string},
      {"PARAM-04", "parameter list arguments and cleanup (CS-3262)",
       "the parameter list refuses nullptr arguments and a set list pointer, and its cleanup frees a list that still "
       "holds parameters",
       {"append and remove with nullptr arguments", "set up into a set pointer", "clean up the non-empty list twice"},
       "the bad arguments are CL_RETVAL_PARAMS and change nothing, the first cleanup succeeds, the second is "
       "CL_RETVAL_PARAMS",
       {}, {31, 32, 33, 34, 35, 36}, test_arguments_and_cleanup},
   });
}
