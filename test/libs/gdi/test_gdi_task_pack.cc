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
 * @brief The wire format of a GDI task: the bytes ocs::gdi::Packet writes and reads
 *
 * The task is packed by Packet::pack_task() and compared byte for byte with the
 * bytes the primitive functions write for the same parts in the order of the
 * protocol: three integers, pack_list() of the data list and of the answer
 * list, pack_where(), pack_what() and the has-next integer. A GET of an
 * external client selects straight into the buffer; its bytes are compared with
 * select_pack() into a buffer. Packet::unpack() reads them back, and packing
 * what it read gives the same bytes again.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_string.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_PackCore.h"
#include "tom/ocs_Raw.h"
#include "tom/ocs_Select.h"

#include "gdi/ocs_gdi_Packet.h"
#include "gdi/ocs_gdi_Task.h"

#include "ocs_test_model.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about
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

/**
 * @brief Whether two pack buffers hold the same bytes
 * @param a the first buffer
 * @param b the second buffer
 * @return true if both have the same number of bytes and the same bytes
 */
static bool
same_bytes(const sge_pack_buffer *a, const sge_pack_buffer *b) {
   return a->bytes_used == b->bytes_used && memcmp(a->bytes.data(), b->bytes.data(), a->bytes_used) == 0;
}

/**
 * @brief A list of ST with three names
 * @return the owner of the list
 */
static ocs::tom::ListPtr<ocs::tom::ST>
make_data() {
   auto list = ocs::tom::ListPtr<ocs::tom::ST>::create("test data");
   list->emplace_back<ST_name>("alpha");
   list->emplace_back<ST_name>("beta");
   list->emplace_back<ST_name>("gamma");
   return list;
}

/**
 * @brief A task with data, an answer, a condition and a selection
 * @return the task, owned by the caller
 */
static ocs::gdi::Task *
make_full_task() {
   ocs::tom::ListPtr<ocs::tom::AN> answers;
   answer_list_add(&answers, "first answer", STATUS_OK, ANSWER_QUALITY_INFO);
   return new ocs::gdi::Task(ocs::gdi::Target::US_LIST, ocs::gdi::Command::MOD,
                             ocs::gdi::SubCommand::RETURN_NEW_VERSION, ocs::tom::RawListPtr(make_data()),
                             std::move(answers),
                             ocs::tom::RawWherePtr((ocs::tom::field<ST_name>() == "beta").release()),
                             ocs::tom::RawWhatPtr(ocs::tom::what<ST_name>().release()));
}

/**
 * @brief Pack a task part by part with the primitive functions, in the order of the protocol
 * @param pb the buffer to append to
 * @param task the task
 * @param has_next whether another task follows
 * @return true if every primitive succeeded
 */
static bool
reference_pack_task(sge_pack_buffer *pb, const ocs::gdi::Task *task, const bool has_next) {
   if (ocs::tom::try_put_uint32(pb, static_cast<uint32_t>(task->command)) != PACK_SUCCESS ||
       ocs::tom::try_put_uint32(pb, static_cast<uint32_t>(task->sub_command)) != PACK_SUCCESS ||
       ocs::tom::try_put_uint32(pb, static_cast<uint32_t>(task->target)) != PACK_SUCCESS) {
      return false;
   }
   try {
      ocs::tom::pack_list(pb, task->data_list, nullptr, 0);
      ocs::tom::pack_list(pb, task->answer_list.get(), nullptr, 0);
      ocs::tom::pack_where(pb, task->condition.get());
      ocs::tom::pack_what(pb, task->enumeration.get());
   } catch (const ocs::tom::PackException &) {
      return false;
   }
   return ocs::tom::try_put_uint32(pb, has_next ? 1 : 0) == PACK_SUCCESS;
}

/** @brief A full task and an empty one: Packet::pack_task() writes the bytes of the primitives [T01–T02] */
static void
test_pack_task_bytes() {
   printf("\n--- pack_task against the primitives ---\n");

   ocs::gdi::Packet packet;
   packet.append_task(make_full_task());
   packet.append_task(new ocs::gdi::Task());

   sge_pack_buffer pb;
   sge_pack_buffer ref;
   ocs::tom::try_init_buffer(&pb, 0, false, false);
   ocs::tom::try_init_buffer(&ref, 0, false, false);

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const bool packed = packet.pack_task(packet.tasks[0], &alp, &pb, true);
   const bool ref_packed = reference_pack_task(&ref, packet.tasks[0], true);
   // T01: data list, answer list, condition and selection
   CHECK(1, "full task: the same bytes as the primitives", packed && ref_packed && same_bytes(&pb, &ref));

   const bool packed_empty = packet.pack_task(packet.tasks[1], &alp, &pb, false);
   const bool ref_packed_empty = reference_pack_task(&ref, packet.tasks[1], false);
   // T02: no data list, no answer list, no condition, no selection
   CHECK(2, "empty task after it: the same bytes as the primitives",
         packed_empty && ref_packed_empty && same_bytes(&pb, &ref));

   ocs::tom::clear_buffer(&pb);
   ocs::tom::clear_buffer(&ref);
}

/** @brief A GET of an external client selects from the master list straight into the buffer [T03–T05] */
static void
test_select_pack_bytes() {
   printf("\n--- select straight into the buffer ---\n");

   // the list the task borrows, as qmaster lends it the master list
   const auto source = make_data();
   ocs::tom::RawWherePtr where((ocs::tom::field<ST_name>() == "beta").release());
   ocs::tom::RawWhatPtr what(ocs::tom::what<ST_name>().release());

   ocs::gdi::Packet packet;
   auto *task = new ocs::gdi::Task(ocs::gdi::Target::US_LIST, ocs::gdi::Command::GET, ocs::gdi::SubCommand::NONE,
                                   {}, {}, ocs::tom::clone(where.get()), ocs::tom::clone(what.get()));
   task->data_list = source.get();
   task->do_select_pack_simultaneous = true;
   packet.append_task(task);

   sge_pack_buffer pb;
   sge_pack_buffer ref;
   ocs::tom::try_init_buffer(&pb, 0, false, false);
   ocs::tom::try_init_buffer(&ref, 0, false, false);

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const bool packed = packet.pack_task(task, &alp, &pb, false);

   // T03: the borrowed list is given back, the condition and the selection are spent
   CHECK(3, "the borrowed list is no longer held, condition and selection are freed",
         task->data_list == nullptr && !task->condition && !task->enumeration);

   // the reference, independent of select_pack() that pack_task() uses: the selection made by select_as() and
   // packed by pack_list() (the same bytes, see test_tom_core_select_pack), then the answer list pack_task() completed
   bool ref_packed = ocs::tom::try_put_uint32(&ref, static_cast<uint32_t>(task->command)) == PACK_SUCCESS &&
                     ocs::tom::try_put_uint32(&ref, static_cast<uint32_t>(task->sub_command)) == PACK_SUCCESS &&
                     ocs::tom::try_put_uint32(&ref, static_cast<uint32_t>(task->target)) == PACK_SUCCESS;
   try {
      const ocs::tom::RawListPtr selected =
         ocs::tom::select_as("", source.get(), where.get(), what.get(), ocs::tom::Hashing::On);
      ocs::tom::pack_list(&ref, selected.get(), nullptr, 0);
      ocs::tom::pack_list(&ref, task->answer_list.get(), nullptr, 0);
      ocs::tom::pack_where(&ref, nullptr);
      ocs::tom::pack_what(&ref, nullptr);
   } catch (const ocs::tom::PackException &) {
      ref_packed = false;
   }
   ref_packed = ref_packed && ocs::tom::try_put_uint32(&ref, 0) == PACK_SUCCESS;

   // T04: the bytes of a select into the buffer
   CHECK(4, "selected task: the same bytes as select_as(), pack_list() and the primitives",
         packed && ref_packed && same_bytes(&pb, &ref));

   // T05: the source list is untouched
   CHECK(5, "the borrowed list keeps its three elements", source->size() == 3);

   ocs::tom::clear_buffer(&pb);
   ocs::tom::clear_buffer(&ref);
}

/**
 * @brief A read buffer over a copy of the first bytes of a written one
 * @param from the written buffer
 * @param size how many of its bytes
 * @param to the buffer to initialise; owns the copy afterwards
 * @return true on success
 */
static bool
read_buffer_of(const sge_pack_buffer *from, const size_t size, sge_pack_buffer *to) {
   auto *bytes = ocs::uti::c_alloc_uninit<char>(size);
   memcpy(bytes, from->bytes.data(), size);
   return ocs::tom::try_init_buffer_from(to, bytes, static_cast<uint32_t>(size), false) == PACK_SUCCESS;
}

/** @brief Packet::unpack() reads a packet back, and packing it again gives the same bytes [T06–T08] */
static void
test_unpack_roundtrip() {
   printf("\n--- unpack and pack again ---\n");

   ocs::gdi::Packet packet;
   packet.append_task(make_full_task());
   packet.append_task(new ocs::gdi::Task());
   packet.append_task(make_full_task());

   sge_pack_buffer pb;
   ocs::tom::try_init_buffer(&pb, 0, false, false);
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const bool packed = packet.pack(&alp, &pb);

   sge_pack_buffer in;
   ocs::gdi::Packet back;
   const bool in_ok = packed && read_buffer_of(&pb, pb.bytes_used, &in);
   const bool read = in_ok && back.unpack(&alp, &in);
   if (in_ok) {
      ocs::tom::clear_buffer(&in);
   }

   // T06: three tasks with their parts
   CHECK(6, "three tasks read back with data, condition and selection",
         read && back.tasks.size() == 3 && ocs::tom::ConstRawList(back.tasks[0]->data_list).size() == 3 &&
         back.tasks[0]->condition && back.tasks[0]->enumeration && back.tasks[1]->data_list == nullptr &&
         !back.tasks[1]->condition && back.tasks[2]->answer_list->size() == 1);

   sge_pack_buffer again;
   ocs::tom::try_init_buffer(&again, 0, false, false);
   const bool repacked = read && back.pack(&alp, &again);

   // T07: the same bytes again
   CHECK(7, "packing what was read gives the same bytes", repacked && same_bytes(&pb, &again));

   // T08: a packet cut off inside the selection of the last task is refused; the task read in part is freed
   sge_pack_buffer cut;
   ocs::gdi::Packet partial;
   ocs::tom::ListPtr<ocs::tom::AN> cut_alp;
   const bool cut_ok = packed && read_buffer_of(&pb, pb.bytes_used - 8, &cut);
   const bool cut_read = cut_ok && partial.unpack(&cut_alp, &cut);
   if (cut_ok) {
      ocs::tom::clear_buffer(&cut);
   }
   CHECK(8, "a cut-off packet is refused with an answer", cut_ok && !cut_read && cut_alp);

   ocs::tom::clear_buffer(&pb);
   ocs::tom::clear_buffer(&again);
}

/**
 * @brief The identity of the sender comes from the pack buffer in full [T09–T10]
 *
 * User and group name of a request may be as long as the pack buffer holds them. Until CS-3576 the packet kept only
 * the first 127 characters, and that prefix was the key for the manager and owner checks.
 *
 * @return nothing; CHECK records the results
 */
static void
test_auth_info() {
   printf("\n--- identity of the sender (CS-3576) ---\n");
   sge_pack_buffer pb;
   const std::string user(200, 'u');
   const std::string group(200, 'g');
   pb.uid = 4711;
   pb.gid = 815;
   sge_strlcpy(pb.username, user.c_str(), sizeof(pb.username));
   sge_strlcpy(pb.groupname, group.c_str(), sizeof(pb.groupname));

   ocs::gdi::Packet packet;
   packet.take_auth_info(&pb);
   CHECK(9, "the packet carries uid and gid of the sender", packet.uid == 4711 && packet.gid == 815);
   CHECK(10, "the packet carries user and group name of 200 characters in full",
         packet.user == user && packet.group == group);
}

/**
 * @brief Run the checks of this module test
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_gdi_task_pack");

   // suppress sge_log stderr output emitted by functions under test
   component_set_daemonized(true);

   ocs::module_test::install_gcs_model();

   test_pack_task_bytes();
   test_select_pack_bytes();
   test_unpack_roundtrip();
   test_auth_info();

   printf("\n%s: %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}
