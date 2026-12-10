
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
 * Since step 8c of the commlib redesign the parameter list is an ocs::comm::ParameterList on a std::vector,
 * reached through the cl_com_*_parameter_list_* functions:
 *   - PARAM-01 set keeps the order the names were first set in, copies name and value, and replaces the value
 *     of a name that is set already;
 *   - PARAM-02 remove takes out the pair of a name and reports a missing name;
 *   - PARAM-03 the parameter string is "name=value" joined by ':', the empty string for an empty list;
 *   - PARAM-04 the cl_com_* functions on top of it: results, rejected arguments, and the list only existing
 *     between cl_com_setup_commlib() and cl_com_cleanup_commlib();
 *   - PARAM-05 cl_com_update_parameter_list() takes gdi_timeout, gdi_retries and cl_ping out of qmaster_params.
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "uti/sge_stdlib.h"

#include "comm/cl_commlib.h"
#include "comm/lists/ocs_ParameterList.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief PARAM-01: set and get
    * @return nothing
    */
   void
   test_set() {
      ocs::comm::ParameterList list;
      CHECK(1, "a new list is empty and knows no name", list.empty() && list.size() == 0 && !list.get("param1"));
      std::string name = "param1";
      std::string value = "val1";
      const bool appended = list.set(name, value) && list.set("param2", "val2") && list.set("param3", "val3");
      CHECK(2, "three new names are appended in order",
            appended && list.size() == 3 && list.to_string() == "param1=val1:param2=val2:param3=val3");
      name = "changed";
      value = "changed";
      CHECK(3, "the list holds its own copies of name and value",
            list.get("param1") == std::string("val1") && !list.get("changed"));
      CHECK(4, "setting a name again replaces its value in place and appends nothing",
            !list.set("param1", "other") && list.size() == 3 &&
            list.to_string() == "param1=other:param2=val2:param3=val3");
      CHECK(5, "an empty name and an empty value are accepted",
            list.set("", "") && list.size() == 4 && list.get("") == std::string());
      CHECK(6, "names are compared exactly, a prefix or another case does not match",
            !list.get("param") && !list.get("PARAM1") && !list.get("param1 "));
   }

   /**
    * @brief PARAM-02: remove
    * @return nothing
    */
   void
   test_remove() {
      ocs::comm::ParameterList list;
      list.set("param1", "val1");
      list.set("param2", "val2");
      list.set("param3", "val3");

      CHECK(11, "removing a name takes out its pair and keeps the order of the rest",
            list.remove("param2") && list.size() == 2 && list.to_string() == "param1=val1:param3=val3");
      CHECK(12, "removing a name the list does not hold reports it and changes nothing",
            !list.remove("param2") && !list.remove("param") && !list.remove("PARAM1") && list.size() == 2);
      CHECK(13, "a removed name set again is appended at the end",
            list.set("param2", "again") && list.to_string() == "param1=val1:param3=val3:param2=again");
      CHECK(14, "removing every name empties the list",
            list.remove("param1") && list.remove("param3") && list.remove("param2") && list.empty() &&
            list.to_string().empty());
   }

   /**
    * @brief PARAM-03: the parameter string
    * @return nothing
    */
   void
   test_param_string() {
      ocs::comm::ParameterList list;
      CHECK(21, "an empty list gives the empty string", list.to_string().empty());
      list.set("param1", "val1");
      CHECK(22, "one parameter gives \"param1=val1\"", list.to_string() == "param1=val1");
      list.set("param2", "");
      list.set("param3", "val3");
      CHECK(23, "parameters are joined by ':' in list order, an empty value stays empty",
            list.to_string() == "param1=val1:param2=:param3=val3");
      list.remove("param2");
      CHECK(24, "a removed parameter is gone from the string", list.to_string() == "param1=val1:param3=val3");
   }

   /**
    * @brief Read one parameter through the commlib
    * @param name the name
    * @param result receives the result code of cl_com_get_parameter_list_value()
    * @return the value, or "<nullptr>" when the call left the output untouched
    */
   std::string
   commlib_value(const char *name, int &result) {
      std::string value = "<nullptr>";
      result = cl_com_get_parameter_list_value(name, &value);
      return value;
   }

   /**
    * @brief The parameter string of the commlib
    * @param result receives the result code of cl_com_get_parameter_list_string()
    * @return the string, or "<nullptr>" when the call left the output untouched
    */
   std::string
   commlib_string(int &result) {
      std::string text = "<nullptr>";
      result = cl_com_get_parameter_list_string(&text);
      return text;
   }

   /**
    * @brief PARAM-04: the commlib functions on top of the list
    * @return nothing
    */
   void
   test_commlib_api() {
      int result = CL_RETVAL_UNKNOWN;
      CHECK(31, "before cl_com_setup_commlib() every function is CL_RETVAL_PARAMS",
            cl_com_set_parameter_list_value("param1", "val1") == CL_RETVAL_PARAMS &&
            commlib_value("param1", result) == "<nullptr>" && result == CL_RETVAL_PARAMS &&
            commlib_string(result) == "<nullptr>" && result == CL_RETVAL_PARAMS &&
            cl_com_remove_parameter_list_value("param1") == CL_RETVAL_PARAMS);

      if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr) != CL_RETVAL_OK) {
         CHECK(32, "set, replace and read a parameter", false);
         CHECK(33, "a name that is not set is CL_RETVAL_UNKNOWN_PARAMETER", false);
         CHECK(34, "the parameter string of the commlib", false);
         CHECK(35, "remove a parameter", false);
         CHECK(36, "nullptr arguments are CL_RETVAL_PARAMS, a filled output string is replaced", false);
         CHECK(37, "after cl_com_cleanup_commlib() every function is CL_RETVAL_PARAMS again", false);
         cl_com_cleanup_commlib();
         return;
      }

      const bool set = cl_com_set_parameter_list_value("param1", "val1") == CL_RETVAL_OK &&
                       cl_com_set_parameter_list_value("param2", "val2") == CL_RETVAL_OK &&
                       cl_com_set_parameter_list_value("param1", "other") == CL_RETVAL_OK;
      CHECK(32, "set, replace and read a parameter",
            set && commlib_value("param1", result) == "other" && result == CL_RETVAL_OK);
      CHECK(33, "a name that is not set is CL_RETVAL_UNKNOWN_PARAMETER",
            commlib_value("param3", result) == "<nullptr>" && result == CL_RETVAL_UNKNOWN_PARAMETER &&
            cl_com_remove_parameter_list_value("param3") == CL_RETVAL_UNKNOWN_PARAMETER);
      CHECK(34, "the parameter string of the commlib",
            commlib_string(result) == "param1=other:param2=val2" && result == CL_RETVAL_OK);
      CHECK(35, "remove a parameter",
            cl_com_remove_parameter_list_value("param1") == CL_RETVAL_OK &&
            commlib_string(result) == "param2=val2" && result == CL_RETVAL_OK);

      std::string out = "preset";
      const bool bad_arguments = cl_com_set_parameter_list_value(nullptr, "v") == CL_RETVAL_PARAMS &&
                                 cl_com_set_parameter_list_value("p", nullptr) == CL_RETVAL_PARAMS &&
                                 cl_com_get_parameter_list_value(nullptr, &out) == CL_RETVAL_PARAMS &&
                                 out == "preset" &&
                                 cl_com_get_parameter_list_value("param2", nullptr) == CL_RETVAL_PARAMS &&
                                 cl_com_get_parameter_list_string(nullptr) == CL_RETVAL_PARAMS &&
                                 cl_com_remove_parameter_list_value(nullptr) == CL_RETVAL_PARAMS;
      const bool value_replaced = cl_com_get_parameter_list_value("param2", &out) == CL_RETVAL_OK && out == "val2";
      out = "preset";
      const bool string_replaced = cl_com_get_parameter_list_string(&out) == CL_RETVAL_OK && out == "param2=val2";
      CHECK(36, "nullptr arguments are CL_RETVAL_PARAMS, a filled output string is replaced",
            bad_arguments && value_replaced && string_replaced && commlib_string(result) == "param2=val2");

      cl_com_cleanup_commlib();
      CHECK(37, "after cl_com_cleanup_commlib() every function is CL_RETVAL_PARAMS again",
            cl_com_set_parameter_list_value("param1", "val1") == CL_RETVAL_PARAMS &&
            commlib_value("param2", result) == "<nullptr>" && result == CL_RETVAL_PARAMS &&
            commlib_string(result) == "<nullptr>" && result == CL_RETVAL_PARAMS &&
            cl_com_remove_parameter_list_value("param2") == CL_RETVAL_PARAMS);
   }

   /**
    * @brief PARAM-05: cl_com_update_parameter_list() takes the three commlib parameters out of a qmaster_params string
    * @return nothing
    */
   void
   test_update_parameter_list() {
      if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr) != CL_RETVAL_OK) {
         CHECK(41, "a nullptr string sets the defaults", false);
         CHECK(42, "valid values are taken, separated by ',', ';' or blanks", false);
         CHECK(43, "values that are no number or not true/false, and names without value, are ignored", false);
         CHECK(44, "a name that only contains a known name is set under its own name", false);
         cl_com_cleanup_commlib();
         return;
      }
      int result = CL_RETVAL_UNKNOWN;
      cl_com_set_parameter_list_value("gdi_timeout", "5");
      const int ret_null = cl_com_update_parameter_list(nullptr);
      CHECK(41, "a nullptr string sets the defaults",
            ret_null == CL_RETVAL_OK && commlib_value("gdi_timeout", result) == "60" &&
            commlib_value("gdi_retries", result) == "0" && commlib_value("cl_ping", result) == "false");

      // arrays, not literals: the function took a char * before CS-347, the test runs against both versions
      char valid[] = "other=1,gdi_timeout=30;gdi_retries=2 cl_ping=TRUE";
      cl_com_update_parameter_list(valid);
      CHECK(42, "valid values are taken, separated by ',', ';' or blanks",
            commlib_value("gdi_timeout", result) == "30" && commlib_value("gdi_retries", result) == "2" &&
            commlib_value("cl_ping", result) == "TRUE" && commlib_value("other", result) == "<nullptr>");

      char invalid[] = "gdi_timeout=abc,gdi_retries,cl_ping=truex";
      cl_com_update_parameter_list(invalid);
      CHECK(43, "values that are no number or not true/false, and names without value, are ignored",
            commlib_value("gdi_timeout", result) == "60" && commlib_value("gdi_retries", result) == "0" &&
            commlib_value("cl_ping", result) == "false");

      char containing[] = "my_gdi_timeout=7,gdi_retries=3=4";
      cl_com_update_parameter_list(containing);
      CHECK(44, "a name that only contains a known name is set under its own name, a second '=' ends the value",
            commlib_value("my_gdi_timeout", result) == "7" && commlib_value("gdi_timeout", result) == "60" &&
            commlib_value("gdi_retries", result) == "3");
      cl_com_cleanup_commlib();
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
      {"PARAM-01", "parameter list set (CS-3262)",
       "ocs::comm::ParameterList::set() appends a copy of a new name and its value at the end and replaces the "
       "value of a name that is set already",
       {"set three names", "change the caller's strings", "set a name again", "set empty strings",
        "look up near misses"},
       "the list holds the copies in the order the names were first set, one pair per name",
       {}, {1, 2, 3, 4, 5, 6}, test_set},
      {"PARAM-02", "parameter list remove (CS-3262)",
       "ocs::comm::ParameterList::remove() removes the pair whose name matches exactly",
       {"fill the list", "remove a name, then a missing name and near misses", "set the removed name again",
        "remove the rest"},
       "one pair per removal, false for a name not held, the list ends empty",
       {}, {11, 12, 13, 14}, test_remove},
      {"PARAM-03", "parameter string (CS-3262)",
       "ocs::comm::ParameterList::to_string() gives the list as name=value pairs joined by ':'",
       {"take the string of an empty list, of one, three and two parameters"},
       "the strings are exact",
       {}, {21, 22, 23, 24}, test_param_string},
      {"PARAM-04", "commlib parameter functions (CS-3262)",
       "cl_com_set/get/remove_parameter_list_value() and cl_com_get_parameter_list_string() work on the list "
       "between cl_com_setup_commlib() and cl_com_cleanup_commlib() and refuse bad arguments",
       {"call every function before the setup", "set up the commlib, set, replace, read and remove parameters",
        "pass nullptr arguments and read into filled output strings",
        "clean up the commlib and call every function again"},
       "CL_RETVAL_PARAMS outside the setup and for bad arguments, the stored values and strings inside it",
       {}, {31, 32, 33, 34, 35, 36, 37}, test_commlib_api},
      {"PARAM-05", "commlib parameters from qmaster_params (CS-347)",
       "cl_com_update_parameter_list() resets gdi_timeout, gdi_retries and cl_ping and takes valid values of them "
       "out of the string, as it did with sge_strtok_r() before the conversion to ocs::uti::Tokenizer",
       {"update with nullptr", "update with valid values and other parameters", "update with invalid values",
        "update with a name containing a known name and a value with a second '='"},
       "defaults, then the valid values; invalid ones fall back to the defaults; the containing name is set as is",
       {}, {41, 42, 43, 44}, test_update_parameter_list},
   });
}
