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
 * @brief Unit tests for utility in `libs/sgeobj`
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "basis_types.h"
#include "comm/cl_communication.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_utility.h"

#include "ocs_test_model.h"

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

// ---------------------------------------------------------------------------
// verify_str_key  [T01–T32]
//
// verify_str_key() validates GCS object names against a table-specific rule set.
//
// KEY_TABLE rules:
//   - The string must not be nullptr.
//   - The string must not exceed str_length characters (MAX_VERIFY_STRING=512).
//   - The first character must not be '.' or '#'.
//   - The string must not contain any of: \n \t \r space / : ' " \ [ ] { } | ( ) @ % ,
//   - The string must not match a reserved keyword: NONE, ALL, TEMPLATE (case-insensitive).
//   - The optional 'exceptions' parameter whitelists specific forbidden mid-characters.
//
// QSUB_TABLE rules differ: no forbidden leading characters; '*' and '?' are forbidden;
// space, '%', '|', ',', '"', and parentheses are allowed.
//
// Scenarios T01–T02 cover forbidden leading characters (KEY_TABLE).
// Scenarios T03–T09 cover a representative subset of forbidden mid-characters (KEY_TABLE).
// Scenarios T10–T13 cover reserved keywords including case-insensitive matching.
// Scenario  T14     covers the maximum length limit.
// Scenario  T15     covers null input.
// Scenarios T16–T18 cover valid (accepted) names.
// Scenario  T19     covers the exceptions parameter.
// Scenarios T20–T24 cover the remaining untested forbidden mid-characters (KEY_TABLE).
// Scenario  T25     documents empty-string behavior (accepted — no rule rejects it).
// Scenarios T26–T27 cover mixed-case keyword rejection.
// Scenarios T28–T32 cover QSUB_TABLE-specific rules.
// ---------------------------------------------------------------------------

static void test_verify_str_key() {
   printf("\n--- verify_str_key ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T01: leading '.' is forbidden in KEY_TABLE names
   CHECK(1,  "leading dot rejected",   verify_str_key(&al, ".leadingdot",  MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T02: leading '#' is forbidden in KEY_TABLE names
   CHECK(2,  "leading hash rejected",  verify_str_key(&al, "#leadinghash", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T03: '@' is a forbidden mid-character (used as hostgroup prefix in GCS syntax)
   CHECK(3,  "@ in middle rejected",   verify_str_key(&al, "name@host",    MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T04: '%' is a forbidden mid-character (format string hazard)
   CHECK(4,  "% in middle rejected",   verify_str_key(&al, "bla%sfoo",     MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T05: space is a forbidden mid-character (breaks shell tokenisation)
   CHECK(5,  "space in middle rejected", verify_str_key(&al, "name space",  MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T06: '/' is a forbidden mid-character (path separator)
   CHECK(6,  "/ in middle rejected",   verify_str_key(&al, "path/name",    MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T07: ':' is a forbidden mid-character (queue instance separator)
   CHECK(7,  ": in middle rejected",   verify_str_key(&al, "queue:host",   MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T08: '|' is a forbidden mid-character (shell pipe / alternation syntax)
   CHECK(8,  "| in middle rejected",   verify_str_key(&al, "foo|bar",      MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T09: ',' is a forbidden mid-character (list separator in GCS option strings)
   CHECK(9,  ", in middle rejected",   verify_str_key(&al, "foo,bar",      MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T10: "NONE" is a reserved keyword (exact case)
   CHECK(10, "keyword NONE rejected",     verify_str_key(&al, "NONE",     MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T11: "ALL" is a reserved keyword (exact case)
   CHECK(11, "keyword ALL rejected",      verify_str_key(&al, "ALL",      MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T12: "TEMPLATE" is a reserved keyword (exact case)
   CHECK(12, "keyword TEMPLATE rejected", verify_str_key(&al, "TEMPLATE", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T13: keyword matching is case-insensitive; "none" must also be rejected
   CHECK(13, "keyword none (lowercase) rejected", verify_str_key(&al, "none", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T14: a string longer than MAX_VERIFY_STRING (512) characters is rejected
   std::string too_long(MAX_VERIFY_STRING + 1, 'x');
   CHECK(14, "string > 512 chars rejected", verify_str_key(&al, too_long.c_str(), MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T15: a nullptr string is rejected without crashing
   CHECK(15, "nullptr rejected", verify_str_key(&al, nullptr, MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T16: a plain alphanumeric name with no forbidden characters is accepted
   CHECK(16, "plain name accepted", verify_str_key(&al, "validname123", MAX_VERIFY_STRING, "test", KEY_TABLE) == STATUS_OK);
   al.reset();

   // T17: "EMPLATE" shares a prefix with the keyword "TEMPLATE" but is not a keyword
   CHECK(17, "EMPLATE (not a keyword) accepted", verify_str_key(&al, "EMPLATE", MAX_VERIFY_STRING, "test", KEY_TABLE) == STATUS_OK);
   al.reset();

   // T18: a string of exactly MAX_VERIFY_STRING characters is accepted (boundary)
   std::string max_len(MAX_VERIFY_STRING, 'a');
   CHECK(18, "string of exactly 512 chars accepted", verify_str_key(&al, max_len.c_str(), MAX_VERIFY_STRING, "test", KEY_TABLE) == STATUS_OK);
   al.reset();

   // T19: passing '@' in the exceptions string whitelists it for this call
   CHECK(19, "@ allowed when listed in exceptions", verify_str_key(&al, "name@host", MAX_VERIFY_STRING, "test", KEY_TABLE, "@") == STATUS_OK);
   al.reset();

   // T20: single quote is a forbidden mid-character
   CHECK(20, "single quote in middle rejected", verify_str_key(&al, "it's", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T21: backslash is a forbidden mid-character (escape sequence hazard)
   CHECK(21, "backslash in middle rejected", verify_str_key(&al, "path\\name", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T22: square bracket is a forbidden mid-character (shell glob syntax)
   CHECK(22, "[ in middle rejected", verify_str_key(&al, "name[0]", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T23: curly brace is a forbidden mid-character (shell expansion syntax)
   CHECK(23, "{ in middle rejected", verify_str_key(&al, "name{a}", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T24: parenthesis is a forbidden mid-character (shell subshell syntax)
   CHECK(24, "( in middle rejected", verify_str_key(&al, "name(x)", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T25: an empty string passes all checks (no rule explicitly rejects it); document current behavior
   CHECK(25, "empty string accepted", verify_str_key(&al, "", MAX_VERIFY_STRING, "test", KEY_TABLE) == STATUS_OK);
   al.reset();

   // T26: keyword matching is case-insensitive — mixed-case "Template" must be rejected
   CHECK(26, "keyword Template (mixed case) rejected", verify_str_key(&al, "Template", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T27: keyword matching is case-insensitive — mixed-case "All" must be rejected
   CHECK(27, "keyword All (mixed case) rejected", verify_str_key(&al, "All", MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK);
   al.reset();

   // T28: QSUB_TABLE forbids '*' (wildcard would corrupt qsub -q patterns)
   CHECK(28, "QSUB_TABLE: * rejected", verify_str_key(&al, "queue*", MAX_VERIFY_STRING, "test", QSUB_TABLE) != STATUS_OK);
   al.reset();

   // T29: QSUB_TABLE forbids '?' (wildcard character)
   CHECK(29, "QSUB_TABLE: ? rejected", verify_str_key(&al, "queue?", MAX_VERIFY_STRING, "test", QSUB_TABLE) != STATUS_OK);
   al.reset();

   // T30: QSUB_TABLE does not forbid space — it appears in qsub option values
   CHECK(30, "QSUB_TABLE: space allowed", verify_str_key(&al, "my queue", MAX_VERIFY_STRING, "test", QSUB_TABLE) == STATUS_OK);
   al.reset();

   // T31: QSUB_TABLE does not forbid '%' — it appears in job name patterns
   CHECK(31, "QSUB_TABLE: % allowed", verify_str_key(&al, "job%d", MAX_VERIFY_STRING, "test", QSUB_TABLE) == STATUS_OK);
   al.reset();

   // T32: QSUB_TABLE has no forbidden leading characters — leading '.' is accepted
   CHECK(32, "QSUB_TABLE: leading dot allowed", verify_str_key(&al, ".hidden", MAX_VERIFY_STRING, "test", QSUB_TABLE) == STATUS_OK);
   al.reset();
}

// ---------------------------------------------------------------------------
// verify_host_name  [T33–T42, T57–T59]
//
// SECURITY REGRESSION (CS-2364, LOW-SPOOL-002, CWE-22): host names become spool
// file keys (EXECHOST_DIR/<name>) and are NOT run through verify_str_key(), so
// verify_host_name() must reject names that are unsafe as a single path
// component — a '/' anywhere or a leading '.' (".", "..", "../x", ".hidden").
// Before the fix those were accepted (return true); T35-T40 fail against the
// unpatched verify_host_name().
// ---------------------------------------------------------------------------
static void test_verify_host_name() {
   printf("\n--- verify_host_name ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T33/T34: ordinary names accepted (incl. an FQDN with '-' and '.')
   CHECK(33, "plain hostname accepted",      verify_host_name(&al, "myhost"));
   CHECK(34, "FQDN with '-' and '.' accepted", verify_host_name(&al, "host-01.example.com"));

   // T35-T40: path-traversal / unsafe names rejected
   CHECK(35, "traversal '../../tmp/x' rejected", !verify_host_name(&al, "../../tmp/x"));
   CHECK(36, "absolute '/etc/passwd' rejected",  !verify_host_name(&al, "/etc/passwd"));
   CHECK(37, "'..' rejected",                    !verify_host_name(&al, ".."));
   CHECK(38, "'.' rejected",                     !verify_host_name(&al, "."));
   CHECK(39, "leading-dot '.hidden' rejected",   !verify_host_name(&al, ".hidden"));
   CHECK(40, "embedded slash 'a/b' rejected",    !verify_host_name(&al, "a/b"));

   // T41/T42: nullptr / empty rejected
   CHECK(41, "nullptr rejected",  !verify_host_name(&al, nullptr));
   CHECK(42, "empty rejected",    !verify_host_name(&al, ""));
   al.reset();

   // T57-T59 (CS-3214): the length limit. A host name is held in char[CL_MAXHOSTNAMELEN]
   // buffers, so it may have CL_MAXHOSTNAMELEN - 1 characters at most. A too long name once
   // added an error to the answer list but returned true, and a name of exactly
   // CL_MAXHOSTNAMELEN characters was accepted although it does not fit. T58 fails against
   // both of these.
   const std::string at_limit(CL_MAXHOSTNAMELEN - 1, 'a');
   const std::string above_limit(CL_MAXHOSTNAMELEN, 'a');
   CHECK(57, "name of CL_MAXHOSTNAMELEN - 1 accepted", verify_host_name(&al, at_limit.c_str())
         && !answer_list_has_error(&al));
   al.reset();
   CHECK(58, "name of CL_MAXHOSTNAMELEN rejected", !verify_host_name(&al, above_limit.c_str()));
   CHECK(59, "too long name leaves an error", answer_list_has_error(&al));
   al.reset();
}

// ---------------------------------------------------------------------------
// verify_obj_name  [T43–T56]
//
// CS-2450: verify_obj_name() validates the *primary name* an object is created
// with. On top of everything verify_str_key() enforces for KEY_TABLE it rejects
// the characters that make up a wildcard expression, as defined by
// ocs::is_expression(): * ? [ ] & | ! ( ).
//
// KEY_TABLE already rejects [ ] | ( ), so in practice this adds * ? & !. Object
// names and the references pointing at them share one namespace, and wildcards
// are a legal means of *referencing* objects (RQS scopes, "-q wc_qdomain",
// "qsub -pe 'mpi*'"). A name carrying such a character cannot be addressed
// unambiguously and resolves differently depending on the code path.
//
// Scenarios T43–T46 cover the four characters newly rejected here.
// Scenarios T47–T51 verify that the delegation to verify_str_key() still holds.
// Scenario  T52     covers null input.
// Scenario  T53     covers the exceptions parameter (user names may carry '\').
// Scenarios T54–T56 cover the host group scenario from CS-2450 verbatim.
// ---------------------------------------------------------------------------
static void test_verify_obj_name() {
   printf("\n--- verify_obj_name ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T43: '*' makes the name a pattern — rejected although KEY_TABLE allows it
   CHECK(43, "* rejected", verify_obj_name(&al, "name*", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T44: '?' is a single-character wildcard
   CHECK(44, "? rejected", verify_obj_name(&al, "name?", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T45: '&' is the AND operator of the expression grammar
   CHECK(45, "& rejected", verify_obj_name(&al, "a&b", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T46: '!' is the NOT operator of the expression grammar
   CHECK(46, "! rejected", verify_obj_name(&al, "!name", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T47: '[' is rejected by KEY_TABLE already — delegation must still happen
   CHECK(47, "[ still rejected (delegated)", verify_obj_name(&al, "name[0]", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T48: '(' is rejected by KEY_TABLE already — delegation must still happen
   CHECK(48, "( still rejected (delegated)", verify_obj_name(&al, "name(x)", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T49: reserved keywords are still rejected through the delegation
   CHECK(49, "keyword NONE still rejected (delegated)", verify_obj_name(&al, "NONE", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T50: forbidden leading characters are still rejected through the delegation
   CHECK(50, "leading dot still rejected (delegated)", verify_obj_name(&al, ".leadingdot", MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T51: an ordinary name is still accepted — the common case must not regress
   CHECK(51, "plain name accepted", verify_obj_name(&al, "validname123", MAX_VERIFY_STRING, "test") == STATUS_OK);
   al.reset();

   // T52: a nullptr string is rejected without crashing
   CHECK(52, "nullptr rejected", verify_obj_name(&al, nullptr, MAX_VERIFY_STRING, "test") != STATUS_OK);
   al.reset();

   // T53: the exceptions parameter is passed through — user names may carry '\'
   CHECK(53, "backslash allowed when listed in exceptions", verify_obj_name(&al, "DOMAIN\\user", MAX_VERIFY_STRING, "test", "\\") == STATUS_OK);
   al.reset();

   // T54: CS-2450 — a host group named "@gpustar*" must no longer be creatable.
   //      hgroup_check_name() strips the '@' before validating, hence "gpustar*".
   CHECK(54, "hostgroup gpustar* rejected", verify_obj_name(&al, "gpustar*", MAX_VERIFY_STRING, "hostgroup") != STATUS_OK);
   al.reset();

   // T55: the pattern-free sibling from the same scenario stays creatable
   CHECK(55, "hostgroup gpustar1 accepted", verify_obj_name(&al, "gpustar1", MAX_VERIFY_STRING, "hostgroup") == STATUS_OK);
   al.reset();

   // T56: the metacharacter is rejected wherever it sits, not just at the end
   CHECK(56, "* in the middle rejected", verify_obj_name(&al, "gpu*star", MAX_VERIFY_STRING, "hostgroup") != STATUS_OK);
   al.reset();
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks of the sgeobj utility functions
 * @param argc unused
 * @param argv unused
 * @return 0 if every check holds, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   ocs::module_test::install_gcs_model();

   test_verify_str_key();
   test_verify_host_name();
   test_verify_obj_name();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
