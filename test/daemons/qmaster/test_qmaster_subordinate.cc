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
 * @brief Which queue instances and tasks suspend on subordinate and calendars suspend (CS-3765)
 *
 * The decision and its effect on the master lists, without a cluster: which subordinates are suspended for a number
 * of used slots, how the suspensions by several superordinate queues are counted, when a signal is due if a queue is
 * suspended for more than one reason, which task slot-wise subordination suspends and resumes, and that the start of
 * sge_qmaster separates the values of the queue instances from what they demand of the jobs.
 *
 * All queue instances are in unknown state, as at the start of sge_qmaster. Signals are not sent then, but they are
 * noted in the queue instance and in the task (pending signal), that is what the test looks at.
 */

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>

#include "uti/ocs_Bits.h"
#include "uti/sge_component.h"
#include "uti/sge_monitor.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_signal.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_Session.h"
#include "sgeobj/sge_calendar.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/sge_subordinate.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_ASOLIST.h"
#include "sgeobj/tom/ocs_tom_ASTR.h"
#include "sgeobj/tom/ocs_tom_AULNG.h"
#include "sgeobj/tom/ocs_tom_CAL.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "sgeobj/tom/ocs_tom_SO.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "evm/sge_event_master.h"

#include "gdi/ocs_gdi_Packet.h"
#include "gdi/ocs_gdi_Task.h"

#include "sge_cqueue_qmaster.h"
#include "sge_qinstance_qmaster.h"
#include "sge_qmaster_timed_event.h"
#include "sge_subordinate_qmaster.h"

#include "ocs_test_cell.h"
#include "ocs_test_model.h"

/// The host of all queue instances
static constexpr const char *HOST = "host1";

/// The session of all changes
static constexpr uint64_t SESSION = ocs::SessionManager::GDI_SESSION_NONE;

static int s_fail = 0;   ///< number of failed checks

/** @def CHECK
 * @brief Assert one condition and record the result
 *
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
 * @brief Add a cluster queue with one queue instance to the master list
 * @param name the name of the cluster queue
 * @param slots the slots of the instance
 * @param used the slots in use
 * @return the queue instance
 */
static ocs::tom::Element<ocs::tom::QU>
add_queue(const char *name, const uint32_t slots, const int used) {
   auto cqueue_ptr = ocs::tom::ElementPtr<ocs::tom::CQ>::create();
   cqueue_ptr->set<CQ_name>(name);
   const auto cqueue = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>().push_back(std::move(cqueue_ptr));

   auto qinstance_ptr = ocs::tom::ElementPtr<ocs::tom::QU>::create();
   qinstance_ptr->set<QU_qname>(name);
   qinstance_ptr->set<QU_qhostname>(ocs::tom::Host(HOST));
   qinstance_ptr->set<QU_full_name>((std::string(name) + "@" + HOST).c_str());
   qinstance_ptr->set<QU_job_slots>(slots);
   qinstance_ptr->get_or_create<QU_resource_utilization>("").emplace_back<RUE_name>("slots");
   qinstance_set_slots_used(*qinstance_ptr, used);
   qinstance_state_set_unknown(*qinstance_ptr, true);
   return cqueue.get_or_create<CQ_qinstances>("").push_back(std::move(qinstance_ptr));
}

/**
 * @brief Add a queue to the subordinate list of a queue instance
 * @param qinstance the superordinate queue instance
 * @param name the name of the subordinate cluster queue
 * @param threshold the used slots which suspend it, 0 for all slots
 * @param slots_sum the slots all queues may use together with slot-wise subordination, otherwise 0
 */
static void
add_subordinate(const ocs::tom::Element<ocs::tom::QU> qinstance, const char *name, const uint32_t threshold,
                const uint32_t slots_sum = 0) {
   const auto so = qinstance.get_or_create<QU_subordinate_list>("").emplace_back<SO_name>(name);
   so.set<SO_threshold>(threshold);
   so.set<SO_slots_sum>(slots_sum);
   so.set<SO_seq_no>(slots_sum > 0 ? 1 : 0);
   so.set<SO_action>(slots_sum > 0 ? SO_ACTION_SR : 0);
}

/**
 * @brief Add a running job with one task to the master list
 * @param job_id the job number
 * @param qinstance the queue instance it runs in
 * @param start_time the start time, it decides which job is the youngest
 * @return the task
 */
static ocs::tom::Element<ocs::tom::JAT>
add_job(const uint32_t job_id, const ocs::tom::Element<ocs::tom::QU> qinstance, const uint64_t start_time) {
   auto job_ptr = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job_ptr->set<JB_job_number>(job_id);
   const auto job = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().push_back(std::move(job_ptr));
   const auto task = job.get_or_create<JB_ja_tasks>("").emplace_back<JAT_task_number>(1);
   task.set<JAT_status>(JRUNNING);
   task.set<JAT_state>(JRUNNING);
   task.set<JAT_start_time>(start_time);
   const auto granted = task.get_or_create<JAT_granted_destin_identifier_list>("")
                           .emplace_back<JG_qname>(qinstance.get<QU_full_name>());
   granted.set<JG_qhostname>(ocs::tom::Host(HOST));
   granted.set<JG_slots>(1);
   return task;
}

/** @brief Give the test new, empty master lists of cluster queues and jobs */
static void
clear_master_lists() {
   auto **cqueues = ocs::DataStore::master_list_slot(SGE_TYPE_CQUEUE);
   ocs::tom::ListPtr<ocs::tom::CQ>::from_typed(*cqueues).reset();
   *cqueues = ocs::tom::ListPtr<ocs::tom::CQ>::create("").release();

   auto **jobs = ocs::DataStore::master_list_slot(SGE_TYPE_JOB);
   ocs::tom::ListPtr<ocs::tom::JB>::from_typed(*jobs).reset();
   *jobs = ocs::tom::ListPtr<ocs::tom::JB>::create("").release();
}

/**
 * @brief The names of the queue instances which a queue instance suspends now
 * @param qinstance the superordinate queue instance
 * @return the names, each followed by a blank
 */
static std::string
suspended_by(const ocs::tom::Element<ocs::tom::QU> qinstance) {
   const auto suspended = qinstance_find_suspended_subordinates(
      qinstance, nullptr, ocs::DataStore::master_list<SGE_TYPE_CQUEUE>());
   std::string names;
   for (const auto so : suspended.get()) {
      names += so.get<SO_name>();
      names += " ";
   }
   return names;
}

/**
 * @brief Take the signal which is due for a queue instance
 * @param qinstance the queue instance
 * @return SGE_SIGSTOP, SGE_SIGCONT or 0; 0 at the next call
 */
static uint32_t
take_signal(const ocs::tom::Element<ocs::tom::QU> qinstance) {
   const uint32_t signal = qinstance.get<QU_pending_signal>();
   qinstance.set<QU_pending_signal>(0);
   return signal;
}

/**
 * @brief Whether a task has a state bit
 * @param task the task
 * @param bit the bit
 * @return true if it is set
 */
static bool
task_has(const ocs::tom::ConstElement<ocs::tom::JAT> task, const uint32_t bit) {
   return ocs::uti::has_all(task.get<JAT_state>(), bit);
}

/** @brief The number of used slots and the threshold decide which subordinates are suspended */
static void
test_decision() {
   printf("\n--- which subordinates are suspended ---\n");
   const auto super = add_queue("super", 3, 0);
   add_queue("one", 1, 0);
   add_queue("two", 1, 0);
   add_queue("full", 1, 0);
   add_subordinate(super, "one", 1);
   add_subordinate(super, "two", 2);
   add_subordinate(super, "full", 0);
   // the host has no instance of this queue
   add_subordinate(super, "elsewhere", 1);

   CHECK(1, "an empty queue suspends nothing", suspended_by(super).empty());
   qinstance_set_slots_used(super, 1);
   CHECK(2, "one slot used: the threshold 1 is reached", suspended_by(super) == "one@host1 ");
   qinstance_set_slots_used(super, 2);
   CHECK(3, "two slots used: the thresholds 1 and 2 are reached", suspended_by(super) == "one@host1 two@host1 ");
   qinstance_set_slots_used(super, 3);
   CHECK(4, "all slots used: also the subordinate without a threshold",
         suspended_by(super) == "one@host1 two@host1 full@host1 ");

   const auto slotwise = add_queue("slotwise", 1, 1);
   add_subordinate(slotwise, "one", 0, 1);
   CHECK(5, "slot-wise subordinates are never suspended as a queue", suspended_by(slotwise).empty());
   clear_master_lists();
}

/**
 * @brief Two superordinate queues suspend one subordinate, it is resumed by the last of them
 * @param monitor the monitoring data of the thread
 */
static void
test_counter(monitoring_t *monitor) {
   printf("\n--- two superordinate queues ---\n");
   const auto cqueues = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto sub = add_queue("sub", 1, 1);
   const auto first = add_queue("first", 1, 1);
   const auto second = add_queue("second", 1, 1);
   add_subordinate(first, "sub", 1);
   add_subordinate(second, "sub", 1);
   const auto task = add_job(1, sub, 1000);

   // what the start of the qmaster does for each superordinate queue instance
   const auto by_first = qinstance_find_suspended_subordinates(first, nullptr, cqueues);
   const auto by_second = qinstance_find_suspended_subordinates(second, nullptr, cqueues);
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, true, by_first.get(), monitor, SESSION);
   CHECK(6, "the first superordinate queue suspends the subordinate one",
         qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == SGE_SIGSTOP);
   CHECK(7, "the job there is suspended", task_has(task, JSUSPENDED_ON_SUBORDINATE));
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, true, by_second.get(), monitor, SESSION);
   CHECK(8, "the second one is counted and sends no further signal",
         sub.get<QU_suspended_on_subordinate>() == 2 && take_signal(sub) == 0);

   cqueue_list_x_on_subordinate_so(cqueues, nullptr, false, by_first.get(), monitor, SESSION);
   CHECK(9, "the subordinate queue stays suspended when one of them is empty",
         qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == 0);
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, false, by_second.get(), monitor, SESSION);
   CHECK(10, "it is resumed when both are empty",
         !qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == SGE_SIGCONT);
   CHECK(11, "the job there runs again", !task_has(task, JSUSPENDED_ON_SUBORDINATE));
   clear_master_lists();
}

/**
 * @brief Create a calendar which has the same state all the time
 * @param week the week calendar
 * @return the calendar
 */
static ocs::tom::ElementPtr<ocs::tom::CAL>
make_calendar(const char *week) {
   auto calendar = ocs::tom::ElementPtr<ocs::tom::CAL>::create();
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   calendar->set<CAL_name>("cal");
   calendar->set<CAL_year_calendar>("NONE");
   calendar->set<CAL_week_calendar>(week);
   calendar_parse_year(*calendar, &answer_list);
   calendar_parse_week(*calendar, &answer_list);
   return calendar;
}

/**
 * @brief A signal is due only when the first reason for a suspension comes or the last one goes
 * @param monitor the monitoring data of the thread
 */
static void
test_several_reasons(monitoring_t *monitor) {
   printf("\n--- calendar, subordinate and manual suspend together ---\n");
   const auto cqueues = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto open = make_calendar("NONE");
   const auto suspended = make_calendar("mon-sun=0-24=suspended");
   const auto disabled = make_calendar("mon-sun=0-24=off");
   const auto sub = add_queue("sub", 1, 1);
   const auto super = add_queue("super", 1, 1);
   add_subordinate(super, "sub", 1);
   const auto by_super = qinstance_find_suspended_subordinates(super, nullptr, cqueues);

   qinstance_change_state_on_calendar(sub, *suspended, monitor, SESSION);
   CHECK(12, "the calendar suspends the queue",
         qinstance_state_is_cal_suspended(sub) && take_signal(sub) == SGE_SIGSTOP);
   qinstance_change_state_on_calendar(sub, *suspended, monitor, SESSION);
   CHECK(13, "no signal when the calendar state is the same as before", take_signal(sub) == 0);
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, true, by_super.get(), monitor, SESSION);
   CHECK(14, "suspended on subordinate as well, without a signal",
         qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == 0);
   qinstance_change_state_on_calendar(sub, *open, monitor, SESSION);
   CHECK(15, "the calendar opens, the subordinate queue is not resumed",
         !qinstance_state_is_cal_suspended(sub) && take_signal(sub) == 0);
   qinstance_change_state_on_calendar(sub, *suspended, monitor, SESSION);
   CHECK(16, "the calendar suspends a queue which is suspended already, without a signal",
         qinstance_state_is_cal_suspended(sub) && take_signal(sub) == 0);
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, false, by_super.get(), monitor, SESSION);
   CHECK(17, "the superordinate queue is empty, the calendar still suspends the queue",
         !qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == 0);
   qinstance_change_state_on_calendar(sub, *open, monitor, SESSION);
   CHECK(18, "the calendar opens and the queue is resumed",
         !qinstance_state_is_cal_suspended(sub) && take_signal(sub) == SGE_SIGCONT);

   qinstance_state_set_manual_suspended(sub, true);
   qinstance_change_state_on_calendar(sub, *suspended, monitor, SESSION);
   CHECK(19, "no signal by the calendar when the queue is suspended manually",
         qinstance_state_is_cal_suspended(sub) && take_signal(sub) == 0);
   qinstance_change_state_on_calendar(sub, *open, monitor, SESSION);
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, true, by_super.get(), monitor, SESSION);
   cqueue_list_x_on_subordinate_so(cqueues, nullptr, false, by_super.get(), monitor, SESSION);
   CHECK(20, "a manually suspended queue is not resumed by calendar or superordinate queue",
         !qinstance_state_is_cal_suspended(sub) && !qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == 0);
   qinstance_state_set_manual_suspended(sub, false);

   qinstance_change_state_on_calendar(sub, *disabled, monitor, SESSION);
   CHECK(21, "a calendar disables the queue and leaves its jobs alone",
         qinstance_state_is_cal_disabled(sub) && !qinstance_state_is_cal_suspended(sub) && take_signal(sub) == 0);
   qinstance_change_state_on_calendar(sub, *suspended, monitor, SESSION);
   CHECK(22, "from disabled to suspended",
         !qinstance_state_is_cal_disabled(sub) && qinstance_state_is_cal_suspended(sub) &&
         take_signal(sub) == SGE_SIGSTOP);
   qinstance_change_state_on_calendar(sub, *disabled, monitor, SESSION);
   CHECK(23, "from suspended to disabled: the jobs run again",
         qinstance_state_is_cal_disabled(sub) && !qinstance_state_is_cal_suspended(sub) &&
         take_signal(sub) == SGE_SIGCONT);
   clear_master_lists();
}

/**
 * @brief Slot-wise subordination suspends the youngest task and resumes it when there is room
 * @param monitor the monitoring data of the thread
 */
static void
test_slotwise(monitoring_t *monitor) {
   printf("\n--- slot-wise subordination ---\n");
   const auto top = add_queue("top", 2, 1);
   const auto mid = add_queue("mid", 2, 2);
   const auto low = add_queue("low", 2, 1);
   add_subordinate(top, "mid", 0, 2);
   add_subordinate(mid, "low", 0, 3);
   const auto mid_old = add_job(1, mid, 1000);
   const auto mid_young = add_job(2, mid, 2000);
   constexpr uint32_t SLOTWISE = JSUSPENDED_ON_SLOTWISE_SUBORDINATE;

   do_slotwise_x_on_subordinate_check(top, true, false, monitor);
   CHECK(24, "nothing is suspended while the slots suffice",
         !task_has(mid_old, SLOTWISE) && !task_has(mid_young, SLOTWISE));

   const auto low_task = add_job(3, low, 500);
   do_slotwise_x_on_subordinate_check(top, true, false, monitor);
   CHECK(25, "the task in the lowest queue is suspended first, although it is the oldest",
         task_has(low_task, SLOTWISE) && !task_has(mid_old, SLOTWISE) && !task_has(mid_young, SLOTWISE));
   CHECK(26, "a stop signal is due for it", low_task.get<JAT_pending_signal>() == SGE_SIGSTOP);

   add_job(4, top, 3000);
   do_slotwise_x_on_subordinate_check(top, true, false, monitor);
   CHECK(27, "then the youngest task of the middle queue",
         !task_has(mid_old, SLOTWISE) && task_has(mid_young, SLOTWISE));
   do_slotwise_x_on_subordinate_check(top, true, false, monitor);
   CHECK(28, "a second check suspends nothing more", !task_has(mid_old, SLOTWISE));
   do_slotwise_x_on_subordinate_check(top, false, false, monitor);
   CHECK(29, "nothing is resumed while all slots are used",
         task_has(low_task, SLOTWISE) && task_has(mid_young, SLOTWISE));

   ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().erase<JB_job_number>(4);
   do_slotwise_x_on_subordinate_check(top, false, false, monitor);
   CHECK(30, "the end of a task resumes the one in the upper queue first",
         task_has(low_task, SLOTWISE) && !task_has(mid_young, SLOTWISE) &&
         mid_young.get<JAT_pending_signal>() == SGE_SIGCONT);

   unsuspend_all_tasks_in_slotwise_sub_tree(top, monitor);
   CHECK(31, "all tasks of the tree are resumed regardless of the slots", !task_has(low_task, SLOTWISE));
   clear_master_lists();
}

/**
 * @brief Give a cluster queue its configuration, as it is read from the spool
 * @param name the name of the cluster queue
 * @param slots the slots of an instance
 * @param calendar the name of the calendar, "NONE" for none
 * @param subordinates the queues which one used slot suspends
 */
static void
configure_queue(const char *name, const uint32_t slots, const char *calendar,
                const std::initializer_list<const char *> subordinates) {
   const auto cqueue = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>().find_first<CQ_name>(name);
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   cqueue_set_template_attributes(cqueue, &answer_list);
   cqueue.get<CQ_job_slots>().front().set<AULNG_value>(slots);
   cqueue.get<CQ_calendar>().front().set<ASTR_value>(calendar);
   if (subordinates.size() > 0) {
      auto so_list = ocs::tom::ListPtr<ocs::tom::SO>::create("");
      for (const char *subordinate : subordinates) {
         so_list->emplace_back<SO_name>(subordinate).set<SO_threshold>(1);
      }
      cqueue.get<CQ_subordinate_list>().front().set<ASOLIST_value>(std::move(so_list));
   }
}

/**
 * @brief The start of sge_qmaster: first the values of all queue instances, the actions when the jobs are booked
 *
 * The superordinate queue is the first one in the list: it must not act before the calendars of the others did.
 *
 * @param monitor the monitoring data of the thread
 */
static void
test_startup(monitoring_t *monitor) {
   printf("\n--- the start of the qmaster ---\n");
   const auto cqueues = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   auto **calendars = ocs::DataStore::master_list_slot(SGE_TYPE_CALENDAR);
   ocs::tom::ListPtr<ocs::tom::CAL>::from_typed(*calendars).reset();
   *calendars = ocs::tom::ListPtr<ocs::tom::CAL>::create("").release();
   ocs::DataStore::master_list_rw<SGE_TYPE_CALENDAR>().push_back(make_calendar("mon-sun=0-24=suspended"));

   // the values are not spooled, the queue instances come without them
   const auto super = add_queue("super", 0, 0);
   const auto both = add_queue("both", 0, 0);
   const auto sub = add_queue("sub", 0, 0);
   const auto plain = add_queue("plain", 0, 0);
   configure_queue("super", 2, "NONE", {"both", "sub"});
   configure_queue("both", 3, "cal", {});
   configure_queue("sub", 4, "NONE", {});
   configure_queue("plain", 5, "NONE", {});

   bool ok = true;
   for (const auto cqueue : cqueues) {
      ocs::gdi::Packet packet;
      ocs::gdi::Task task;
      packet.gdi_session = SESSION;
      ok = cqueue_mod_qinstances(&packet, &task, cqueue, nullptr, cqueue, true, true, monitor,
                                 ocs::DataStore::master_list<SGE_TYPE_HGROUP>(), cqueues) && ok;
   }
   const char *calendar = both.get<QU_calendar>();
   CHECK(32, "all queue instances have their values",
         ok && super.get<QU_job_slots>() == 2 && both.get<QU_job_slots>() == 3 && sub.get<QU_job_slots>() == 4 &&
         plain.get<QU_job_slots>() == 5 && super.get<QU_subordinate_list>().size() == 2 &&
         calendar != nullptr && std::string(calendar) == "cal");
   CHECK(33, "the calendar has not acted yet",
         !qinstance_state_is_cal_suspended(both) && both.get<QU_pending_signal>() == 0);

   // the jobs are read and booked
   const auto both_task = add_job(1, both, 1000);
   const auto sub_task = add_job(2, sub, 1000);
   const auto plain_task = add_job(3, plain, 1000);
   for (const auto qinstance : {super, both, sub, plain}) {
      if (!qinstance.find_first_in_rw<QU_resource_utilization, RUE_name>("slots")) {
         qinstance.get_or_create<QU_resource_utilization>("").emplace_back<RUE_name>("slots");
      }
      qinstance_set_slots_used(qinstance, 1);
   }

   for (const auto qinstance : {super, both, sub, plain}) {
      ocs_qinstance_startup_calendar_action(qinstance, ocs::DataStore::master_list<SGE_TYPE_CALENDAR>(), monitor);
   }
   CHECK(34, "the calendar suspends its queue instance and no other",
         qinstance_state_is_cal_suspended(both) && take_signal(both) == SGE_SIGSTOP &&
         !qinstance_state_is_cal_suspended(super) && !qinstance_state_is_cal_suspended(sub) &&
         !qinstance_state_is_cal_suspended(plain));

   for (const auto qinstance : {super, both, sub, plain}) {
      ocs_qinstance_startup_subordinate_action(qinstance, cqueues, monitor);
   }
   CHECK(35, "the superordinate queue suspends its subordinate and the job there",
         qinstance_state_is_susp_on_sub(sub) && take_signal(sub) == SGE_SIGSTOP &&
         task_has(sub_task, JSUSPENDED_ON_SUBORDINATE));
   CHECK(36, "no second signal for the queue instance which its calendar suspended",
         qinstance_state_is_susp_on_sub(both) && take_signal(both) == 0 &&
         task_has(both_task, JSUSPENDED_ON_SUBORDINATE));
   CHECK(37, "a queue instance without calendar and superordinate queue is left alone",
         !qinstance_state_is_susp_on_sub(plain) && take_signal(plain) == 0 &&
         !task_has(plain_task, JSUSPENDED_ON_SUBORDINATE));
   clear_master_lists();
}

/**
 * @brief Run the checks
 * @param argc unused
 * @param argv unused
 * @return 0 if every check holds, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_subordinate");
   component_set_daemonized(true);
   // host names are compared as the bootstrap file says
   const ocs::test::PrivateCell cell("test_qmaster_subordinate");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }
   ocs::module_test::install_gcs_model();
   // the changes send events and register timed events; no thread takes them
   te_init();
   sge_event_master_init();

   clear_master_lists();
   monitoring_t monitor;
   sge_monitor_init(&monitor, "test_qmaster_subordinate", NONE_EXT, NO_WARNING, NO_ERROR, nullptr);

   test_decision();
   test_counter(&monitor);
   test_several_reasons(&monitor);
   test_slotwise(&monitor);
   test_startup(&monitor);

   sge_monitor_free(&monitor);
   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
