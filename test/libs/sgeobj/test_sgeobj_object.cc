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
 * @brief Unit tests for object in `libs/sgeobj`
 */

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <span>
#include <sstream>
#include <type_traits>
#include <vector>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_component.h"
#include "uti/ocs_Alloc.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_object_type.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/ocs_object_xml.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_pack.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_ACELIST.h"
#include "sgeobj/tom/ocs_tom_APRJLIST.h"
#include "sgeobj/tom/ocs_tom_ASOLIST.h"
#include "sgeobj/tom/ocs_tom_ASTRLIST.h"
#include "sgeobj/tom/ocs_tom_AUSRLIST.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JUR.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_PRO.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_UE.h"
#include "sgeobj/tom/ocs_tom_VA.h"
#include "sgeobj/tom/ocs_tom_XMLE.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_ElementCore.h"
#include "tom/ocs_PackCore.h"
#include "tom/ocs_Raw.h"
#include "tom/ocs_Select.h"
#include "tom/ocs_SelectCore.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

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
// object_has_type — type identity check  [T01–T04]
//
// object_has_type() compares an element's descriptor pointer against the
// given descriptor and returns false for any nullptr argument.
// ---------------------------------------------------------------------------

static void test_object_has_type(ocs::tom::ElementData *queue) {
   printf("\n--- object_has_type ---\n");

   // T01: element descriptor matches the expected type
   CHECK(1,  "queue matches QU",          object_has_type(queue, ocs::tom::QU::descriptor.e) == true);

   // T02: element descriptor does NOT match a different type
   CHECK(2,  "queue does not match JB",   object_has_type(queue, ocs::tom::JB::descriptor.e) == false);

   // T03: nullptr element → false without crash
   CHECK(3,  "nullptr element → false",        object_has_type(nullptr, ocs::tom::QU::descriptor.e) == false);

   // T04: nullptr descriptor → false without crash
   CHECK(4,  "nullptr descr → false",          object_has_type(queue, nullptr) == false);
}

// ---------------------------------------------------------------------------
// object_get_type — retrieve the descriptor of an element  [T05–T06]
// ---------------------------------------------------------------------------

static void test_object_get_type(ocs::tom::ElementData *queue) {
   printf("\n--- object_get_type ---\n");

   // T05: valid element returns its own descriptor
   CHECK(5,  "queue → QU descriptor",     object_get_type(queue) == ocs::tom::QU::descriptor.e);

   // T06: nullptr element → nullptr
   CHECK(6,  "nullptr element → nullptr",      object_get_type(nullptr) == nullptr);
}

/**
 * @brief The sub-type of an attribute: the element descriptor of a list attribute, nullptr otherwise [T07–T09]
 *
 * ocs::tom::sub_type() of the model replaced object_get_subtype() of sgeobj (CS-3103); the checks keep their
 * numbers.
 *
 * @return nothing; CHECK records the results
 */
static void test_object_get_subtype() {
   printf("\n--- sub_type (formerly object_get_subtype) ---\n");

   // T07: sub-list attribute QU_acl carries US elements
   CHECK(7,  "QU_acl sub-type → US",      ocs::tom::sub_type(QU_acl) == ocs::tom::US::descriptor.e);

   // T08: scalar attribute has no sub-type
   CHECK(8,  "QU_qname (scalar) → nullptr",    ocs::tom::sub_type(QU_qname) == nullptr);

   // T09: NoName sentinel → nullptr
   CHECK(9,  "NoName → nullptr",               ocs::tom::sub_type(NoName) == nullptr);
}

// ---------------------------------------------------------------------------
// object_get_primary_key — key attribute nm for a descriptor  [T10–T11]
// ---------------------------------------------------------------------------

static void test_object_get_primary_key() {
   printf("\n--- object_get_primary_key ---\n");

   // T10: JB is keyed by JB_job_number
   CHECK(10, "JB key → JB_job_number",    object_get_primary_key(ocs::tom::JB::descriptor.e) == JB_job_number);

   // T11: nullptr descriptor → NoName
   CHECK(11, "nullptr → NoName",               object_get_primary_key(nullptr) == NoName);
}

// ---------------------------------------------------------------------------
// object_get_name — human-readable type name from descriptor  [T12–T14]
//
// Searches object_base[] for a matching descriptor pointer and returns its
// registered type_name string.  Unrecognised descriptors return "unknown".
// nullptr maps to "unknown" without crashing.
// ---------------------------------------------------------------------------

static void test_object_get_name() {
   printf("\n--- object_get_name ---\n");

   // T12: JB descriptor is registered as "JOB"
   CHECK(12, "JB → \"JOB\"",              strcmp(object_get_name(ocs::tom::JB::descriptor.e), "JOB") == 0);

   // T13: QU descriptor is registered as "QINSTANCE"
   CHECK(13, "QU → \"QINSTANCE\"",        strcmp(object_get_name(ocs::tom::QU::descriptor.e), "QINSTANCE") == 0);

   // T14: nullptr → "unknown" (safe fallback, no crash)
   CHECK(14, "nullptr → \"unknown\"",          strcmp(object_get_name(nullptr), "unknown") == 0);
}

// ---------------------------------------------------------------------------
// ocs_object_name_prefix — field name prefix  [T15–T18]
//
// Derives the prefix string from the first attribute in the descriptor
// (e.g. QU_qname → "QU_", JB_job_number → "JB_").
// Returns an empty string for a nullptr descriptor.
// ---------------------------------------------------------------------------

static void test_ocs_object_name_prefix() {
   printf("\n--- ocs_object_name_prefix ---\n");

   // T15: QU first attribute is QU_qname → prefix "QU_"
   CHECK(15, "QU → \"QU_\"",              ocs_object_name_prefix(ocs::tom::QU::descriptor.e) == "QU_");

   // T16: JB first attribute is JB_job_number → prefix "JB_"
   CHECK(16, "JB → \"JB_\"",              ocs_object_name_prefix(ocs::tom::JB::descriptor.e) == "JB_");

   // T17: nullptr descriptor → no prefix (the dstring form returned nullptr)
   CHECK(17, "nullptr descr → empty",          ocs_object_name_prefix(nullptr).empty());

   // T18: the dstring form refused a nullptr buffer; the std::string form has none, the second call gives the same
   CHECK(18, "a second call gives the same",   ocs_object_name_prefix(ocs::tom::JB::descriptor.e) == "JB_");
}

// ---------------------------------------------------------------------------
// object_type_get_name — type name from sge_object_type enum  [T19–T22]
//
// SGE_TYPE_ALL maps to the special name "default".
// Out-of-range values (SGE_TYPE_NONE) trigger an ERROR log and return "unknown".
// ---------------------------------------------------------------------------

static void test_object_type_get_name() {
   printf("\n--- object_type_get_name ---\n");

   // T19: known type returns its registered name
   CHECK(19, "SGE_TYPE_JOB → \"JOB\"",         strcmp(object_type_get_name(SGE_TYPE_JOB), "JOB") == 0);

   // T20: another registered type
   CHECK(20, "SGE_TYPE_CQUEUE → \"CQUEUE\"",   strcmp(object_type_get_name(SGE_TYPE_CQUEUE), "CQUEUE") == 0);

   // T21: SGE_TYPE_ALL sentinel → "default"
   CHECK(21, "SGE_TYPE_ALL → \"default\"",     strcmp(object_type_get_name(SGE_TYPE_ALL), "default") == 0);

   // T22: SGE_TYPE_NONE is out of range → "unknown" (error suppressed by daemonized flag)
   CHECK(22, "SGE_TYPE_NONE → \"unknown\"",    strcmp(object_type_get_name(SGE_TYPE_NONE), "unknown") == 0);
}

// ---------------------------------------------------------------------------
// object_name_get_type — reverse lookup from name string to type  [T23–T25]
//
// Lookup is case-insensitive.  Names in "NAME:key" form are supported by
// stripping the colon suffix.  Unrecognised names return SGE_TYPE_ALL.
// ---------------------------------------------------------------------------

static void test_object_name_get_type() {
   printf("\n--- object_name_get_type ---\n");

   // T23: exact name lookup
   CHECK(23, "\"JOB\" → SGE_TYPE_JOB",         object_name_get_type("JOB") == SGE_TYPE_JOB);

   // T24: another registered name
   CHECK(24, "\"CQUEUE\" → SGE_TYPE_CQUEUE",   object_name_get_type("CQUEUE") == SGE_TYPE_CQUEUE);

   // T25: unrecognised name → SGE_TYPE_ALL (not-found sentinel)
   CHECK(25, "unknown → SGE_TYPE_ALL",         object_name_get_type("NOSUCHTYPE") == SGE_TYPE_ALL);
}

// ---------------------------------------------------------------------------
// object_type_get_descr / object_type_get_key_nm  [T26–T31]
//
// object_type_get_descr() returns the descriptor for a registered type,
// or nullptr for synthetic message types (SHUTDOWN, etc.) that carry no
// objects.
// object_type_get_key_nm() returns the primary-key attribute nm, or NoName
// for descriptor-less types.
// ---------------------------------------------------------------------------

static void test_object_type_get_descr_and_key() {
   printf("\n--- object_type_get_descr / object_type_get_key_nm ---\n");

   // T26: SGE_TYPE_JOB maps to the JB descriptor
   CHECK(26, "SGE_TYPE_JOB descr → JB",       object_type_get_descr(SGE_TYPE_JOB) == ocs::tom::JB::descriptor.e);

   // T27: synthetic type SHUTDOWN carries no descriptor
   CHECK(27, "SGE_TYPE_SHUTDOWN descr → nullptr",   object_type_get_descr(SGE_TYPE_SHUTDOWN) == nullptr);

   // T28: SGE_TYPE_CQUEUE is keyed by CQ_name (string key)
   CHECK(28, "SGE_TYPE_CQUEUE key → CQ_name",       object_type_get_key_nm(SGE_TYPE_CQUEUE) == CQ_name);

   // T29: SGE_TYPE_JOB is keyed by JB_job_number (integer key)
   CHECK(29, "SGE_TYPE_JOB key → JB_job_number",    object_type_get_key_nm(SGE_TYPE_JOB) == JB_job_number);

   // T30: synthetic type with no object has NoName as key
   CHECK(30, "SGE_TYPE_SHUTDOWN key → NoName",      object_type_get_key_nm(SGE_TYPE_SHUTDOWN) == NoName);

   // T31: role type (CS-2027 era) is registered and keyed by RL_name
   CHECK(31, "SGE_TYPE_RL key → RL_name",           object_type_get_key_nm(SGE_TYPE_RL) == RL_name);
}

// ---------------------------------------------------------------------------
// ocs_object_types / ocs_with_object_type  [T67–T74]
//
// The compile-time table maps every sge_object_type to its object type and
// key field; the dispatcher calls a generic callable with the entry of a type
// known only at run time. The run-time table (object_type_get_descr(),
// object_type_get_key_nm()) is generated from the same tuple, so these checks
// make sure the dispatch picks the entry at the type's index.
// ---------------------------------------------------------------------------

static_assert(std::is_same_v<ocs_object_type_t<SGE_TYPE_JOB>::type, ocs::tom::JB>, "SGE_TYPE_JOB holds jobs");
static_assert(ocs_object_type_t<SGE_TYPE_JOB>::key == JB_job_number, "jobs are keyed by JB_job_number");
static_assert(ocs_object_type_t<SGE_TYPE_EXECHOST>::key == EH_name, "execution hosts are keyed by EH_name");
static_assert(ocs_object_type_t<SGE_TYPE_SCHEDD_CONF>::has_object && !ocs_object_type_t<SGE_TYPE_SCHEDD_CONF>::has_key,
              "the scheduler configuration has an object, but no key");
static_assert(!ocs_object_type_t<SGE_TYPE_SHUTDOWN>::has_object, "the shutdown carries no object");
static_assert(ocs_object_descriptions[SGE_TYPE_CQUEUE].descr == ocs::tom::CQ::descriptor.e,
              "the run-time table is generated");

/** @brief What the dispatch test's callable reports about the entry it was called with */
struct DispatchedEntry {
   sge_object_type value;   ///< the entry's sge_object_type value
   const ocs::tom::FieldDescr *descr;     ///< the descriptor of the entry's object type
   int key_nm;              ///< the entry's key field, NoName without a key
   const char *name;        ///< the entry's type name
};

/** @brief ocs_with_object_type() calls its callable with the entry of the type it is given [T67–T74] */
static void test_object_type_dispatch() {
   printf("\n--- ocs_with_object_type ---\n");

   bool descr_agrees = true;
   bool key_agrees = true;
   bool value_and_name_agree = true;
   bool key_in_descr = true;
   bool not_called_without_object = true;

   for (int i = SGE_TYPE_FIRST; i < SGE_TYPE_ALL; i++) {
      const auto type = static_cast<sge_object_type>(i);
      const auto dispatched = ocs_with_object_type(type, [](const auto &entry) {
         using E = ocs_object_type_entry_t<decltype(entry)>;
         return DispatchedEntry{E::value, E::type::descriptor.e, static_cast<int>(E::key), entry.name};
      });
      const ocs::tom::FieldDescr *descr = object_type_get_descr(type);

      if (descr == nullptr) {
         if (dispatched) {
            printf("      %s carries no object but was dispatched\n", object_type_get_name(type));
            not_called_without_object = false;
         }
         continue;
      }
      if (!dispatched || dispatched->descr != descr) {
         printf("      %s dispatched to another descriptor\n", object_type_get_name(type));
         descr_agrees = false;
         continue;
      }
      if (dispatched->key_nm != object_type_get_key_nm(type)) {
         printf("      %s dispatched with another key field\n", object_type_get_name(type));
         key_agrees = false;
      }
      if (dispatched->value != type || strcmp(dispatched->name, object_type_get_name(type)) != 0) {
         printf("      %s dispatched to the entry of another value\n", object_type_get_name(type));
         value_and_name_agree = false;
      }
      if (dispatched->key_nm != NoName && ocs::tom::field_pos(descr, dispatched->key_nm) < 0) {
         printf("      %s: key field not in the descriptor\n", object_type_get_name(type));
         key_in_descr = false;
      }
   }

   // T67: every type with a descriptor dispatches to the object type of that descriptor
   CHECK(67, "dispatch → object type of object_type_get_descr()", descr_agrees);

   // T68: the dispatched key field is the one object_type_get_key_nm() names
   CHECK(68, "dispatch → key field of object_type_get_key_nm()", key_agrees);

   // T69: the dispatched entry is the one of the value, with its name
   CHECK(69, "dispatch → entry of the same value and name", value_and_name_agree);

   // T70: every key field is a field of its type's descriptor
   CHECK(70, "key field is in the descriptor", key_in_descr);

   // T71: a type without an object does not call the callable
   CHECK(71, "no dispatch for a type without an object", not_called_without_object);

   // T72: values outside the enumeration do not call the callable
   const auto unused = [](const auto &) { return 1; };
   CHECK(72, "no dispatch for SGE_TYPE_ALL and SGE_TYPE_NONE",
         !ocs_with_object_type(SGE_TYPE_ALL, unused) && !ocs_with_object_type(SGE_TYPE_NONE, unused));

   // T73: a callable returning nothing yields whether it was called
   int calls = 0;
   const auto count = [&calls](const auto &) { ++calls; };
   const bool job_called = ocs_with_object_type(SGE_TYPE_JOB, count);
   const bool shutdown_called = ocs_with_object_type(SGE_TYPE_SHUTDOWN, count);
   CHECK(73, "void callable → true if called", job_called && !shutdown_called && calls == 1);

   // T74: the typed body finds an element by the dispatched key field
   auto cqueue_list = ocs::tom::ListPtr<ocs::tom::CQ>::create("cqueues");
   cqueue_list->emplace_back<CQ_name>("all.q");
   const auto found = ocs_with_object_type(SGE_TYPE_CQUEUE, [&cqueue_list](const auto &entry) {
      using E = ocs_object_type_entry_t<decltype(entry)>;
      // nested: the traits of the key exist only for a type that has a key
      if constexpr (E::has_key) {
         if constexpr (ocs::tom::FieldTraits<E::key>::type == ocs::tom::FieldType::String) {
            return static_cast<bool>(ocs::tom::find_first<E::key>(*cqueue_list, "all.q"));
         } else {
            return false;
         }
      } else {
         return false;
      }
   });
   CHECK(74, "typed lookup by the dispatched key field", found.value_or(false));
   cqueue_list.reset();
}

// ---------------------------------------------------------------------------
// object_verify_structure — structural type check on a single element  [T32–T37]
//
// With a nullptr descriptor the call verifies only that every sub-list in
// the element contains the right element type (as declared in the descriptor).
// When a descriptor is provided the element's own type must also match.
// ---------------------------------------------------------------------------

/**
 * @brief object_verify_structure() on a queue with sub-lists of the right and of the wrong type [T32-T37]
 * @param queue the queue; T37 leaves a sub-list of the wrong type in it
 * @param st_list a string list, copied into the sub-lists
 */
static void test_object_verify_structure(const ocs::tom::Element<ocs::tom::QU> queue,
                                    const ocs::tom::ConstList<ocs::tom::ST> st_list) {
   printf("\n--- object_verify_structure ---\n");

   // T32: both pointers nullptr → false
   CHECK(32, "nullptr elem, nullptr descr → false",  object_verify_structure(nullptr, nullptr) == false);

   // T33: valid element with nullptr descriptor → true (sub-list check only, no type guard)
   CHECK(33, "queue, nullptr descr → true",           object_verify_structure(queue, nullptr) == true);

   // T34: element type matches the given descriptor → true
   CHECK(34, "queue matches QU → true",          object_verify_structure(queue, ocs::tom::QU::descriptor.e) == true);

   // T35: element type does NOT match the given descriptor → false
   CHECK(35, "queue vs JB → false",              object_verify_structure(queue, ocs::tom::JB::descriptor.e) == false);

   // T36: sub-list with the correct element type (QU_pe_list expects ST) → true
   queue.set<QU_pe_list>(st_list.clone("pe_list"));
   CHECK(36, "QU_pe_list with ST elements → true",  object_verify_structure(queue, ocs::tom::QU::descriptor.e) == true);

   // T37: sub-list with wrong element type — QU_owner_list expects US, not ST → false
   // handed over raw, which stores the list of another type unchecked
   ocs::tom::set<QU_owner_list>(queue.raw(), st_list.clone("owner_list").release());
   CHECK(37, "QU_owner_list with ST elements → false",
         object_verify_structure(queue, ocs::tom::QU::descriptor.e) == false);
}

// ---------------------------------------------------------------------------
// object_list_verify_structure — structural type check on a list  [T38–T41]
// ---------------------------------------------------------------------------

/**
 * @brief object_list_verify_structure() on a string list [T38-T41]
 * @param st_list the string list
 */
static void test_object_list_verify_structure(const ocs::tom::ConstList<ocs::tom::ST> st_list) {
   printf("\n--- object_list_verify_structure ---\n");

   // T38: both pointers nullptr → false
   CHECK(38, "nullptr list, nullptr descr → false",   object_list_verify_structure(nullptr, nullptr) == false);

   // T39: valid list with nullptr descriptor → true (type inferred from elements)
   CHECK(39, "st_list, nullptr descr → true",         object_list_verify_structure(st_list, nullptr) == true);

   // T40: list element type matches the expected descriptor → true
   CHECK(40, "st_list matches ST → true", object_list_verify_structure(st_list, ocs::tom::ST::descriptor.e) == true);

   // T41: list element type does NOT match the expected descriptor → false
   CHECK(41, "st_list vs QU → false", object_list_verify_structure(st_list, ocs::tom::QU::descriptor.e) == false);
}

// ---------------------------------------------------------------------------
// object_name_get_type — additional coverage  [T42–T43]
//
// The lookup is case-insensitive.  Names in "NAME:key" form are handled by
// stripping everything from the first colon onwards before comparison.
// ---------------------------------------------------------------------------

static void test_object_name_get_type_extended() {
   printf("\n--- object_name_get_type (extended) ---\n");

   // T42: lookup is case-insensitive
   CHECK(42, "\"job\" (lowercase) → SGE_TYPE_JOB",   object_name_get_type("job") == SGE_TYPE_JOB);

   // T43: "NAME:key" form — colon suffix is stripped before comparison
   CHECK(43, "\"JOB:42\" → SGE_TYPE_JOB",            object_name_get_type("JOB:42") == SGE_TYPE_JOB);
}

// ---------------------------------------------------------------------------
// object_has_differences — field-by-field element comparison  [T44–T47, T100–T105]
//
// Returns true when any attribute value differs between the two elements.
// If one element is nullptr and the other is not, the result is true.
// When both elements are nullptr the result is false (no difference).
// ---------------------------------------------------------------------------

/**
 * @brief object_has_differences(), the element-level difference detection
 */
static void test_object_has_differences() {
   printf("\n--- object_has_differences ---\n");

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   auto a = ocs::tom::ElementPtr<ocs::tom::UE>::create();
   auto b = ocs::tom::ElementPtr<ocs::tom::UE>::create();

   // T44: two freshly allocated elements — all fields at their default values → no difference
   CHECK(44, "identical elements → false",            object_has_differences(*a, &alp, *b) == false);

   // T45: set a string field to different values → difference detected
   a->set<UE_name>("alice");
   b->set<UE_name>("bob");
   CHECK(45, "differing string field → true",         object_has_differences(*a, &alp, *b) == true);

   // T46: one nullptr, one valid element → true (one side has data, the other does not)
   CHECK(46, "nullptr vs valid → true",               object_has_differences(nullptr, &alp, *a) == true);

   // T47: both nullptr → false (neither side has data; no difference)
   CHECK(47, "nullptr vs nullptr → false",            object_has_differences(nullptr, &alp, nullptr) == false);

   // T100/T101: a Uint64 field (CS-3189: it fell into the default branch and always counted as different)
   auto p = ocs::tom::ElementPtr<ocs::tom::PRO>::create();
   auto q = ocs::tom::ElementPtr<ocs::tom::PRO>::create();
   p->set<PRO_vsize>(4294967296ULL);
   q->set<PRO_vsize>(4294967296ULL);
   CHECK(100, "equal Uint64 field → false",            object_has_differences(*p, &alp, *q) == false);
   q->set<PRO_vsize>(4294967297ULL);
   CHECK(101, "differing Uint64 field → true",         object_has_differences(*p, &alp, *q) == true);

   // T102: host names compare as sge_hostcmp() does, so a host in another case is the same host
   auto h1 = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   auto h2 = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   h1->set<EH_name>(ocs::tom::Host{"HostA"});
   h2->set<EH_name>(ocs::tom::Host{"hosta"});
   CHECK(102, "host field in another case → false",   object_has_differences(*h1, &alp, *h2) == false);

   // T103/T104: a reduced element differs from the full one in both directions, two equal reductions do not
   const auto what = ocs::tom::what<PRO_vsize>();
   auto reduced = p->select(what);
   auto reduced_too = p->select(what);
   CHECK(103, "reduced vs full and full vs reduced → true",
         object_has_differences(reduced.get().raw(), &alp, *p) &&
            object_has_differences(*p, &alp, reduced.get().raw()));
   CHECK(104, "two equal reductions → false",
         object_has_differences(reduced.get().raw(), &alp, reduced_too.get().raw()) == false);

   // T105: a list field compares element by element
   auto j1 = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   auto j2 = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   j1->emplace_back_in<JB_env_list, VA_variable>("PATH");
   j2->emplace_back_in<JB_env_list, VA_variable>("PATH");
   const bool same_lists = !object_has_differences(*j1, &alp, *j2);
   j1->emplace_back_in<JB_env_list, VA_variable>("HOME");
   j2->emplace_back_in<JB_env_list, VA_variable>("LANG");
   CHECK(105, "equal list field → false, a differing sub-element → true",
         same_lists && object_has_differences(*j1, &alp, *j2));

   a.reset();
   b.reset();
   alp.reset();
}

// ---------------------------------------------------------------------------
// object_list_has_differences — list-level difference detection  [T48–T50, T106]
//
// Compares elements in order.  Lists of different lengths differ immediately
// without element comparison.  Both nullptr is treated as no difference.
// ---------------------------------------------------------------------------

/**
 * @brief object_list_has_differences(), the list-level difference detection [T48-T50, T106]
 */
static void test_object_list_has_differences() {
   printf("\n--- object_list_has_differences ---\n");

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   auto l1 = ocs::tom::ListPtr<ocs::tom::UE>::create("l1");
   auto l2 = ocs::tom::ListPtr<ocs::tom::UE>::create("l2");
   l1->emplace_back<UE_name>("alice");
   l2->emplace_back<UE_name>("alice");

   // T48: lists with identical elements → false
   CHECK(48, "identical lists → false",               object_list_has_differences(*l1, &alp, *l2) == false);

   // T49: lists of different lengths → true (length check short-circuits element comparison)
   l2->emplace_back<UE_name>("bob");
   CHECK(49, "different lengths → true",              object_list_has_differences(*l1, &alp, *l2) == true);

   // T50: both nullptr → false
   CHECK(50, "both nullptr → false",                  object_list_has_differences(nullptr, &alp, nullptr) == false);

   // T106: an empty list and nullptr hold the same elements, none
   auto empty = ocs::tom::ListPtr<ocs::tom::UE>::create("empty");
   CHECK(106, "empty list vs nullptr → false",
         object_list_has_differences(empty.get().raw(), &alp, nullptr) == false &&
            object_list_has_differences(nullptr, &alp, empty.get().raw()) == false);

   l1.reset();
   l2.reset();
   alp.reset();
}

// ---------------------------------------------------------------------------
// object_verify_string_not_null  [T51–T52]
// object_verify_ulong_not_null   [T53–T54]
// object_verify_ulong_null       [T55–T56]
// object_verify_double_null      [T57–T58]
//
// These helpers enforce field invariants during GDI validation.  Each fills
// an answer_list on failure; the list is freed after each check so failures
// do not accumulate.
// ---------------------------------------------------------------------------

/**
 * @brief The field invariants of the GDI validation
 */
static void test_object_verify_field_constraints() {
   printf("\n--- object_verify_{string,ulong,double}_null/not_null ---\n");

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   auto ep = ocs::tom::ElementPtr<ocs::tom::JB>::create();

   // T51: string field has a value → passes
   ep->set<JB_job_name>("test_job");
   CHECK(51, "string field set → string_not_null passes",   object_verify_string_not_null<JB_job_name>(*ep, &alp) == true);
   alp.reset();

   // T52: string field is nullptr → fails and populates answer_list
   ep->set<JB_job_name>(nullptr);
   CHECK(52, "string field nullptr → string_not_null fails", object_verify_string_not_null<JB_job_name>(*ep, &alp) == false);
   alp.reset();

   // T53: ulong field is non-zero → passes
   ep->set<JB_job_number>(1);
   CHECK(53, "ulong field 1 → ulong_not_null passes",       object_verify_ulong_not_null<JB_job_number>(*ep, &alp) == true);
   alp.reset();

   // T54: ulong field is 0 (default) → fails
   ep->set<JB_job_number>(0);
   CHECK(54, "ulong field 0 → ulong_not_null fails",        object_verify_ulong_not_null<JB_job_number>(*ep, &alp) == false);
   alp.reset();

   // T55: ulong field is 0 → ulong_null passes
   CHECK(55, "ulong field 0 → ulong_null passes",           object_verify_ulong_null<JB_job_number>(*ep, &alp) == true);
   alp.reset();

   // T56: ulong field non-zero → ulong_null fails
   ep->set<JB_job_number>(42);
   CHECK(56, "ulong field 42 → ulong_null fails",           object_verify_ulong_null<JB_job_number>(*ep, &alp) == false);
   alp.reset();

   // T57: double field is 0.0 (default) → double_null passes
   auto urgency = ocs::tom::ElementPtr<ocs::tom::JUR>::create();
   CHECK(57, "double field 0.0 → double_null passes",      object_verify_double_null<JUR_urg>(*urgency, &alp) == true);
   alp.reset();

   // T58: double field non-zero → double_null fails
   urgency->set<JUR_urg>(0.5);
   CHECK(58, "double field 0.5 → double_null fails",       object_verify_double_null<JUR_urg>(*urgency, &alp) == false);
   alp.reset();

}

// ---------------------------------------------------------------------------
// object_verify_name — GDI name validity check  [T59–T60]
//
// Rejects names that start with a digit; characters not in QSUB_TABLE are
// also rejected.  Returns 0 on success, STATUS_EUNKNOWN on failure.
// ---------------------------------------------------------------------------

/**
 * @brief object_verify_name(), the GDI name validity check [T59-T60]
 */
static void test_object_verify_name() {
   printf("\n--- object_verify_name ---\n");

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   auto ep = ocs::tom::ElementPtr<ocs::tom::QU>::create();

   // T59: alphanumeric name with embedded punctuation is accepted
   ep->set<QU_qname>("all.q");
   CHECK(59, "valid name → 0",                         object_verify_name<QU_qname>(*ep, &alp) == 0);
   alp.reset();

   // T60: name starting with a digit is always rejected regardless of other characters
   ep->set<QU_qname>("1bad");
   CHECK(60, "leading digit → STATUS_EUNKNOWN",        object_verify_name<QU_qname>(*ep, &alp) == STATUS_EUNKNOWN);
   alp.reset();

}

// ---------------------------------------------------------------------------
// spooled job of a shorter JB — types grown at the end  [T61–T62]
//
// A job spooled by a release whose JB ended four fields earlier is read
// into a full job; the added fields hold their initial values (N-W-6). The
// old special case for jobs in the unpack code is gone, the rule is generic.
// ---------------------------------------------------------------------------

/**
 * @brief Pack a job as a release with a JB shorter by some fields would have spooled it
 *
 * The job is packed with a selection of the leading fields; clearing the reduced
 * mark of the packed descriptor turns it into the full type of the older release.
 *
 * @param pb the buffer to pack into
 * @param job the job
 * @param dropped how many fields at the end the older JB lacks
 * @return true on success
 */
static bool pack_job_as_shorter(sge_pack_buffer *pb, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                const int dropped) {
   const int n = ocs::tom::descr_length(ocs::tom::JB::descriptor.e) - dropped;
   std::vector<int> nms;
   for (int i = 0; i < n; i++) {
      nms.push_back(ocs::tom::JB::descriptor.e[i].nm);
   }
   const auto what = ocs::tom::what<ocs::tom::JB>(std::span<const int>(nms));
   const size_t start = pb->bytes_used;
   bool ok = true;
   try {
      ocs::tom::pack_elem(pb, job, what.get(), MT_SPOOL);
   } catch (const ocs::tom::PackException &) {
      ok = false;
   }
   // element: kind, field count, then (nm, mt) per field
   for (int i = 0; ok && i < n; i++) {
      char *mt_word = pb->bytes.data() + start + 8 + 8 * i + 4;
      uint32_t mt;
      memcpy(&mt, mt_word, sizeof(mt));
      mt = htonl(ntohl(mt) & ~MT_IS_REDUCED);
      memcpy(mt_word, &mt, sizeof(mt));
   }
   return ok;
}

/** @brief A job spooled with a JB shorter by four fields is read into a full job [T61–T62] */
static void test_spooled_job_of_shorter_type() {
   printf("\n--- spooled job of a shorter JB ---\n");

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(42);
   job->set<JB_owner>("owner");
   job->set<JB_sync_options>(5);

   ocs::tom::ElementPtr<ocs::tom::JB> read;
   int ret = PACK_FORMAT;
   sge_pack_buffer pb;
   if (ocs::tom::try_init_buffer(&pb, 1024, false, false) == PACK_SUCCESS) {
      if (pack_job_as_shorter(&pb, *job, 4)) {
         char *buf = ocs::uti::c_alloc_uninit<char>(pb.bytes_used);
         memcpy(buf, pb.bytes.data(), pb.bytes_used);
         sge_pack_buffer in;
         if (ocs::tom::try_init_buffer_from(&in, buf, pb.bytes_used, false) == PACK_SUCCESS) {
            try {
               read = ocs::tom::ElementPtr<ocs::tom::JB>(
                  ocs::tom::unpack_elem(&in, ocs::tom::JB::descriptor.e, MT_SPOOL));
               ret = PACK_SUCCESS;
            } catch (const ocs::tom::PackException &e) {
               ret = e.code();
            }
         }
         ocs::tom::clear_buffer(&in);
      }
      ocs::tom::clear_buffer(&pb);
   }

   // T61: the job is read into the full JB with its values
   CHECK(61, "shorter spooled job → full JB",
         ret == PACK_SUCCESS && read != nullptr && read->descr() == ocs::tom::JB::descriptor.e &&
         read->get<JB_job_number>() == 42 && strcmp(read->get<JB_owner>(), "owner") == 0);

   // T62: a spooled field the older type lacked holds its initial value
   CHECK(62, "added spooled field → initial value", read != nullptr && read->get<JB_sync_options>() == 0);

   read.reset();
}

/**
 * @brief Send an element over the wire and read it back
 *
 * @param ep the element to pack
 * @param back receives the unpacked element, empty on error
 * @return the result of unpacking, or #PACK_FORMAT if packing failed
 */
static int pack_roundtrip(const ocs::tom::ConstElement<ocs::tom::PACK> ep,
                          ocs::tom::ElementPtr<ocs::tom::PACK> *back) {
   int ret = PACK_FORMAT;
   back->reset();
   sge_pack_buffer pb;
   if (ocs::tom::try_init_buffer(&pb, 1024, false, false) == PACK_SUCCESS) {
      bool packed = true;
      try {
         ocs::tom::pack_elem(&pb, ep, nullptr, 0);
      } catch (const ocs::tom::PackException &) {
         packed = false;
      }
      if (packed) {
         char *buf = ocs::uti::c_alloc_uninit<char>(pb.bytes_used);
         memcpy(buf, pb.bytes.data(), pb.bytes_used);
         sge_pack_buffer in;
         if (ocs::tom::try_init_buffer_from(&in, buf, pb.bytes_used, false) == PACK_SUCCESS) {
            try {
               *back = ocs::tom::ElementPtr<ocs::tom::PACK>(ocs::tom::unpack_elem(&in, nullptr, 0));
               ret = PACK_SUCCESS;
            } catch (const ocs::tom::PackException &e) {
               ret = e.code();
            }
         }
         ocs::tom::clear_buffer(&in);
      }
      ocs::tom::clear_buffer(&pb);
   }
   return ret;
}

/** @brief A what and a where packed into PACK elements survive the wire, as event clients send them [T63–T66] */
static void test_pack_type_roundtrip() {
   printf("\n--- PACK over the wire ---\n");

   // T63: PACK is known to the installed object model
   CHECK(63, "PACK_id is known to the object model", strcmp(ocs::tom::field_name(PACK_id), "PACK_id") == 0);

   const auto what = ocs::tom::what<QU_qname, QU_qhostname>();
   auto what_elem = ocs_what_to_elem(what.get());
   ocs::tom::ElementPtr<ocs::tom::PACK> what_back;
   const int what_ret = pack_roundtrip(*what_elem, &what_back);

   // T64: the element comes back with the static PACK descriptor
   CHECK(64, "packed what → PACK element",
         what_ret == PACK_SUCCESS && what_back != nullptr && what_back->descr() == ocs::tom::PACK::descriptor.e);

   // T65: the what read from it selects the same fields
   ocs::tom::WhatData *what_raw = nullptr;
   const bool what_ok = what_back != nullptr && ocs_what_from_elem(*what_back, &what_raw);
   ocs::tom::RawWhatPtr what_read(what_raw);
   CHECK(65, "what from the element → same fields",
         what_ok && what_read != nullptr && ocs::tom::count_what(what_read.get(), ocs::tom::QU::descriptor.e) == 2 &&
         ocs::tom::count_what(what.get(), ocs::tom::QU::descriptor.e) == 2);

   const auto where = ocs::tom::field<QU_qname>() == "all.q";
   auto where_elem = ocs_where_to_elem(where.get());
   ocs::tom::ElementPtr<ocs::tom::PACK> where_back;
   const int where_ret = pack_roundtrip(*where_elem, &where_back);
   ocs::tom::WhereData *where_raw = nullptr;
   const bool where_ok = where_ret == PACK_SUCCESS && where_back != nullptr &&
                         ocs_where_from_elem(*where_back, &where_raw);
   ocs::tom::RawWherePtr where_read(where_raw);

   // T66: the where read from it matches as the original does
   auto match = ocs::tom::ElementPtr<ocs::tom::QU>::create();
   match->set<QU_qname>("all.q");
   auto other = ocs::tom::ElementPtr<ocs::tom::QU>::create();
   other->set<QU_qname>("other.q");
   CHECK(66, "where from the element → same matches",
         where_ok && where_read != nullptr && ocs::tom::matches(*match, where_read.get()) &&
            !ocs::tom::matches(*other, where_read.get()));

   other.reset();
   match.reset();
   where_read.reset();
   where_back.reset();
   where_elem.reset();
   what_read.reset();
   what_back.reset();
   what_elem.reset();
}

/**
 * @brief A broken packed what or where is an error, not a missing filter (CS-3361) [T128–T132]
 *
 * ocs_what_from_elem() and ocs_where_from_elem() report false and hand out nullptr for an element of the other
 * kind, a bad hex digit and cut-off bytes; a packed null condition is no error.
 */
static void test_pack_elem_errors() {
   printf("\n--- broken PACK elements ---\n");

   const auto where = ocs::tom::field<QU_qname>() == "all.q";
   auto where_elem = ocs_where_to_elem(where.get());
   const std::string good = where_elem->get<PACK_string>();

   ocs::tom::WhereData *cond = nullptr;
   ocs::tom::WhatData *sel = nullptr;

   // T128: a packed where is no what
   const bool what_from_where = ocs_what_from_elem(*where_elem, &sel);
   CHECK(128, "what from a where element → false, nullptr", !what_from_where && sel == nullptr);

   // T129: a bad hex digit
   auto bad_digit = ocs::tom::ElementPtr<ocs::tom::PACK>::create();
   bad_digit->set<PACK_id>(SGE_WHERE);
   bad_digit->set<PACK_string>(("zz" + good.substr(2)).c_str());
   const bool from_bad_digit = ocs_where_from_elem(*bad_digit, &cond);
   CHECK(129, "where with a bad hex digit → false, nullptr", !from_bad_digit && cond == nullptr);

   // T130: bytes cut off in the middle of the condition
   auto cut = ocs::tom::ElementPtr<ocs::tom::PACK>::create();
   cut->set<PACK_id>(SGE_WHERE);
   cut->set<PACK_string>(good.substr(0, good.size() / 2 & ~static_cast<std::string::size_type>(1)).c_str());
   const bool from_cut = ocs_where_from_elem(*cut, &cond);
   CHECK(130, "where with cut-off bytes → false, nullptr", !from_cut && cond == nullptr);

   // T131: the good element still unpacks
   const bool from_good = ocs_where_from_elem(*where_elem, &cond);
   const ocs::tom::RawWherePtr good_cond(cond);
   CHECK(131, "the intact where → true, a condition", from_good && good_cond != nullptr);

   // T132: a packed null condition is no error
   auto null_elem = ocs_where_to_elem(nullptr);
   cond = nullptr;
   const bool from_null = null_elem != nullptr && ocs_where_from_elem(*null_elem, &cond);
   CHECK(132, "a packed null where → true, nullptr", from_null && cond == nullptr);
}

// ---------------------------------------------------------------------------
// ocs_object_parse_symbolic — complex relational operator  [T91–T99]
//
// CS-3169: the relop is parsed from its text by walking the operators
// CMPLXEQ_OP .. CMPLXEXCL_OP. The out-of-range text "??" of map_op2str() and
// an unknown text must be rejected and must not be stored.
// ---------------------------------------------------------------------------

/**
 * @brief Check that ocs_object_parse_symbolic() accepts exactly the valid complex relops
 */
static void test_object_parse_centry_relop() {
   printf("\n--- ocs_object_parse_symbolic (CE_relop) ---\n");
   char label[128];
   int id = 91;

   // T91–T97: every operator is parsed from its text, to be stored with its value
   for (uint32_t op = CMPLXEQ_OP; op <= CMPLXEXCL_OP; op++) {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const char *text = map_op2str(op);

      const auto parsed = ocs_object_parse_symbolic(&alp, ocs_object_symbolic::ce_relop, text);
      snprintf(label, sizeof(label), "relop \"%s\" is accepted and stored as %u", text, op);
      CHECK(id, label, parsed.ok && parsed.store && parsed.value == op);
      id++;
   }

   // T98–T99: "??" (map_op2str() of an out-of-range value) and an unknown text are rejected, nothing is stored
   for (const char *text : {"??", "="}) {
      ocs::tom::ListPtr<ocs::tom::AN> alp;

      const auto parsed = ocs_object_parse_symbolic(&alp, ocs_object_symbolic::ce_relop, text);
      snprintf(label, sizeof(label), "invalid relop \"%s\" is rejected, nothing is stored", text);
      CHECK(id, label, !parsed.ok && !parsed.store);
      id++;
   }
}

// ---------------------------------------------------------------------------
// ocs_object_parse_symbolic — unknown words of a complex  [T119–T127]
//
// CS-3170: an unknown relop, requestable or consumable word is rejected with an
// error naming the value and the attribute, and nothing is stored.
// ---------------------------------------------------------------------------

/**
 * @brief Check that an unknown word of a complex attribute is reported and not stored
 */
static void test_object_parse_centry_unknown_word() {
   printf("\n--- ocs_object_parse_symbolic (unknown words of a complex) ---\n");
   struct {
      ocs_object_symbolic kind;
      const char *attribute;
      const char *value;
   } cases[] = {
      {ocs_object_symbolic::ce_relop, "relop", "=~"},
      {ocs_object_symbolic::ce_requestable, "requestable", "maybe"},
      {ocs_object_symbolic::ce_consumable, "consumable", "often"},
   };
   char label[160];
   int id = 119;

   for (const auto &c : cases) {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto parsed = ocs_object_parse_symbolic(&alp, c.kind, c.value);

      snprintf(label, sizeof(label), "%s \"%s\" is rejected", c.attribute, c.value);
      CHECK(id, label, !parsed.ok); id++;
      snprintf(label, sizeof(label), "%s \"%s\": nothing is stored", c.attribute, c.value);
      CHECK(id, label, !parsed.store); id++;

      char expected[256];
      snprintf(expected, sizeof(expected), MSG_CENTRY_UNKNOWNVALUE_SS, c.value, c.attribute);
      bool reported = false;
      if (alp) {
         for (const auto answer : *alp) {
            const char *text = answer.get<AN_text>();
            reported = reported || (answer.get<AN_quality>() == ANSWER_QUALITY_ERROR && text != nullptr &&
                                    strncmp(text, expected, strlen(expected)) == 0);
         }
      }
      snprintf(label, sizeof(label), "%s \"%s\": the error names the value and the attribute", c.attribute,
               c.value);
      CHECK(id, label, reported); id++;
   }
}

// ---------------------------------------------------------------------------
// ocs_object_append_field / ocs_object_parse_field — attribute lists  [T75–T90]
// ---------------------------------------------------------------------------
// The generic round trip over the spooling records (test_spool_utilities) writes and reads a default element, so
// it never sees the cluster queue attribute lists, whose text is parsed into a sub-list and written back from it.

/**
 * @brief Parse a text into the value field of a cluster queue attribute and write it back, twice
 *
 * The text written for `input` must be `expected`, and `expected` parsed again must be written as itself, so the
 * written form is stable across a spool write and read.
 *
 * @tparam F the value field of the attribute type, e.g. ASTRLIST_value
 * @param input the text an administrator writes
 * @param expected the text the field is written as after parsing `input`
 * @return true if both texts parse and both are written as `expected`
 */
template <auto F>
static bool ocs_attr_value_round_trip(const char *input, const char *expected) {
   using T = typename ocs::tom::FieldTraits<F>::Type;

   bool ok = true;
   const char *text = input;
   for (int pass = 0; pass < 2 && ok; pass++) {
      // a copy: the parser of a complex entry list splits its argument in place
      std::string buffer{text};
      auto attr = ocs::tom::ElementPtr<T>::create();
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      std::string written;

      ok = ocs_object_parse_field<F>(attr.get(), &alp, buffer.data());
      const char *result = ok ? ocs_object_append_field<F>(written, attr.get()).c_str() : nullptr;
      ok = result != nullptr && strcmp(result, expected) == 0;
      if (!ok) {
         printf("   %s: \"%s\" written as \"%s\", expected \"%s\"\n", ocs::tom::field_name(static_cast<int>(F)), text,
                result != nullptr ? result : "<parse error>", expected);
      }

      text = expected;
   }
   return ok;
}

/** @brief The attribute lists survive the typed parse and write: NONE, one entry, several entries [T75–T90] */
static void test_attr_value_round_trip() {
   printf("\n--- attribute lists: parse and write ---\n");

   // string lists (e.g. pe_list): names separated by blanks or commas, written separated by blanks
   CHECK(75, "ASTRLIST NONE", ocs_attr_value_round_trip<ASTRLIST_value>("NONE", "NONE"));
   CHECK(76, "ASTRLIST one entry", ocs_attr_value_round_trip<ASTRLIST_value>("make", "make"));
   CHECK(77, "ASTRLIST several entries", ocs_attr_value_round_trip<ASTRLIST_value>("make,mpi smp", "make mpi smp"));

   // user set lists (user_lists, xuser_lists)
   CHECK(78, "AUSRLIST NONE", ocs_attr_value_round_trip<AUSRLIST_value>("NONE", "NONE"));
   CHECK(79, "AUSRLIST one entry", ocs_attr_value_round_trip<AUSRLIST_value>("arusers", "arusers"));
   CHECK(80, "AUSRLIST several entries",
         ocs_attr_value_round_trip<AUSRLIST_value>("arusers,deadlineusers staff", "arusers deadlineusers staff"));

   // project lists (projects, xprojects)
   CHECK(81, "APRJLIST NONE", ocs_attr_value_round_trip<APRJLIST_value>("NONE", "NONE"));
   CHECK(82, "APRJLIST one entry", ocs_attr_value_round_trip<APRJLIST_value>("prj1", "prj1"));
   CHECK(83, "APRJLIST several entries", ocs_attr_value_round_trip<APRJLIST_value>("prj1, prj2", "prj1 prj2"));

   // complex entry lists (load_thresholds, complex_values): name=value pairs, written separated by commas
   CHECK(84, "ACELIST NONE", ocs_attr_value_round_trip<ACELIST_value>("NONE", "NONE"));
   CHECK(85, "ACELIST one entry", ocs_attr_value_round_trip<ACELIST_value>("np_load_avg=1.75", "np_load_avg=1.75"));
   CHECK(86, "ACELIST several entries",
         ocs_attr_value_round_trip<ACELIST_value>("h_vmem=1G, arch=lx-amd64", "h_vmem=1G,arch=lx-amd64"));

   // subordinate lists: queue wise with thresholds, and slot wise
   CHECK(87, "ASOLIST NONE", ocs_attr_value_round_trip<ASOLIST_value>("NONE", "NONE"));
   CHECK(88, "ASOLIST one entry", ocs_attr_value_round_trip<ASOLIST_value>("A.q=3", "A.q=3"));
   CHECK(89, "ASOLIST several entries, queue wise",
         ocs_attr_value_round_trip<ASOLIST_value>("A.q=3,B.q=4", "A.q=3, B.q=4"));
   CHECK(90, "ASOLIST several entries, slot wise",
         ocs_attr_value_round_trip<ASOLIST_value>("slots=4(A.q:1:lr, B.q:2)", "slots=4(A.q:1:lr, B.q:2:sr)"));
}

/**
 * @brief Parse a complex entry list and render its entries as `name=value`, a name alone for an entry without value
 *
 * @param input the text to parse
 * @return the entries separated by commas, `NONE` for no entries, `<parse error>` if the text is refused
 */
static std::string ocs_celist_entries(const char *input) {
   std::string buffer{input};
   auto attr = ocs::tom::ElementPtr<ocs::tom::ACELIST>::create();
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   if (!ocs_object_parse_field<ACELIST_value>(attr.get(), &alp, buffer.data())) {
      return "<parse error>";
   }
   std::string out;
   for (const auto ce : attr->get<ACELIST_value>()) {
      if (!out.empty()) {
         out.push_back(',');
      }
      out.append(ce.get<CE_name>());
      if (const char *value = ce.get<CE_stringval>(); value != nullptr) {
         out.push_back('=');
         out.append(value);
      }
   }
   return out.empty() ? std::string{"NONE"} : out;
}

/**
 * @brief A complex entry list of a cluster queue takes names alone and refuses entries it cannot read [T147–T153]
 *
 * CS-3718: the entries were read as alternating names and values, so `a,b` became `a=b` and a single name was
 * a parse error, which made qconf -dattr remove only the first of several names.
 */
static void test_celist_bare_names() {
   printf("\n--- complex entry lists: names alone (CS-3718) ---\n");

   auto expect = [](const char *input, const char *expected) {
      const std::string got = ocs_celist_entries(input);
      if (got != expected) {
         printf("   \"%s\" parsed as \"%s\", expected \"%s\"\n", input, got.c_str(), expected);
      }
      return got == expected;
   };
   CHECK(147, "two names alone are two entries without value", expect("mem_free,mem_used", "mem_free,mem_used"));
   CHECK(148, "one name alone is one entry without value", expect("mem_used", "mem_used"));
   CHECK(149, "pairs and names, separated by commas and blanks",
         expect("np_load_avg=1.75, mem_free mem_used=1G", "np_load_avg=1.75,mem_free,mem_used=1G"));
   CHECK(150, "a value may hold a \"=\"", expect("a=b=c", "a=b=c"));
   CHECK(151, "an empty name is refused", expect("=1G", "<parse error>"));
   CHECK(152, "an empty value is refused", expect("mem_used=", "<parse error>"));
   CHECK(153, "a text without entries is refused, UNDEFINED is no entries",
         expect(" , ", "<parse error>") && expect("UNDEFINED", "NONE"));
}

// ---------------------------------------------------------------------------
// object_get_type_name, object_unpack_elem_verify, ocs_object_find_repeated_keys, ocs_object_list_add_unique
// on raw handles  [T107–T118]
// ---------------------------------------------------------------------------

/**
 * @brief object_get_type_name() names an object by the primary key its descriptor holds [T107–T109]
 * @param queue a queue instance
 */
static void test_object_get_type_name(const ocs::tom::ConstElement<ocs::tom::QU> queue) {
   printf("\n--- object_get_type_name ---\n");

   CHECK(107, "queue instance → \"QINSTANCE\"", strcmp(object_get_type_name(queue), "QINSTANCE") == 0);
   CHECK(108, "nullptr → \"unknown\"", strcmp(object_get_type_name(nullptr), "unknown") == 0);

   auto st = ocs::tom::ElementPtr<ocs::tom::ST>::create();
   CHECK(109, "an element of no registered object type → \"unknown\"",
         strcmp(object_get_type_name(*st), "unknown") == 0);
}

/**
 * @brief Pack an element and read it back through object_unpack_elem_verify()
 *
 * @param ep the element to pack
 * @param descr the type the unpacked element is checked against
 * @param answer_list receives the errors of object_unpack_elem_verify()
 * @param back receives the unpacked element, empty if it was rejected
 * @return the result of object_unpack_elem_verify(), false if packing failed
 */
static bool unpack_verify_roundtrip(const ocs::tom::ConstRawElement ep, const ocs::tom::FieldDescr *descr,
                                    ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::RawElementPtr *back) {
   bool ret = false;
   back->reset();
   sge_pack_buffer pb;
   if (ocs::tom::try_init_buffer(&pb, 1024, false, false) == PACK_SUCCESS) {
      bool packed = true;
      try {
         ocs::tom::pack_elem(&pb, ep, nullptr, 0);
      } catch (const ocs::tom::PackException &) {
         packed = false;
      }
      if (packed) {
         char *buf = ocs::uti::c_alloc_uninit<char>(pb.bytes_used);
         memcpy(buf, pb.bytes.data(), pb.bytes_used);
         sge_pack_buffer in;
         // the buffer takes buf over on every path, also when the header is refused
         if (ocs::tom::try_init_buffer_from(&in, buf, pb.bytes_used, false) == PACK_SUCCESS) {
            // object_unpack_elem_verify() hands the element out through a raw out-parameter
            ocs::tom::ElementData *raw_back = nullptr;
            ret = object_unpack_elem_verify(answer_list, &in, &raw_back, descr);
            *back = ocs::tom::RawElementPtr(raw_back);
         }
         ocs::tom::clear_buffer(&in);
      }
      ocs::tom::clear_buffer(&pb);
   }
   return ret;
}

/**
 * @brief object_unpack_elem_verify() hands out a verified element and frees a rejected one [T110–T112]
 * @param queue a queue instance whose sub-lists are of their model types
 */
static void test_object_unpack_elem_verify(const ocs::tom::ConstElement<ocs::tom::QU> queue) {
   printf("\n--- object_unpack_elem_verify ---\n");

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::RawElementPtr back;
   const bool accepted = unpack_verify_roundtrip(queue, ocs::tom::QU::descriptor.e, &alp, &back);
   CHECK(110, "queue checked as QU → true, the element is handed out",
         accepted && back && back->descr() == ocs::tom::QU::descriptor.e && !alp);
   back.reset();

   const bool rejected = !unpack_verify_roundtrip(queue, ocs::tom::JB::descriptor.e, &alp, &back);
   CHECK(111, "queue checked as JB → false, the element is freed, one error",
         rejected && !back && alp && alp->size() == 1);
   alp.reset();

   ocs::tom::ElementData *none = nullptr;
   CHECK(112, "no pack buffer → false, one error",
         !object_unpack_elem_verify(&alp, nullptr, &none, ocs::tom::QU::descriptor.e) && none == nullptr && alp &&
         alp->size() == 1);
}

/**
 * @brief ocs_object_find_repeated_keys() reports each repetition with its list, attribute, key and path
 *        [T113–T115]
 */
static void test_object_find_repeated_keys() {
   printf("\n--- ocs_object_find_repeated_keys ---\n");

   // a list with a repeated key on purpose; a debug build refuses it already at the append (N-H-18)
   const ocs::tom::UniqueCheckSuspension suspension;
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   auto env = ocs::tom::ListPtr<ocs::tom::VA>::create("env");
   env->emplace_back<VA_variable>("A");
   env->emplace_back<VA_variable>("B");
   job->set<JB_env_list>(std::move(env));

   std::vector<ocs::RepeatedKey> found;
   ocs_object_find_repeated_keys(*job, found);
   CHECK(113, "distinct variables → nothing found", found.empty());

   ocs::tom::ListData *job_env = job->get<JB_env_list>();
   ocs::tom::emplace_back<VA_variable>(&job_env, "A");
   ocs::tom::emplace_back<VA_variable>(&job_env, "A");
   ocs_object_find_repeated_keys(*job, found);
   CHECK(114, "\"A\" three times → two entries naming the list, VA_variable and the path JB_env_list",
         found.size() == 2 && found[0].list.raw() == job_env && found[0].nm == VA_variable && found[0].key == "A" &&
         found[0].path == "JB_env_list" && found[1].key == "A");

   found.clear();
   ocs_object_find_repeated_keys(nullptr, found);
   CHECK(115, "nullptr → nothing found", found.empty());
}

/**
 * @brief ocs_object_list_add_unique() on lists without a key: appended, or dropped for another layout, as
 *        lAddList() did [T116–T118]
 */
static void test_object_list_add_unique_layouts() {
   printf("\n--- ocs_object_list_add_unique, lists without a key ---\n");

   // ST has no unique string attribute, so its lists are appended as they are
   ocs::tom::ListData *target = nullptr;
   ocs::tom::emplace_back<ST_name>(&target, "a");
   ocs::tom::ListData *more = nullptr;
   ocs::tom::emplace_back<ST_name>(&more, "a");
   ocs_object_list_add_unique(&target, &more);
   CHECK(116, "same layout → appended, the source is consumed",
         more == nullptr && ocs::tom::size(target) == 2);

   ocs::tom::ListData *created = nullptr;
   ocs::tom::ListData *source = nullptr;
   ocs::tom::emplace_back<ST_name>(&source, "b");
   ocs_object_list_add_unique(&created, &source);
   CHECK(117, "no target → created with the source's elements", source == nullptr && ocs::tom::size(created) == 1);
   ocs::tom::free_raw_list(created);

   // a reduced list of the same type has another layout: as lAddList() it is not joined, but freed
   const auto what = ocs::tom::what<ST_name>();
   ocs::tom::RawListPtr reduced = ocs::tom::select(target, nullptr, what.get());
   ocs::tom::ListData *reduced_raw = reduced.release();
   ocs_object_list_add_unique(&target, &reduced_raw);
   CHECK(118, "another layout → nothing appended, the source is consumed",
         reduced_raw == nullptr && ocs::tom::size(target) == 2);
   ocs::tom::free_raw_list(target);
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks of this module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
/**
 * @brief The int, long and double parsers take one number only (CS-3423) [T133-T135]
 *
 * `%d`, `%ld` and `%lf` took the leading number of "12abc" and overflowed silently; the parsers are strict now,
 * like the unsigned ones.
 *
 * @return nothing; CHECK records the results
 */
static void test_object_parse_numbers_strict() {
   printf("\n--- ocs_object_parse_int32/int64/double: strict (CS-3423) ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const bool int_ok = ocs_object_parse_int32(&alp, " -12 ") == -12 && !ocs_object_parse_int32(&alp, "12abc") &&
                       !ocs_object_parse_int32(&alp, "2147483648") && !ocs_object_parse_int32(&alp, "");
   CHECK(133, "int: a number is parsed, trailing text, overflow and an empty text are errors", int_ok);
   const bool long_ok = ocs_object_parse_int64(&alp, "-9223372036854775808") == INT64_MIN &&
                        !ocs_object_parse_int64(&alp, "5 6") && !ocs_object_parse_int64(&alp, "9223372036854775808");
   CHECK(134, "long: a number is parsed, trailing text and overflow are errors", long_ok);
   const bool double_ok = ocs_object_parse_double(&alp, "1.5") == 1.5 && !ocs_object_parse_double(&alp, "1.5x") &&
                          !ocs_object_parse_double(&alp, "1e99999");
   CHECK(135, "double: a number is parsed, trailing text and overflow are errors", double_ok);
}

/**
 * @brief Does an unsigned parser refuse a text with the given message?
 * @param parsed whether the parser returned a value
 * @param alp the answer list of the call, reset here
 * @param message the message format, with one `%s` for the text
 * @param input the text that was parsed
 * @return true if no value came back and the error is @p message for @p input
 */
static bool refused_with(const bool parsed, ocs::tom::ListPtr<ocs::tom::AN> &alp, const char *message,
                         const char *input) {
   char expected[1024];
   snprintf(expected, sizeof(expected), message, input);
   const char *const text = alp != nullptr && alp->size() > 0 ? alp->front().get<AN_text>() : nullptr;
   const bool ok = !parsed && text != nullptr && strncmp(text, expected, strlen(expected)) == 0;
   alp.reset();
   return ok;
}

/**
 * @brief The uint32 and uint64 parsers take one decimal number only (CS-3464) [T136-T145]
 *
 * strtod() took "1e3", "5.0", "0x10" and "nan" and cast a value beyond the range undefined. The writers print these
 * fields with `%u` and `%lu`, so every spooled value still parses; `-1` keeps its message, the testsuite expects it.
 */
static void test_object_parse_unsigned_strict() {
   printf("\n--- ocs_object_parse_uint32/uint64: strict (CS-3464) ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   CHECK(136, "uint32: writer forms \"0\", \"4294967295\" and the empty text (0) parse",
         ocs_object_parse_uint32(&alp, "0") == 0U && ocs_object_parse_uint32(&alp, "4294967295") == 4294967295U &&
         ocs_object_parse_uint32(&alp, "") == 0U && alp == nullptr);
   CHECK(137, "uint64: writer form \"18446744073709551615\" parses (strtod() refused it)",
         ocs_object_parse_uint64(&alp, "18446744073709551615") == UINT64_MAX && alp == nullptr);
   CHECK(138, "uint32: \"-1\" is no uint32_t value, as before",
         refused_with(ocs_object_parse_uint32(&alp, "-1").has_value(), alp,
                      MSG_OBJECT_VALUENOTULONG_S, "-1"));
   CHECK(139, "uint32: \"1e3\" and \"5.0\" are no uint32_t value (strtod() took them)",
         refused_with(ocs_object_parse_uint32(&alp, "1e3").has_value(), alp,
                      MSG_OBJECT_VALUENOTULONG_S, "1e3") &&
         refused_with(ocs_object_parse_uint32(&alp, "5.0").has_value(), alp,
                      MSG_OBJECT_VALUENOTULONG_S, "5.0"));
   CHECK(140, "uint32: \"4294967296\" is no uint32_t value (was an undefined cast)",
         refused_with(ocs_object_parse_uint32(&alp, "4294967296").has_value(), alp,
                      MSG_OBJECT_VALUENOTULONG_S, "4294967296"));
   CHECK(141, "uint32: \"nan\" is no number (strtod() took it)",
         refused_with(ocs_object_parse_uint32(&alp, "nan").has_value(), alp,
                      MSG_ULONG_INCORRECTSTRING, "nan"));
   CHECK(142, "uint32: \"12abc\" is no number",
         refused_with(ocs_object_parse_uint32(&alp, "12abc").has_value(), alp,
                      MSG_ULONG_INCORRECTSTRING, "12abc"));
   CHECK(143, "uint64: \"18446744073709551616\" and \"0x10\" are no uint32_t value",
         refused_with(ocs_object_parse_uint64(&alp, "18446744073709551616").has_value(), alp,
                      MSG_OBJECT_VALUENOTULONG_S, "18446744073709551616") &&
         refused_with(ocs_object_parse_uint64(&alp, "0x10").has_value(), alp, MSG_OBJECT_VALUENOTULONG_S, "0x10"));
   CHECK(144, "uint32: blanks around the number and a leading \"+\" are accepted",
         ocs_object_parse_uint32(&alp, " 5 ") == 5U && ocs_object_parse_uint32(&alp, "+5") == 5U &&
         ocs_object_parse_uint32(&alp, "5\n") == 5U && alp == nullptr);
   CHECK(145, "uint32: \"1e400\" is no uint32_t value, not text",
         refused_with(ocs_object_parse_uint32(&alp, "1e400").has_value(), alp,
                      MSG_OBJECT_VALUENOTULONG_S, "1e400"));
}

/**
 * @brief XML of a list whose entries differ in attributes and in printing (CS-3537)
 *
 * Each entry of the list is written with its own tag and its own attributes only: an entry without
 * attributes takes nothing over from the entry before, an entry that is not printed itself is wrapped into
 * the list's name, and the entry after it is written with its own tag again.
 *
 * @return nothing
 */
static void test_xml_list_entries_independent() {
   printf("\n--- lWriteListXML_: entries independent ---\n");

   auto entries = ocs::tom::ListPtr<ocs::tom::XMLE>::create("entries");
   const auto first = xml_append_Attr_S(*entries, "first", "v1");
   xml_addAttribute(first, "a", "1");
   xml_append_Attr_S(*entries, "second", "v2");
   // an entry that is not printed itself: wrapped into the list name, its nested list inside
   auto nested = ocs::tom::ListPtr<ocs::tom::XMLE>::create("nested");
   xml_append_Attr_S(*nested, "third", "v3");
   auto hidden = ocs::tom::ElementPtr<ocs::tom::XMLE>::create();
   hidden->set<XMLE_Print>(false);
   hidden->set<XMLE_List>(std::move(nested));
   entries->push_back(std::move(hidden));
   xml_append_Attr_S(*entries, "fourth", "v4");

   auto outer = ocs::tom::ElementPtr<ocs::tom::XMLE>::create();
   outer->set<XMLE_Print>(false);
   outer->set<XMLE_List>(std::move(entries));

   std::ostringstream os;
   lWriteElemXMLTo(*outer, os);
   printf("%s", os.str().c_str());
   CHECK(146, "every entry has its own tag and attributes, an entry not printed is wrapped into the list name",
         os.str() == "<first a=\"1\">v1</first>\n<second>v2</second>\n<entries>\n  <third>v3</third>\n</entries>\n"
                     "<fourth>v4</fourth>\n");
}

/**
 * @brief Run the checks of the object utility functions
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_sgeobj_object");

   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_sgeobj_object");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }

   // suppress sge_log stderr output emitted by functions under test
   component_set_daemonized(true);

   ocs::module_test::install_gcs_model();

   auto queue = ocs::tom::ElementPtr<ocs::tom::QU>::create();
   auto st_list = ocs::tom::ListPtr<ocs::tom::ST>::create("st_list");
   st_list->emplace_back<ST_name>("test pe");

   test_object_has_type(*queue);
   test_object_get_type(*queue);
   test_object_get_subtype();
   test_object_get_primary_key();
   test_object_get_name();
   test_ocs_object_name_prefix();
   test_object_type_get_name();
   test_object_name_get_type();
   test_object_type_get_descr_and_key();
   test_object_type_dispatch();
   test_object_verify_structure(*queue, *st_list);
   test_object_list_verify_structure(*st_list);
   test_object_name_get_type_extended();
   test_object_has_differences();
   test_object_list_has_differences();
   test_object_verify_field_constraints();
   test_object_verify_name();
   test_spooled_job_of_shorter_type();
   test_pack_type_roundtrip();
   test_pack_elem_errors();
   test_object_parse_centry_relop();
   test_object_parse_centry_unknown_word();
   test_attr_value_round_trip();
   test_celist_bare_names();
   test_object_get_type_name(*queue);
   // a fresh queue: the fixture above holds a deliberately wrong sub-list since T37
   const auto fresh_queue = ocs::tom::ElementPtr<ocs::tom::QU>::create();
   test_object_unpack_elem_verify(*fresh_queue);
   test_object_find_repeated_keys();
   test_object_list_add_unique_layouts();
   test_object_parse_numbers_strict();
   test_object_parse_unsigned_strict();
   test_xml_list_entries_independent();

   queue.reset();
   st_list.reset();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
