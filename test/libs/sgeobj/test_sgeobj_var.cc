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

#include "basis_types.h"
#include "sgeobj/cull/sge_all_listsL.h"
#include "sgeobj/sge_var.h"

#include "ocs_module_test.h"

/**
 * @brief Return the VA_variable string of the n-th element, or "" if absent.
 * @param[in] lp list to inspect (may be nullptr)
 * @param[in] n  zero-based element index
 * @return the element's VA_variable, or "" when missing
 */
static const char *
nth_var(lList *lp, int n) {
   const lListElem *ep = lFirst(lp);
   for (int i = 0; i < n && ep != nullptr; ++i) {
      ep = lNext(ep);
   }
   const char *s = (ep != nullptr) ? lGetString(ep, VA_variable) : nullptr;
   return (s != nullptr) ? s : "";
}

// ---------------------------------------------------------------------------

/**
 * @brief Regression tests for var_list_parse_from_string() [T01–T10].
 *
 * var_list_parse_from_string() parses an attacker-controlled comma-separated
 * variable list (qsub/qalter -v/-V/-ac/-dc, JSV job context) into a VA_Type
 * list.
 *
 * SECURITY REGRESSION (CS-2350, MEDIUM-SGEOBJ-002, CWE-476/CWE-617): a token
 * consisting only of '=' characters (e.g. "==") makes sge_strtok_r() return
 * nullptr. The code used to SGE_ASSERT() on it and then call strlen() on the
 * NULL pointer — abort() in debug builds, a NULL dereference under NDEBUG. The
 * fix rejects the token with return code 5. T02/T05/T06 exercise that path; on
 * the unpatched code they abort/segfault instead of returning.
 *
 * @return nothing; CHECK records the results
 */
static void
test_var_list_parse() {
   // T01: a well-formed name=value pair parses successfully.
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "FOO=bar", 0);
      CHECK(1, "valid FOO=bar accepted", ret == 0 && strcmp(nth_var(lp, 0), "FOO") == 0);
      lFreeList(&lp);
   }

   // T02: RED->GREEN. An all-delimiter token ("==") must be rejected with an
   //      error, not asserted/dereferenced. Unpatched code aborts/segfaults here.
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "==", 0);
      CHECK(2, "all-delimiter token \"==\" rejected (no crash)", ret != 0);
      lFreeList(&lp);
   }

   // T03: a single '=' is likewise an empty name -> rejected.
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "=", 0);
      CHECK(3, "single \"=\" rejected", ret != 0);
      lFreeList(&lp);
   }

   // T04: a valid name with no value parses (value taken as none here).
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "FOO", 0);
      CHECK(4, "valid name without value accepted",
            ret == 0 && strcmp(nth_var(lp, 0), "FOO") == 0);
      lFreeList(&lp);
   }

   // T05: a malformed token *after* a valid one is still caught (mid-list).
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "FOO=bar,==", 0);
      CHECK(5, "malformed token mid-list rejected", ret != 0);
      lFreeList(&lp);
   }

   // T06: a malformed token *before* a valid one is caught on the first token.
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "==,FOO=bar", 0);
      CHECK(6, "malformed leading token rejected", ret != 0);
      lFreeList(&lp);
   }

   // T07/T08: multiple valid tokens produce one element each, in order.
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "A=1,B=2", 0);
      CHECK(7, "two valid tokens accepted", ret == 0 && lGetNumberOfElem(lp) == 2);
      CHECK(8, "elements kept in order",
            strcmp(nth_var(lp, 0), "A") == 0 && strcmp(nth_var(lp, 1), "B") == 0);
      lFreeList(&lp);
   }

   // T09: empty value after '=' is valid (name present, value empty).
   {
      lList *lp = nullptr;
      int ret = var_list_parse_from_string(&lp, "FOO=", 0);
      CHECK(9, "name with empty value accepted",
            ret == 0 && strcmp(nth_var(lp, 0), "FOO") == 0);
      lFreeList(&lp);
   }

   // T10: a nullptr list pointer is rejected without crashing.
   {
      int ret = var_list_parse_from_string(nullptr, "A=1", 0);
      CHECK(10, "nullptr lpp rejected", ret != 0);
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief A copied variable gets the new prefix and the whole rest of its name [T11-T14]
 *
 * Until CS-3577 the new name was built in a buffer of 2048 bytes: a longer name was cut, so two variables which
 * differ only behind that point became the same variable, and one value was lost.
 *
 * @return nothing; CHECK records the results
 */
static void
test_copy_prefix_vars() {
   printf("\n--- copy of variables with a prefix (CS-3577) ---\n");
   const std::string rest(2100, 'N');
   const std::string first = std::string("__PFX__") + rest + "_A";
   const std::string second = std::string("__PFX__") + rest + "_B";
   const std::string first_copy = "SGE_" + rest + "_A";
   const std::string second_copy = "SGE_" + rest + "_B";

   lList *src = nullptr;
   var_list_set_string(&src, "__PFX__HOME", "/home/u");
   var_list_set_string(&src, first.c_str(), "a");
   var_list_set_string(&src, second.c_str(), "b");

   lList *copied = nullptr;
   var_list_copy_prefix_vars(&copied, src, "__PFX__", "SGE_");
   CHECK(11, "the short variable is copied with the new prefix",
         lGetElemStr(copied, VA_variable, "SGE_HOME") != nullptr);
   CHECK(12, "two long variables differing at their end stay two variables with their full names",
         lGetNumberOfElem(copied) == 3 && lGetElemStr(copied, VA_variable, first_copy.c_str()) != nullptr &&
         lGetElemStr(copied, VA_variable, second_copy.c_str()) != nullptr);

   lList *undef = nullptr;
   var_list_set_string(&undef, first_copy.c_str(), "kept");
   var_list_copy_prefix_vars_undef(&undef, src, "__PFX__", "SGE_");
   const lListElem *kept = lGetElemStr(undef, VA_variable, first_copy.c_str());
   CHECK(13, "an already defined long variable keeps its value",
         kept != nullptr && strcmp(lGetString(kept, VA_value), "kept") == 0);
   CHECK(14, "the undefined long variable is added with its full name",
         lGetNumberOfElem(undef) == 3 && lGetElemStr(undef, VA_variable, second_copy.c_str()) != nullptr);

   lFreeList(&src);
   lFreeList(&copied);
   lFreeList(&undef);
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   lInit(nmv);

   return ocs::module_test::run(argc, argv, {
      {"VAR-01", "variable list parsing of malformed tokens (CS-2350)",
       "var_list_parse_from_string() rejects a token of '=' characters only instead of aborting, "
       "and still parses well-formed lists in order",
       {"parse FOO=bar",
        "parse the tokens \"==\" and \"=\"",
        "parse a name without a value and a name with an empty value",
        "parse a list with a malformed token in the middle and one with a malformed first token",
        "parse a list of two valid tokens",
        "pass nullptr as the list pointer"},
       "every valid list is accepted with its elements in order, every malformed token and the "
       "nullptr list pointer are rejected, nothing aborts",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, test_var_list_parse},
      {"VAR-02", "copy of variables with a prefix (CS-3577)",
       "var_list_copy_prefix_vars() and var_list_copy_prefix_vars_undef() replace the prefix and keep the whole rest "
       "of the name, also beyond 2047 characters",
       {"copy a short variable and two variables of more than 2100 characters that differ at their end",
        "copy them again into a list that already holds one of the long variables, only where undefined"},
       "both long variables arrive with their full names, the defined one keeps its value",
       {}, {11, 12, 13, 14}, test_copy_prefix_vars},
   });
}
