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
 *  Portions of this software are Copyright (c) 2011 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The event master: what qmaster changed, delivered to whoever subscribed
 *
 * Everything that changes the object model produces an event. Clients register,
 * say which event types they want, and a delivery thread hands them out. Three
 * things shape the implementation:
 *
 * - **A new client first gets a total update** - the whole state as one `_LIST`
 *   event per object type. Until that went out, changes to the same list are
 *   held back, or the client would receive an update it cannot apply. See
 *   #total_update_events and #block_events.
 * - **A list may contain a subscribable sublist**, e.g. the job list and the
 *   array tasks inside it. Whether an event carries the sublist depends on what
 *   else the client subscribed - see #EVENT_LIST and its two companions.
 * - **Several events may belong together.** A request handler can open a
 *   transaction, and the events it produces are queued thread locally until it
 *   commits, so no client ever sees half a change.
 *
 * @see sge_event_master.h
 * @see @ref evc
 */

#include <pthread.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <type_traits>
#include <utility>

#include "uti/ocs_FaultPoint.h"
#include "uti/ocs_ProgName.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_cond.h"
#include "uti/sge_hostname.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_time.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_string.h"

#include "tom/ocs_Types.h"

#include "comm/lists/cl_thread.h"
#include "comm/lists/cl_errors.h"
#include "comm/cl_commlib.h"

#include "gdi/ocs_gdi_ClientExecd.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_object_type.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_report.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_manop.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_pack.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/ocs_Session.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_ListCore.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_ET.h"
#include "sgeobj/tom/ocs_tom_EV.h"
#include "sgeobj/tom/ocs_tom_EVS.h"
#include "sgeobj/tom/ocs_tom_EVR.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JR.h"
#include "sgeobj/tom/ocs_tom_REP.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "evm/ocs_event_master.h"
#include "evm/ocs_EventPayload.h"
#include "evm/sge_event_master.h"

#include "msg_common.h"
#include "msg_evmlib.h"
#include "msg_qmaster.h"

/*
 ***** transaction handling implementation ************
 *
 * Well, one cannot really call the transaction implementation
 * transaction handling. First of all, there is no role
 * back. Second, there is only one transaction in the
 * whole system, one no way to distinguish between the
 * events added by the thread, which opend the transaction,
 * and other threads just adding events.
 *
 * We need the current implementation for the scheduler
 * protocol. All gdi requets have to be atomic from the
 * scheduler point of view. Therefore we have a second
 * (the transaction) list to add events, and put them
 * into the send queue, when the gdi request has been
 * handled.
 *
 * Important variables:
 *  pthread_mutex_t  transaction_mutex;
 *  ocs::tom::ListData            *transaction_events;
 *  pthread_mutex_t  t_add_event_mutex;
 *  bool             is_transaction;
 *
 * related methods:
 *  sge_set_commit_required()
 *  sge_commit()
 *
 ******************************************************
 */


/*
 ***** subscription_t definition **********************
 *
 * This is a subscription entry in a two dimensional
 * definition. The first dimension is for the event
 * clients and changes when the event client subscription
 * changes. The second dimension is of fixed size and
 * contains one element for each posible event.
 *
 ******************************************************
 */
/**
 * @brief What one event client wants of one event type
 *
 * Each client holds an array of these, sized #sgeE_EVENTSIZE and indexed by the
 * event value - so this is the one table that really is indexed by
 * @ref ev_event.
 *
 * The array is made with `new subscription_t[sgeE_EVENTSIZE]` in build_subscription() and given up with
 * free_subscription_array() only; it is never copied (EV_sub_array holds the pointer, the element copies of
 * the client list take the pointer, not the array). The where and what free themselves; the reduced
 * descriptor is a shared, reference counted one and is given up by free_subscription_array().
 */
struct subscription_t {
   bool subscription = false;          ///< true -> the event is subscribed
   bool blocked = false;               ///< true -> no events will be accepted before the total update is issued
   bool flush = false;                 ///< true -> flush is set
   uint32_t flush_time = 0;            ///< seconds how much the event can be delayed
   ocs::tom::RawWherePtr where;        ///< where filter, client supplied; frees itself
   /// target list descriptor, a reference released by free_subscription_array()
   const ocs::tom::FieldDescr *descr = nullptr;
   ocs::tom::RawWhatPtr what;          ///< limits the target element, client supplied; frees itself
};

/**
 * @name Timing constants of the event master
 *
 * How long a client may take to acknowledge a delivery is derived from its own
 * delivery interval - ten times it - and then clamped into
 * [#EVENT_ACK_MIN_TIMEOUT, #EVENT_ACK_MAX_TIMEOUT], so a client that asked for
 * rare deliveries still gets a sane deadline.
 * @{
 */
#define EVENT_DELIVERY_INTERVAL_S 1  ///< seconds between two delivery rounds
#define EVENT_ACK_MIN_TIMEOUT 600    ///< lower bound on the acknowledgement deadline, in seconds
#define EVENT_ACK_MAX_TIMEOUT 1200   ///< upper bound on the acknowledgement deadline, in seconds
#define EVENT_SHUTDOWN_GRACE_MIN 10  ///< lower bound on the shutdown grace period, in seconds
#define EVENT_SHUTDOWN_GRACE_MAX 60  ///< upper bound on the shutdown grace period, in seconds
/** @} */

/*
 *******************************************************************
 *
 * The next two arrays are important for lists, which can be
 * subscribed by the event client and which contain a sub-list
 * that can be subscribed by itself again (such as the: job list
 * with the JAT_Task sub list, or the cluster queue list with the
 * queue instances sub-list)
 * All lists, which follow the same structure have to be defined
 * in the special construct.
 *
 * EVENT_LIST:
 *  Contains all events for the main list, which delivers also
 *  the sub-list.
 *
 * SOURCE_LIST:
 *  Contains the sub-scription events for the sub-list, which also
 *  contains the filter for the sub-list.
 *
 * The attributes of the main list that contain the sub-list are
 * fields known at compile time; list_select() names them per row
 * (JB_ja_tasks and JB_ja_template, CQ_qinstances, JAT_task_list).
 *
 * This construct and its functions are limited to one sub-scribable
 * sub-list per main list. If multiple sub-lists can be subsribed, the
 * construct has to be extended.
 *
 * ISSUES:
 *  1416: the sgeE_PETASK_* list events are not handled correctly during
 *        total update. It works fine with all other events. The problem
 *        is, that an update of the jobs filters for job and ja_task, but
 *        not for PE tasks.
 *
 * SEE ALSO:
 *     evm/sge_event_master/list_select()
 *     evm/sge_event_master/ocs_event_select_elem()
 *  and
 *     evm/sge_event_master/add_list_event
 *     evm/sge_event_master/add_event
 *
 ********************************************************************
 */
/// Number of rows in #EVENT_LIST and #SOURCE_LIST
#define LIST_MAX 3

/**
 * @brief The events of a list that itself contains a subscribable sublist
 *
 * A client may subscribe the job list and, separately, the array tasks inside
 * it. When that happens an event on the outer list has to carry or omit the
 * sublist depending on what else the client subscribed.
 *
 * One row per such list, each terminated by -1. Index-parallel to
 * #SOURCE_LIST: row *n* of both describes the same list. Row 0 carries jobs
 * (JB), row 1 cluster queues (CQ), row 2 array tasks (JAT); list_select()
 * relies on that order.
 */
const int EVENT_LIST[LIST_MAX][6] = {
   {sgeE_JOB_LIST, sgeE_JOB_ADD, sgeE_JOB_DEL, sgeE_JOB_MOD, -1},
   {sgeE_CQUEUE_LIST, sgeE_CQUEUE_ADD, sgeE_CQUEUE_DEL, sgeE_CQUEUE_MOD, -1, -1},
   {sgeE_JATASK_ADD, sgeE_JATASK_DEL, sgeE_JATASK_MOD, -1, -1, -1 }
};

/**
 * @brief The events that report a change *inside* the sublist, per row of #EVENT_LIST
 *
 * If a client subscribed one of these, it learns about sublist changes on its
 * own and the outer event may leave the sublist out.
 *
 * Index-parallel to #EVENT_LIST.
 */
const int SOURCE_LIST[LIST_MAX][3] = {
   {sgeE_JATASK_MOD, sgeE_JATASK_ADD, -1},
   {sgeE_QINSTANCE_ADD, sgeE_QINSTANCE_MOD, -1},
   {sgeE_PETASK_ADD, -1, -1}
};

/*
 *****************************************************
 *
 * The next two array are needed for blocking events
 * for a given client, when a total update is pending
 * for it.
 *
 * The total_update_events array defines all list events,
 * which are used during a total update.
 *
 * The block_events contain all events, which are blocked
 * during a total update.
 *
 *  SEE ALSO:
 *   blockEvents
 *   total_update
 *   add_list_event_direct
 *****************************************************
 */


/// Number of entries in #total_update_events, and of rows in #block_events
#define total_update_eventsMAX 18

/**
 * @brief The list events that a total update consists of
 *
 * A newly registered client first receives the whole state as one `_LIST` event
 * per object type. Terminated by -1.
 *
 * Index-parallel to #block_events: entry *n* here is blocked by row *n* there.
 */
const int total_update_events[total_update_eventsMAX + 1] = {sgeE_CALENDAR_LIST,
                                       sgeE_CKPT_LIST,
                                       sgeE_CENTRY_LIST,
                                       sgeE_CONFIG_LIST,
                                       sgeE_EXECHOST_LIST,
                                       sgeE_CATEGORY_LIST,
                                       sgeE_JOB_LIST,
                                       sgeE_JOB_SCHEDD_INFO_LIST,
                                       sgeE_PE_LIST,
                                       sgeE_CQUEUE_LIST,
                                       sgeE_SCHED_CONF,
                                       sgeE_USERSET_LIST,
                                       sgeE_NEW_SHARETREE,
                                       sgeE_PROJECT_LIST,
                                       sgeE_USER_LIST,
                                       sgeE_HGROUP_LIST,
                                       sgeE_RQS_LIST,
                                       sgeE_AR_LIST,
                                       -1};

/**
 * @brief The events to withhold while a total update for that list is pending
 *
 * Delivering a change before the client has the list it belongs to would leave
 * it with an update it cannot apply, so those events are blocked until the
 * `_LIST` event went out. Each row is terminated by -1.
 *
 * Row *n* belongs to entry *n* of #total_update_events - the row index is the
 * position in that array, **not** an event value.
 */
const int block_events[total_update_eventsMAX][15] = {
   {sgeE_CALENDAR_ADD,  sgeE_CALENDAR_DEL,  sgeE_CALENDAR_MOD,  -1, -1, -1, -1, -1, -1},
   {sgeE_CKPT_ADD,      sgeE_CKPT_DEL,      sgeE_CKPT_MOD,      -1, -1, -1, -1, -1, -1},
   {sgeE_CENTRY_ADD,    sgeE_CENTRY_DEL,    sgeE_CENTRY_MOD,    -1, -1, -1, -1, -1, -1},
   {sgeE_CONFIG_ADD,    sgeE_CONFIG_DEL,    sgeE_CONFIG_MOD,    -1, -1, -1, -1, -1, -1},
   {sgeE_EXECHOST_ADD,  sgeE_EXECHOST_DEL,  sgeE_EXECHOST_MOD,  -1, -1, -1, -1, -1, -1},
   {sgeE_CATEGORY_ADD,  sgeE_CATEGORY_DEL,  sgeE_CATEGORY_MOD,  -1, -1, -1, -1, -1, -1},
   // the array and parallel task events belong to a job, too: applied before the job list they find no job (CS-3550)
   {sgeE_JOB_ADD, sgeE_JOB_DEL, sgeE_JOB_MOD, sgeE_JOB_USAGE, sgeE_JOB_FINAL_USAGE, sgeE_JOB_FINISH,
    sgeE_JOB_URGENCY_MOD, sgeE_JOB_TICKETS_MOD, sgeE_JATASK_ADD, sgeE_JATASK_DEL, sgeE_JATASK_MOD,
    sgeE_PETASK_ADD, sgeE_PETASK_MOD, sgeE_PETASK_DEL, -1},
   {sgeE_JOB_SCHEDD_INFO_ADD, sgeE_JOB_SCHEDD_INFO_DEL, sgeE_JOB_SCHEDD_INFO_MOD, -1, -1, -1, -1, -1, -1},
   {sgeE_PE_ADD,              sgeE_PE_DEL,              sgeE_PE_MOD,              -1, -1, -1, -1, -1, -1},
   {sgeE_CQUEUE_ADD,          sgeE_CQUEUE_DEL,          sgeE_CQUEUE_MOD, sgeE_QINSTANCE_ADD, sgeE_QINSTANCE_DEL, sgeE_QINSTANCE_MOD, sgeE_QINSTANCE_SOS, sgeE_QINSTANCE_USOS, -1},
   {-1, -1, -1, -1, -1, -1, -1, -1},
   {sgeE_USERSET_ADD,         sgeE_USERSET_DEL,         sgeE_USERSET_MOD,         -1, -1, -1, -1, -1, -1},
   {-1, -1, -1, -1, -1, -1, -1, -1},
   {sgeE_PROJECT_ADD,         sgeE_PROJECT_DEL,         sgeE_PROJECT_MOD,         -1, -1, -1, -1, -1, -1},
   {sgeE_USER_ADD,            sgeE_USER_DEL,            sgeE_USER_MOD,            -1, -1, -1, -1, -1, -1},
   {sgeE_HGROUP_ADD,          sgeE_HGROUP_DEL,          sgeE_HGROUP_MOD,          -1, -1, -1, -1, -1, -1},
   {sgeE_RQS_ADD,             sgeE_RQS_DEL,             sgeE_RQS_MOD,             -1, -1, -1, -1, -1, -1},
   {sgeE_AR_ADD,              sgeE_AR_DEL,              sgeE_AR_MOD,              -1, -1, -1, -1, -1, -1}
};


/*
 *******************************************************************
 *
 * Some events have to be delivered even so they have no data left
 * after filtering for them. These are for example all update list
 * events.
 * The ensure, that is is done as fast as posible, we define an
 * array of the size of the number of events, we have a init function
 * which sets the events which will be updated. To add a new event
 * one has only to update that function.
 * Events which do not contain any data are not affected. They are
 * always delivered.
 *
 * SEE ALSO:
 * - Array:
 *    SEND_EVENTS
 *
 * - Init function:
 *    evm/sge_event_master/sge_init_send_events()
 *
 ******************************************************************
 */

static bool SEND_EVENTS[sgeE_EVENTSIZE];

event_master_control_t Event_Master_Control = {
   PTHREAD_MUTEX_INITIALIZER,       /* mutex */
   PTHREAD_COND_INITIALIZER,        /* cond_var */
   PTHREAD_MUTEX_INITIALIZER,       /* cond_mutex */
   false,                           /* delivery_signaled */
   0,                               /* max_event_clients */
   false,                           /* is_prepare_shutdown */
   nullptr,                            /* clients */
   nullptr,                            /* client_ids */
   nullptr,                            /* requests */
   PTHREAD_MUTEX_INITIALIZER,       /* request_mutex */
   0                                /* transaction_key */
};

static int event_master_control_cond_init_ret = ocs::uti::condition_initialize(&Event_Master_Control.cond_var);

static void       init_send_events();
static void       flush_events(ocs::tom::Element<ocs::tom::EV> event_client, int interval);
static void       total_update(ocs::tom::Element<ocs::tom::EV> event_client, uint64_t gdi_session);
static void       build_subscription(ocs::tom::Element<ocs::tom::EV> event_el);
static void       free_subscription_array(subscription_t *sub_array);
static void       remove_event_client(ocs::tom::Element<ocs::tom::EV> client, bool lock_event_master);
static void       check_send_new_subscribed_list(const subscription_t *old_subscription,
                                                 subscription_t *new_subscription,
                                                 ocs::tom::Element<ocs::tom::EV> event_client, ev_event event);
static int        eventclient_subscribed(ocs::tom::ConstElement<ocs::tom::EV> event_client, ev_event event,
                                         const char *session);
static bool       eventclient_selects_fields(ocs::tom::ConstElement<ocs::tom::EV> event_client, ev_event event);
static int        purge_event_list(ocs::tom::List<ocs::tom::ET> event_list, uint32_t event_number);

namespace {
/**
 * @brief Puts this thread into the GLOBAL data store for a total update, and back on destruction
 *
 * A scoped guard: the constructor enters, the destructor (or leave()) restores the data store and
 * releases the lock, also on an exception. Declare it *before* the guard of the event client list
 * lock, so that the destruction order releases that lock first.
 *
 * total_update() copies the qmaster's master lists to an event client, so it has to read the
 * GLOBAL data store. An internal event client - the scheduler, a mirror - does not go through
 * the event master thread: it calls sge_add_event_client() and therefore total_update() in its
 * own thread, where ocs::DataStore has that thread's own snapshot selected. Reading the lists
 * there means the client builds its total update out of the very data the update is meant to
 * deliver, and a client whose snapshot is empty sends itself empty lists - after which every
 * MOD event it receives fails with "element does not exist" and it never recovers (CS-2624).
 *
 * Must be constructed *before* the event client list lock is taken. LOCK_GLOBAL is always acquired
 * before that lock - see send_events() - and acquiring the two the other way round deadlocks
 * against it as soon as a writer queues for LOCK_GLOBAL: the writer makes the new reader wait,
 * the reader holds the event client list lock, and send_events() holds a read lock and waits for
 * that very lock.
 *
 * An external event client is registered from a worker thread, which already has GLOBAL active
 * and already holds the lock, so nothing is acquired twice.
 */
class EnterGlobalDataStore {
   ocs::DataStore::Id active_ds_; ///< the data store that was active before
   ocs::uti::ScopedLock lock_;    ///< the GLOBAL read lock, taken only when GLOBAL was not active

public:
   /**
    * @brief Takes the GLOBAL read lock and selects the GLOBAL data store unless it is already active
    *
    * The lock first, the data store second, and the other way round when leaving. Which lock is
    * taken does not depend on the active data store - sge_lock() picks it from the LOCK_GLOBAL
    * constant - but the order decides whether there is an instant in which this thread points at
    * the GLOBAL lists without holding the lock on them. This way there is not one.
    */
   EnterGlobalDataStore()
      : active_ds_(ocs::DataStore::get_active_ds()),
        lock_(LOCK_GLOBAL, LOCK_READ, active_ds_ != ocs::DataStore::Id::GLOBAL) {
      if (lock_.owns_lock()) {
         ocs::DataStore::select_active_ds(ocs::DataStore::Id::GLOBAL);
      }
   }

   EnterGlobalDataStore(const EnterGlobalDataStore &) = delete;
   EnterGlobalDataStore &operator=(const EnterGlobalDataStore &) = delete;

   /**
    * @brief Restores the data store; the lock member is released afterwards
    */
   ~EnterGlobalDataStore() {
      leave();
   }

   /**
    * @brief Restores the previously active data store, then releases the GLOBAL read lock
    *
    * Does nothing when the GLOBAL data store was already active on construction or leave() was
    * called before.
    */
   void leave() {
      if (lock_.owns_lock()) {
         ocs::DataStore::select_active_ds(active_ds_);
         lock_.unlock();
      }
   }
};
} // namespace

static ocs::tom::ElementPtr<ocs::tom::ET> sge_create_event(uint32_t, uint64_t, ev_event, uint32_t, uint32_t,
                                                          const char*, const char*, ocs::tom::RawListPtr);
static bool       add_list_event_for_client(uint32_t, uint64_t, ev_event, uint32_t, uint32_t, const char*,
                                            const char*, const char*, ocs::tom::RawListPtr, uint64_t);
static void       add_list_event_direct(ocs::tom::Element<ocs::tom::EV> event_client,
                                        ocs::tom::ElementPtr<ocs::tom::ET> &event, bool copy_event);
static void       total_update_event(ocs::tom::Element<ocs::tom::EV> event_client, ev_event type,
                                     bool new_subscription, uint64_t gdi_session);
static bool       list_select(subscription_t *subscription, int type, ocs::tom::RawListPtr *reduced_lp,
                              ocs::tom::RawList lp, const ocs::tom::WhereData *selection,
                              const ocs::tom::WhatData *fields, const ocs::tom::FieldDescr *descr, bool do_hash);
static ocs::tom::Element<ocs::tom::EV> eventclient_list_locate_by_adress(const char*, const char*, uint32_t);
static const ocs::tom::FieldDescr* getDescriptorL(subscription_t*, ocs::tom::ConstRawList, int);
static ocs::tom::Element<ocs::tom::EV> get_event_client(uint32_t id);
static uint32_t   allocate_new_dynamic_id(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
static void       free_dynamic_id(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, uint32_t id);

static void blockEvents(ocs::tom::Element<ocs::tom::EV> event_client, ev_event ev_type, bool isBlock);
static void block_events_of_list(subscription_t *sub_array, ev_event ev_type, bool isBlock);

/**
 * @brief Free a thread's event transaction storage
 *
 * Registered as the destructor of #event_master_control_t::transaction_key.
 * Trivial and called once per thread: no DENTER.
 *
 * @param transaction_store the thread's @ref event_master_transaction_t, made with ocs::uti::create() by
 *        GET_SPECIFIC
 */
static void
sge_event_master_destroy_transaction_store(void *transaction_store) {
   auto *t_store = static_cast<event_master_transaction_t *>(transaction_store);
   // the thread local request list (EVR) is freed with the handle
   static_cast<void>(ocs::tom::ListPtr<ocs::tom::EVR>::from_typed(std::exchange(t_store->transaction_requests,
                                                                                 nullptr)));
   ocs::uti::destroy(t_store);
}

/**
 * @brief Initialise a thread's event transaction storage
 *
 * Trivial and called once per thread: no DENTER.
 *
 * @param t_store the thread's transaction storage
 */
static void
sge_event_master_init_transaction_store(event_master_transaction_t *t_store) {
   t_store->is_transaction = false;
   // thread local storage, freed in sge_event_master_destroy_transaction_store()
   t_store->transaction_requests =
      ocs::tom::ListPtr<ocs::tom::EVR>::create("Event Master Requests", ocs::tom::Hashing::Off).release();
}

/**
 * @brief An event master transaction of its own for a set of list events, apart from the caller's transaction
 *
 * The list events of a total update are queued as one unit: they get one unique id and reach the request queue
 * together, so that no event of another thread is queued in between (CS-3550). The caller may be in a transaction
 * of its own - a worker registering a client via GDI opens one around every GDI request - which must not take the
 * list events: the caller flushes the new client right afterwards and expects its events to be queued already. So
 * that transaction is set aside and restored after commit().
 */
class OwnEventTransaction {
   bool outer_transaction_ = false;                 ///< whether the caller had a transaction open
   ocs::tom::ListData *outer_requests_ = nullptr;   ///< the requests of the caller's transaction, parked here
   bool committed_ = false;                         ///< whether commit() ran

public:
   /// Set the caller's transaction aside and open a new one
   OwnEventTransaction() {
      GET_SPECIFIC(event_master_transaction_t, t_store, sge_event_master_init_transaction_store,
                   Event_Master_Control.transaction_key);
      outer_transaction_ = t_store->is_transaction;
      if (outer_transaction_) {
         outer_requests_ = t_store->transaction_requests;
         // thread local storage, freed in commit() when the outer transaction is restored
         t_store->transaction_requests =
            ocs::tom::ListPtr<ocs::tom::EVR>::create("Event Master Requests", ocs::tom::Hashing::Off).release();
         t_store->is_transaction = false;
      }
      sge_set_commit_required();
   }

   OwnEventTransaction(const OwnEventTransaction &) = delete;
   OwnEventTransaction &operator=(const OwnEventTransaction &) = delete;

   /// Commits the transaction if commit() was not called; a destructor must not throw, a failure is logged
   ~OwnEventTransaction() {
      if (!committed_) {
         try {
            commit(ocs::SessionManager::GDI_SESSION_NONE);
         } catch (...) {
            ERROR("cannot commit the list events of an event client");
         }
      }
   }

   /**
    * @brief Queue the events of the transaction as one unit and restore the caller's transaction
    * @param gdi_session the session the events belong to
    */
   void commit(const uint64_t gdi_session) {
      committed_ = true;
      sge_commit(gdi_session);
      if (outer_transaction_) {
         GET_SPECIFIC(event_master_transaction_t, t_store, sge_event_master_init_transaction_store,
                      Event_Master_Control.transaction_key);
         // the committed list of this transaction (EVR) is freed with the handle
         static_cast<void>(ocs::tom::ListPtr<ocs::tom::EVR>::from_typed(t_store->transaction_requests));
         t_store->transaction_requests = outer_requests_;
         t_store->is_transaction = true;
      }
   }
};

/**
 * @brief Release the event master control when the event master thread ends
 *
 * A pthread_cleanup_push() handler of the event master thread: removes the event
 * clients still registered and frees the data structures of the event master.
 * The thread's event transaction storage is released by the destructor of
 * #event_master_control_t::transaction_key instead.
 *
 * @param arg not used, the thread pushes nullptr
 */
void sge_cleanup_event_master_control(void *arg) {
   DENTER(TOP_LAYER);

   // there shouldn't be anybody left accessing the event master control anymore, but just to be sure
   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   // remove leftover event clients
   {
      // the client list is owned by the event master; the handle lives only while the mutex is held
      const ocs::tom::List<ocs::tom::EV> clients(Event_Master_Control.clients);
      while (const auto event_client = clients.front()) {
         DEBUG("event client " sge_u32 " (state: " sge_u32 ") is still registered at event master shutdown",
               event_client.get<EV_id>(), event_client.get<EV_state>());
         remove_event_client(event_client, false);
      }
   }

   // free data structures and pthread resources; the raw members of the event master are freed with the handles
   static_cast<void>(ocs::tom::ListPtr<ocs::tom::EV>::from_typed(std::exchange(Event_Master_Control.clients,
                                                                                nullptr)));
   static_cast<void>(ocs::tom::ListPtr<ocs::tom::RN>::from_typed(std::exchange(Event_Master_Control.client_ids,
                                                                                nullptr)));
   static_cast<void>(ocs::tom::ListPtr<ocs::tom::EVR>::from_typed(std::exchange(Event_Master_Control.requests,
                                                                                 nullptr)));
   pthread_cond_destroy(&Event_Master_Control.cond_var);
   pthread_mutex_destroy(&Event_Master_Control.cond_mutex);
   pthread_mutex_destroy(&Event_Master_Control.request_mutex);

   // released before the mutex is destroyed; the guard holds nothing afterwards
   ev_lock.unlock();
   pthread_mutex_destroy(&Event_Master_Control.mutex);

   DRETURN_VOID;
}

/**
 * @brief Apply a registration request (not implemented, registrations do not go through the request queue)
 *
 * @param request the event master request (EVR)
 * @param monitor the monitoring of the calling thread
 */
static void
sge_event_master_process_add_event_client([[maybe_unused]] const ocs::tom::ConstElement<ocs::tom::EVR> request,
                                          [[maybe_unused]] monitoring_t *monitor) {
   /* to be implemented later on - handling the internal event clients could become a little bit tricky */
}

/**
 * @brief Register a new event client
 *
 * Registeres a new event client.
 * If it requested a dynamic id, a new id is created and assigned.
 * If it is a special client(with fixed id) and an event client
 * with this id already exists, the old instance is deleted and the
 * new one registered.
 * If the registration succeeds, the event client is sent all data
 * (sgeE*_LIST events) according to its subscription.
 *
 * @param packet the request, which carries the requesting user and host
 * @param clio the event client object used as registration data
 * @param alpp answer list pointer for answer to event client
 * @param eclpp list pointer to return new event client object
 * @param update_func for internal event clients
 * @param update_func_arg additional argument passed to `update_func`
 *
 * @return AN_status value: STATUS_OK on success, else an error code
 *
 * @note MT-NOTE: sge_add_event_client() is MT safe, it uses the global lock and
 *       internal ones.
 */
int sge_add_event_client(const ocs::gdi::Packet *packet, ocs::tom::ElementData *clio,
                         ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ListData **eclpp,
                         event_client_update_func_t update_func, void *update_func_arg) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::EV> ep;
   uint32_t id;
   uint32_t ed_time;
   const char *name;
   const char *host;
   const char *commproc;
   uint32_t commproc_id;

   // the registration may come from the network: the checked handle throws for an element of another type,
   // as the first field read did before; a reduced element is rejected by the structure check below
   const ocs::tom::Element<ocs::tom::EV> client(clio);

   id = client.get<EV_id>();
   name = client.get<EV_name>();
   ed_time = client.get<EV_d_time>();
   host = client.get<EV_host>();
   commproc = client.get<EV_commproc>();
   commproc_id = client.get<EV_commid>();

   /* an event client must have a name */
   if (name == nullptr) {
      name = "unnamed";
      client.set<EV_name>(name);
   }

   /* check event client object structure */
   if (ocs::tom::layout_difference(client.descr(), ocs::tom::EV::descriptor.e) != 0) {
      ERROR(SFNMAX, MSG_EVE_INCOMPLETEEVENTCLIENT);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_DENIED);
   }

   /* EV_ID_ANY is 0, therefore the compare is always true (Irix complained) */
   if (id >= EV_ID_FIRST_DYNAMIC) { /* invalid request */
      ERROR(MSG_EVE_ILLEGALIDREGISTERED_U, id);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_ESEMANTIC);
   }

   if (client.get<EV_changed>() && !client.get<EV_subscribed>()) {
      ERROR(SFNMAX, MSG_EVE_INVALIDSUBSCRIPTION);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_ESEMANTIC);
   }

   /* The registration ends in a total_update(), which has to read the qmaster's master lists
    * and not this thread's own snapshot (CS-2624). Entered before the event master mutex,
    * because LOCK_GLOBAL is always taken before it - see send_events(). */
   EnterGlobalDataStore global_ds;

   /* Acquire the event master mutex - we access the event client list */
   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   if (Event_Master_Control.is_prepare_shutdown) {
      ev_lock.unlock();
      global_ds.leave();
      ERROR(SFNMAX, MSG_EVE_QMASTERISGOINGDOWN);
      answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_ESEMANTIC);
   }

   if (id == EV_ID_ANY) {   /* qmaster shall give id dynamically */
      /* Try to find an event client with the very same commd
         address triplet. If it exists the "new" event client must
         be the result of a reconnect after a timeout that happend at
         client side. We delete the old event client. */
      ep = eventclient_list_locate_by_adress(host, commproc, commproc_id);

      if (ep != nullptr) {
         ERROR(MSG_EVE_CLIENTREREGISTERED_SSSU, name, host, commproc, commproc_id);

         /* delete old event client entry, and we already hold the lock! */
         remove_event_client(ep, false);
      }

      /* Otherwise, get a new dynamic event client id */
      id = allocate_new_dynamic_id(alpp);

      if (id == 0) {
         ev_lock.unlock();
         global_ds.leave();
         DRETURN(STATUS_ESEMANTIC);
      }

      INFO(MSG_EVE_REG_SUU, name, id, ed_time);

      /* Set the new id for this client. */
      client.set<EV_id>(id);
   }

   /* special event clients: we allow only one instance */
   /* if it already exists, delete the old one and register the new one */
   if (id > EV_ID_ANY && id < EV_ID_FIRST_DYNAMIC) {
      /*n
      ** we allow addition of a priviledged event client
      ** for internal clients (==> update_func != nullptr)
      ** and manager/operator
      */
      if (update_func == nullptr && !manop_is_manager(packet)) {
         ev_lock.unlock();
         global_ds.leave();
         ERROR(SFNMAX, MSG_WRONG_USER_FORFIXEDID);
         answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_ESEMANTIC);
      }

      if ((ep = get_event_client(id)) != nullptr) {
         /* we already have this special client */
         ERROR(MSG_EVE_CLIENTREREGISTERED_SSSU, name, host, commproc, commproc_id);

         /* delete old event client entry, and we already have the mutex! */
         remove_event_client(ep, false);
      } else {
         INFO(MSG_EVE_REG_SUU, name, id, ed_time);
      }
   }

   // the registration passed the structure check above
   auto new_client = client.clone();
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
   new_client->set<EV_update_function>((void*) update_func);
   new_client->set<EV_update_function_arg>(update_func_arg);
#pragma GCC diagnostic pop
   client.set<EV_changed>(false);

   // the client list is owned by the event master; the handle lives only while the mutex is held
   ep = ocs::tom::List<ocs::tom::EV>(Event_Master_Control.clients).push_back(std::move(new_client));

   ep.set<EV_next_number>(1);

   /* register this contact */
   uint64_t now = sge_get_gmt64();
   ep.set<EV_last_send_time>(0);
   ep.set<EV_next_send_time>(now + sge_gmt32_to_gmt64(ep.get<EV_d_time>()));
   ep.set<EV_last_heard_from>(now);
   ep.set<EV_state>(EV_connected);

   /* return new event client object to internal event client */
   if (eclpp != nullptr) {
      auto ret_el = ep.clone();
      if (*eclpp == nullptr) {
         // the out-parameter of the add function pointer stays raw; the caller owns the list
         *eclpp = ocs::tom::ListPtr<ocs::tom::EV>::create("new event client").release();
      }
      ret_el->set<EV_changed>(false);
      // the caller's list holds event clients (EV), either created here or by the caller
      ocs::tom::List<ocs::tom::EV>::from_typed(*eclpp).push_back(std::move(ret_el));
   }

   /* Start with no pending events. */
   build_subscription(ep);

   /* build events for total update */
   total_update(ep, packet->gdi_session);

   /* flush initial list events */
   flush_events(ep, 0);

   ev_lock.unlock();
   global_ds.leave();

   INFO(MSG_SGETEXT_ADDEDTOLIST_SSSS, packet->user, packet->host, name, MSG_EVE_EVENTCLIENT);
   answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);

   DRETURN(STATUS_OK);
} /* sge_event_master_process_add_event_client() */

/**
 * @brief Queue a modify request for the event master thread
 *
 * The event client of the request is copied into an event master request, which the event master thread applies
 * later (sge_event_master_process_mod_event_client()).
 *
 * @param client the event client object containing the data to change
 * @param operation EVR_MOD_EVC, or EVR_MOD_EVC_OF_USER to have the owner checked again when the request is applied
 * @param uid for EVR_MOD_EVC_OF_USER the user id of the owner of the event client the modify was permitted for
 * @param alpp answer list pointer
 * @param ruser user that triggered the modify action
 * @param rhost host that triggered the modify action
 *
 * @return STATUS_OK
 */
static int
store_mod_request(const ocs::tom::ConstElement<ocs::tom::EV> client, const uint32_t operation, const uint32_t uid,
                  ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *ruser, const char *rhost) {
   DENTER(TOP_LAYER);

   auto evr = ocs::tom::ElementPtr<ocs::tom::EVR>::create();
   evr->set<EVR_operation>(operation);
   evr->set<EVR_timestamp>(sge_get_gmt64());
   evr->set<EVR_uid>(uid);
   evr->set<EVR_event_client>(client.clone());

   {
      ocs::uti::ScopedMutex request_lock("event_master_request_mutex", &Event_Master_Control.request_mutex);
      // the request list is owned by the event master; the handle lives only while the mutex is held
      ocs::tom::List<ocs::tom::EVR>(Event_Master_Control.requests).push_back(std::move(evr));
   }

   DEBUG(MSG_SGETEXT_MODIFIEDINLIST_SSSS, ruser, rhost, client.get<EV_name>(), MSG_EVE_EVENTCLIENT);

   // Build the answer for the requester itself instead of passing SGE_EVENT.
   // DEBUG() fills that buffer only when the log level is at least LOG_DEBUG,
   // which it is not at the default log_info, so the line above leaves the
   // buffer untouched and the requester used to receive whatever this worker
   // thread had logged before - the buffer is thread local, not per request.
   answer_list_add_sprintf(alpp, STATUS_OK, ANSWER_QUALITY_INFO,
                           MSG_SGETEXT_MODIFIEDINLIST_SSSS, ruser, rhost,
                           client.get<EV_name>(), MSG_EVE_EVENTCLIENT);

   sge_event_master_flush_requests();

   DRETURN(STATUS_OK);
}

/**
 * @brief Modify an internal event client
 *
 * An event client object is modified.
 * It is possible to modify the event delivery time and
 * the subscription.
 * If the subscription is changed, and new sgeE*_LIST events are subscribed,
 * these lists are sent to the event client.
 *
 * Used by the event clients inside sge_qmaster, which modify only themselves. A modify request coming in through
 * the GDI is handled by ocs_mod_event_client_of_user(), which checks the permission of the sender (CS-3378).
 *
 * @param clio object containing the data to change
 * @param alpp answer list pointer
 * @param ruser user that triggered the modify action
 * @param rhost host that triggered the modify action
 *
 * @return AN_status code. STATUS_OK on success, else error code
 *
 * @note MT-NOTE: sge_mod_event_client() is MT safe, uses internal locks
 */
int sge_mod_event_client(ocs::tom::ElementData *clio, ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost) {
   DENTER(TOP_LAYER);

   if (clio == nullptr) {
      ERROR("nullptr element passed to sge_mod_event_client");
      ocs::TerminationManager::trigger_abort();
      DRETURN(STATUS_ESEMANTIC);
   }

   // the checked handle throws for an element of another type, as reading its name did before
   const ocs::tom::ConstElement<ocs::tom::EV> client(clio);
   const int ret = store_mod_request(client, EVR_MOD_EVC, 0, alpp, ruser, rhost);

   DRETURN(ret);
}

/**
 * @brief Modify an event client on request of a GDI client
 *
 * Like sge_mod_event_client(), but the event client is only modified if the sender of the request is the user who
 * registered the event client, or a manager (CS-3378). Otherwise the request is answered with STATUS_ENOTOWNER and the
 * event client stays unchanged. The event master thread applies the modify later; it checks again that the event
 * client still belongs to the same user, so that a modify of an event client that is gone does not change a new
 * event client of another user that got the same id. A new event client of the same user may be changed, as that
 * user may modify it anyway.
 *
 * A modify of an id that no event client has is answered with STATUS_OK and not applied, as before: the event
 * client library would take an error as a lost connection. The unknown id is logged.
 *
 * @param packet the request, which carries the sending user and host
 * @param clio object containing the data to change, its EV_id names the event client
 * @param alpp answer list pointer, receives the permission error
 *
 * @return STATUS_OK on success or for an unknown id, STATUS_ENOTOWNER if the sender may not modify the event client
 *
 * @note MT-NOTE: ocs_mod_event_client_of_user() is MT safe, uses internal locks. The caller must hold the read lock
 *       of its data store, as manop_is_manager() requires (CS-2633); the GDI worker holds LOCK_GLOBAL.
 */
int
ocs_mod_event_client_of_user(const ocs::gdi::Packet *packet, ocs::tom::ElementData *clio,
                             ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   // the event client comes from the network: the checked handle throws for an element of another type
   const ocs::tom::ConstElement<ocs::tom::EV> client(clio);
   const uint32_t id = client.get<EV_id>();
   uint32_t owner_uid = 0;

   {
      ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
      const auto event_client = get_event_client(id);
      if (!event_client) {
         ev_lock.unlock();
         ERROR(MSG_EVE_UNKNOWNEVCLIENT_US, id, "modify");
         answer_list_add_sprintf(alpp, STATUS_OK, ANSWER_QUALITY_INFO, MSG_SGETEXT_MODIFIEDINLIST_SSSS,
                                 packet->user, packet->host, client.get<EV_name>(), MSG_EVE_EVENTCLIENT);
         DRETURN(STATUS_OK);
      }
      owner_uid = event_client.get<EV_uid>();
   }

   // the userset lookup only for a request of another user than the owner
   if (owner_uid != static_cast<uint32_t>(packet->uid) && !manop_is_manager(packet)) {
      ERROR(MSG_EVE_NOTOWNER_SUU, "modify", id, packet->uid);
      answer_list_add_sprintf(alpp, STATUS_ENOTOWNER, ANSWER_QUALITY_ERROR, MSG_EVE_NOTOWNER_SUU, "modify", id,
                              packet->uid);
      DRETURN(STATUS_ENOTOWNER);
   }

   const int ret = store_mod_request(client, EVR_MOD_EVC_OF_USER, owner_uid, alpp, packet->user, packet->host);

   DRETURN(ret);
}

/**
 * @brief Modify event client
 *
 * An event client object is modified.
 * It is possible to modify the event delivery time and
 * the subscription.
 * If the subscription is changed, and new sgeE*_LIST events are subscribed,
 * these lists are sent to the event client.
 *
 * The event client of the request is changed on the way: its subscription is
 * built and exchanged into the stored client, so the request is not const.
 *
 * @param request the event master request (EVR) holding the event client to change
 * @param check_owner if true, the request is only applied if the event client still belongs to the user it was
 *                    permitted for (EVR_uid, CS-3378)
 * @param monitor the monitoring of the calling thread
 *
 * @note MT-NOTE: sge_event_master_process_mod_event_client() is NOT MT safe.
 */
static void
sge_event_master_process_mod_event_client(const ocs::tom::Element<ocs::tom::EVR> request, const bool check_owner,
                                          monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_READ, monitor);

   const auto clio = request.get<EVR_event_client>();

   /* try to find event_client */
   uint32_t id = clio.get<EV_id>();

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   const auto event_client = get_event_client(id);

   if (!event_client) {
      ev_lock.unlock();
      global_lock.unlock();
      ERROR(MSG_EVE_UNKNOWNEVCLIENT_US, id, "modify");
      DRETURN_VOID;
   }

   if (check_owner && event_client.get<EV_uid>() != request.get<EVR_uid>()) {
      const uint32_t owner_uid = event_client.get<EV_uid>();
      ev_lock.unlock();
      global_lock.unlock();
      ERROR(MSG_EVE_OWNERCHANGED_UUU, id, request.get<EVR_uid>(), owner_uid);
      DRETURN_VOID;
   }

   /* these parameters can be changed */
   uint32_t busy = clio.get<EV_busy>();
   uint32_t ev_d_time = clio.get<EV_d_time>();
   uint32_t busy_handling = clio.get<EV_busy_handling>();

   /* check for validity */
   if (ev_d_time < 1) {
      ev_lock.unlock();
      global_lock.unlock();
      ERROR(MSG_EVE_INVALIDINTERVAL_U, ev_d_time);
      DRETURN_VOID;
   }

   if (clio.get<EV_changed>() && static_cast<const ocs::tom::ListData *>(clio.get<EV_subscribed>()) == nullptr) {
      ev_lock.unlock();
      global_lock.unlock();
      ERROR(SFNMAX, MSG_EVE_INVALIDSUBSCRIPTION);
      DRETURN_VOID;
   }

   /* event delivery interval changed.
    * We have to update the next delivery time to
    * next_delivery_time - old_interval + new_interval
    */
   if (ev_d_time != event_client.get<EV_d_time>()) {
      uint64_t old_interval = sge_gmt32_to_gmt64(event_client.get<EV_d_time>());
      uint64_t new_interval = sge_gmt32_to_gmt64(ev_d_time);

      event_client.set<EV_next_send_time>(
                  event_client.get<EV_next_send_time>() - old_interval + new_interval);
      event_client.set<EV_d_time>(ev_d_time);
   }

   /* subscription changed */
   if (clio.get<EV_changed>()) {
      subscription_t *new_sub = nullptr;
      subscription_t *old_sub = nullptr;
      build_subscription(clio);
      new_sub = (subscription_t *)clio.get<EV_sub_array>();
      old_sub = (subscription_t *)event_client.get<EV_sub_array>();

      // events that are still blocked for a list event not yet sent stay blocked in the new subscription - but
      // only while that list event is still subscribed: a list event that is no longer subscribed is never added
      // to the client, so it would never unblock them
      if (old_sub != nullptr) {
         for (int i = 0; total_update_events[i] != -1; i++) {
            if (new_sub[total_update_events[i]].subscription != EV_SUBSCRIBED) {
               continue;
            }
            for (int y = 0; block_events[i][y] != -1; y++) {
               const int ev = block_events[i][y];
               if (old_sub[ev].blocked && new_sub[ev].subscription == EV_SUBSCRIBED) {
                  new_sub[ev].blocked = true;
               }
            }
         }
      }

      // the list events of the new subscriptions are queued as one unit, no event of another thread in between
      OwnEventTransaction transaction;
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_CALENDAR_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_CKPT_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_CENTRY_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_CONFIG_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_EXECHOST_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_CATEGORY_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_JOB_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_JOB_SCHEDD_INFO_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_NEW_SHARETREE);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_PE_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_PROJECT_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_CQUEUE_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_SCHED_CONF);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_USER_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_USERSET_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_HGROUP_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_RQS_LIST);
      check_send_new_subscribed_list(old_sub, new_sub, event_client, sgeE_AR_LIST);
      transaction.commit(ocs::SessionManager::GDI_SESSION_NONE);

      event_client.set<EV_subscribed>(clio.get<EV_subscribed>().clone(""));
      event_client.set<EV_sub_array>(new_sub);
      clio.set<EV_sub_array>(nullptr);
      free_subscription_array(old_sub);
   }

   /* busy state changed */
   if (busy != event_client.get<EV_busy>()) {
      event_client.set<EV_busy>(busy);
   }
   /* busy_handling changed */
   if (busy_handling != event_client.get<EV_busy_handling>()) {
      DPRINTF("EVM: event client %s changes to " sge_u32 "\n", event_client.get<EV_name>(),
              event_client.get<EV_busy_handling>());
      event_client.set<EV_busy_handling>(busy_handling);
   }

   MONITOR_EDT_MOD(monitor);

   cl_thread_settings_t *thread_config = cl_thread_get_thread_config();
   DEBUG(MSG_SGETEXT_MODIFIEDINLIST_SSSS, thread_config ? thread_config->thread_name.c_str() : "-NA-", "master host",
         event_client.get<EV_name>(), MSG_EVE_EVENTCLIENT);

   ev_lock.unlock();
   global_lock.unlock();

   DRETURN_VOID;
} /* sge_event_master_process_mod_event_client() */

/**
 * @brief Set an event client to terminated, it is removed later by the event master thread
 *
 * With @p check_owner the request comes from the exit message of an event client: the event client is only
 * terminated if the message was sent by the user (CS-3135) and from the commlib endpoint (host, component name and
 * component id) that registered it (CS-3359). A late exit message of an event client that is gone does not
 * terminate a new event client that got the same id, and no other process can terminate it by guessing the id.
 *
 * @param event_client_id id of the event client
 * @param check_owner if true, only an event client registered by @p uid from the endpoint of the sender is removed
 * @param uid user id of the requestor, used if @p check_owner is true
 * @param snd_host host of the sender, used if @p check_owner is true
 * @param snd_name component name of the sender, used if @p check_owner is true
 * @param snd_id component id of the sender, used if @p check_owner is true
 * @return true if the event client was set to terminated, false otherwise
 */
static bool
terminate_event_client(const uint32_t event_client_id, const bool check_owner, const uid_t uid, const char *snd_host,
                       const char *snd_name, const uint32_t snd_id) {
   DENTER(TOP_LAYER);
   bool ret = false;

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   DPRINTF("terminate_event_client id = " sge_u32 "\n", event_client_id);

   const auto client = get_event_client(event_client_id);
   if (!client) {
      ev_lock.unlock();
      ERROR(MSG_EVE_UNKNOWNEVCLIENT_US, event_client_id, "remove");
   } else if (check_owner && client.get<EV_uid>() != static_cast<uint32_t>(uid)) {
      ev_lock.unlock();
      ERROR(MSG_EVE_NOTOWNER_SUU, "exit", event_client_id, uid);
   } else if (check_owner && (client.get<EV_commid>() != snd_id || client.get<EV_host>() != snd_host ||
                              sge_strnullcmp(client.get<EV_commproc>(), snd_name) != 0)) {
      // copied while the mutex is held, the event master thread may remove the client right after
      const std::string reg_host = client.get<EV_host>() != nullptr ? client.get<EV_host>().c_str() : "";
      const std::string reg_name = client.get<EV_commproc>() != nullptr ? client.get<EV_commproc>() : "";
      const uint32_t reg_id = client.get<EV_commid>();
      ev_lock.unlock();
      ERROR(MSG_EVE_WRONGEXITSENDER_USSUSSU, event_client_id, snd_host != nullptr ? snd_host : "",
            snd_name != nullptr ? snd_name : "", snd_id, reg_host.c_str(), reg_name.c_str(), reg_id);
   } else {
      client.set<EV_state>(EV_terminated);
      ev_lock.unlock();
      ret = true;
   }

   DRETURN(ret);
}

/**
 * @brief Remove an event client
 *
 * Only sets the state of the event client to terminated, the event master thread removes it
 * later. Used for the event clients inside sge_qmaster; the exit message of an event client is
 * handled by sge_remove_event_client_of_user().
 *
 * @param event_client_id event client id
 *
 * @note MT-NOTE: sge_remove_event_client() is MT safe, uses internal locks
 */
void
sge_remove_event_client(uint32_t event_client_id) {
   DENTER(TOP_LAYER);
   terminate_event_client(event_client_id, false, 0, nullptr, nullptr, 0);
   DRETURN_VOID;
} /* sge_remove_event_client() */

/**
 * @brief Remove an event client on request of its own exit message
 *
 * Like sge_remove_event_client(), but for the exit message an event client sends to sge_qmaster:
 * the event client is only removed if it was registered by the sender of the message (CS-3135)
 * from the same commlib endpoint (CS-3359). Managers remove the event clients of other users with
 * sge_shutdown_event_client().
 *
 * @param event_client_id id of the event client
 * @param uid user id of the sender of the exit message
 * @param snd_host host of the sender of the exit message
 * @param snd_name component name of the sender of the exit message
 * @param snd_id component id of the sender of the exit message
 * @return true if the event client was set to terminated, false if it does not exist, belongs to another user
 *         or was registered from another endpoint
 */
bool
sge_remove_event_client_of_user(const uint32_t event_client_id, const uid_t uid, const char *snd_host,
                                const char *snd_name, const uint32_t snd_id) {
   DENTER(TOP_LAYER);
   const bool ret = terminate_event_client(event_client_id, true, uid, snd_host, snd_name, snd_id);
   DRETURN(ret);
}


/**
 * @brief Set max number of dyn. event clients
 *
 * Sets max number of dynamic event clients. If the new value is larger than
 * the maximum number of used file descriptors for communication this value
 * is set to the max. number of file descriptors minus some reserved file
 * descriptors. (10 for static event clients, 9 for execd, 10 for file
 * descriptors used by application (to write files, etc.) ).
 * At least one dynamic event client is allowed.
 *
 * @param new_value the new maximum number of dynamic event clients
 * @return the maximum now in effect: @p new_value, or less if the file descriptor limit
 *         of the qmaster communication handle does not allow it
 *
 * @note MT-NOTE: sge_set_max_dynamic_event_clients() is MT safe
 */
uint32_t
sge_set_max_dynamic_event_clients(uint32_t new_value) {
   DENTER(TOP_LAYER);

   uint32_t max = new_value;

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   /* Set the max event clients if it changed. */
   if (max != Event_Master_Control.max_event_clients) {
      /* check max. file descriptors of qmaster communication handle */
      cl_com_handle_t *handle = cl_com_get_handle("qmaster", 1);
      if (handle != nullptr) {
         uint32_t max_allowed_value = 0;
         unsigned long max_file_handles = 0;

         cl_com_get_max_connections(handle, &max_file_handles);
         if (max_file_handles >= EVENT_MASTER_MIN_FREE_DESCRIPTORS) {
            max_allowed_value = (uint32_t)max_file_handles - EVENT_MASTER_MIN_FREE_DESCRIPTORS;
         } else {
            max_allowed_value = 1;
         }

         if (max > max_allowed_value) {
            max = max_allowed_value;
            WARNING(MSG_CONF_NR_DYNAMIC_EVENT_CLIENT_EXCEEDS_MAX_FILEDESCR_U, max);
         }
      }
   }

   /* check max again - it might have changed due to commlib max_file_handles restrictions */
   if (max != Event_Master_Control.max_event_clients) {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      /* If the new max is lower than the old max, then lowering the maximum
       * prevents new event clients, but allows the old ones there to drain off naturally.
       */
      Event_Master_Control.max_event_clients = max;
      INFO(MSG_SET_MAXDYNEVENTCLIENT_U, max);

      /* we have to rebuild the event client id range list; the old one (RN) is freed with the handle */
      static_cast<void>(ocs::tom::ListPtr<ocs::tom::RN>::from_typed(std::exchange(Event_Master_Control.client_ids,
                                                                                   nullptr)));
      // the id range list is a raw member of the event master; it is built in an owning handle while the
      // mutex is held and handed back to the member below
      ocs::tom::ListPtr<ocs::tom::RN> client_ids;
      range_list_initialize(client_ids, &answer_list);
      auto new_range = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*new_range, EV_ID_FIRST_DYNAMIC, max - 1 + EV_ID_FIRST_DYNAMIC, 1);
      client_ids->push_back(std::move(new_range));

      /* and we have to remove the ids of our existing event clients from the range */
      for (const auto event_client : ocs::tom::ConstList<ocs::tom::EV>(Event_Master_Control.clients)) {
         uint32_t event_client_id = event_client.get<EV_id>();
         /* only for dynamic event clients */
         if (event_client_id >= EV_ID_FIRST_DYNAMIC) {
            /*
             * the event clients id might not be in the new range,
             * if the number of dynamic event clients has been reduced
             */
            if (range_list_is_id_within(client_ids, event_client_id)) {
               range_list_remove_id(client_ids, &answer_list, event_client_id);
            }
         }
      }

      /* compress the range list to reduce fragmentation */
      range_list_compress(client_ids);
      Event_Master_Control.client_ids = client_ids.release();

      /* output any errors that might have occurred */
      answer_list_output(&answer_list);

   } /* if */
   ev_lock.unlock();

   DRETURN(max);
}

/**
 * @brief Get max dynamic event clients nr
 *
 * Returns the actual value of max. dynamic event clients allowed.
 *
 * @return max value
 *
 * @note MT-NOTE: sge_get_max_dynamic_event_clients() is MT save
 */
uint32_t
sge_get_max_dynamic_event_clients() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   uint32_t ret = Event_Master_Control.max_event_clients;
   ev_lock.unlock();

   DRETURN(ret);
}

/**
 * @brief Get the number of event clients
 *
 * @return number of registered event clients (length of the client list)
 */
uint32_t
sge_get_num_event_clients() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   // the client list is owned by the event master; the handle lives only while the mutex is held
   const auto ret = static_cast<uint32_t>(ocs::tom::ConstList<ocs::tom::EV>(Event_Master_Control.clients).size());
   ev_lock.unlock();

   DRETURN(ret);
}

/**
 * @brief Is a event client registered
 *
 * Searches if the event client list, if a client
 * with this id is available
 *
 * @param event_client_id id of the event client
 *
 * @return true if the client is in the event client list
 *
 * @note MT-NOTE: sge_has_event_client() is MT safe, it uses the internal locks
 */
bool
sge_has_event_client(uint32_t event_client_id) {
   DENTER(TOP_LAYER);

   bool ret;

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   ret = static_cast<bool>(get_event_client(event_client_id));
   ev_lock.unlock();

   DRETURN(ret);
}

/**
 * @brief Select event clients
 *
 * Select event clients.
 *
 * @param list_name name of the result list returned.
 * @param where where condition
 * @param what what enumeration
 *
 * @return list with copies of the matching elements of type 'EV', owned by the caller;
 *         nullptr if there is no client list or no match
 *
 * @note MT-NOTE: sge_select_event_clients() is MT safe
 *       MT-NOTE:
 *       MT-NOTE: The elements contained in the result list are copies of the
 *       MT-NOTE: respective event client list elements.
 */
ocs::tom::ListData *
sge_select_event_clients(const char *list_name, const ocs::tom::WhereData *where, const ocs::tom::WhatData *what) {
   DENTER(TOP_LAYER);

   ocs::tom::ListData *lst = nullptr;

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   OCS_FAULT_POINT("evm_select_clients");
   if (Event_Master_Control.clients != nullptr) {
      // named as the caller says, no list for no match (hashed), every field for no selection - as lSelect()
      lst = ocs::tom::select_as(list_name, Event_Master_Control.clients, where, what, ocs::tom::Hashing::On).release();
   }
   ev_lock.unlock();

   DRETURN(lst);
} /* sge_select_event_clients() */

/**
 * @brief Shutdown an event client
 *
 * Shutdown an event client. Send the event client denoted by 'event_client_id'
 * a shutdown event. A client already shutting down (EV_closing) gets no second
 * shutdown event, the answer says that it is already shutting down.
 * Shutting down an event client is only permitted if 'anUser' does have
 * manager privileges OR is the owner of event client 'event_client_id'.
 *
 * @param packet the request, which carries the requesting user
 * @param event_client_id event client ID
 * @param alpp answer list for info and errors
 *
 * @return 0 on success, EPERM if the requestor may not shut the client down, EINVAL if the
 *         client id is invalid or no such client is registered
 *
 * @note MT-NOTE: sge_shutdown_event_client() is MT safe, it uses the global lock
 *       and internal ones.
 */
int
sge_shutdown_event_client(const ocs::gdi::Packet *packet, uint32_t event_client_id,
                          ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::EV> client;
   int ret = 0;

   if (event_client_id <= EV_ID_ANY) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_EVE_UNKNOWNEVCLIENT_US, event_client_id, "shutdown");
      answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      DRETURN(EINVAL);
   }

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   client = get_event_client(event_client_id);

   if (client) {
      if (!manop_is_manager(packet) && (packet->uid != client.get<EV_uid>())) {
         ev_lock.unlock();
         answer_list_add(alpp, MSG_COM_NOSHUTDOWNPERMS, STATUS_DENIED,
                         ANSWER_QUALITY_ERROR);
         DRETURN(EPERM);
      }

      if (client.get<EV_state>() == EV_closing) {
         // the shutdown event was queued before, a second one would be dropped by add_list_event_direct()
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_EVE_ALREADYSHUTTINGDOWN_SUS, client.get<EV_name>(),
                  client.get<EV_id>(), client.get<EV_host>().c_str());
         ev_lock.unlock();
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         DRETURN(0);
      }

      add_list_event_for_client(event_client_id, 0, sgeE_SHUTDOWN, 0, 0, nullptr, nullptr, nullptr, nullptr,
                                packet->gdi_session);
      /* Print out a message about the event. */
      if (event_client_id == EV_ID_SCHEDD) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_COM_KILLED_SCHEDULER);
      } else {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_COM_SHUTDOWNNOTIFICATION_SUS, client.get<EV_name>(),
                  client.get<EV_id>(), client.get<EV_host>().c_str());
      }
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   } else {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_EVE_UNKNOWNEVCLIENT_US, event_client_id, "shutdown");
      answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      ret = EINVAL;
   }

   ev_lock.unlock();

   DRETURN(ret);
} /* sge_shutdown_event_client */

/**
 * @brief Shutdown all dynamic event clients
 *
 * Shutdown all dynamic event clients. Each dynamic event client known will
 * be send a shutdown event, except for clients already shutting down (EV_closing),
 * which are reported as such.
 * An event client is a dynamic event client if it's client id is greater
 * than or equal to 'EV_ID_FIRST_DYNAMIC'.
 * Shutting down all dynamic event clients is only permitted if 'anUser' does
 * have manager privileges.
 *
 * @param packet the request, which carries the requesting user
 * @param alpp answer list for info and errors
 * @param monitor monitoring handle, not used
 *
 * @return 0 on success, EPERM if the requestor is no manager
 *
 * @note MT-NOTES: sge_shutdown_dynamic_event_clients() is MT safe, it uses the
 *       global_lock and internal ones.
 */
int sge_shutdown_dynamic_event_clients(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                       monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   uint32_t id = 0;


   if (!manop_is_manager(packet)) {
      answer_list_add(alpp, MSG_COM_NOSHUTDOWNPERMS, STATUS_DENIED, ANSWER_QUALITY_ERROR);
      DRETURN(EPERM);
   }

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
   // the client list is owned by the event master; the handle lives only while the mutex is held
   for (const auto client : ocs::tom::ConstList<ocs::tom::EV>(Event_Master_Control.clients)) {
      id = client.get<EV_id>();

      /* Ignore clients with static ids. */
      if (id < EV_ID_FIRST_DYNAMIC) {
         continue;
      }

      if (client.get<EV_state>() == EV_closing) {
         // the shutdown event was queued before, a second one would be dropped by add_list_event_direct()
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_EVE_ALREADYSHUTTINGDOWN_SUS, client.get<EV_name>(),
                  id, client.get<EV_host>().c_str());
      } else {
         sge_add_event_for_client(id, 0, sgeE_SHUTDOWN, 0, 0, nullptr, nullptr, nullptr, nullptr, packet->gdi_session);

         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_COM_SHUTDOWNNOTIFICATION_SUS, client.get<EV_name>(),
                  id, client.get<EV_host>().c_str());
      }
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   } /* for_each */

   ev_lock.unlock();
   DRETURN(0);
} /* sge_shutdown_dynamic_event_clients() */

/**
 * @brief Add an event for a given object
 *
 * Add an event for a given event client, carrying a copy of the object.
 *
 * @tparam T the object type
 * @param event_client_id event client id
 * @param timestamp event creation time, 0 -> use current time
 * @param type event id
 * @param intkey 1st numeric key
 * @param intkey2 2nd numeric key
 * @param strkey 1st alphanumeric key
 * @param strkey2 2nd alphanumeric key
 * @param session event session
 * @param element object to be delivered with the event, or an empty handle for an event without an object
 * @param gdi_session the session the change belongs to, for read-after-write
 * @return true when the event was queued
 *
 * @note MT-NOTE: sge_add_event_for_client() is MT safe
 */
template <ocs::tom::ObjectType T>
bool sge_add_event_for_client(const uint32_t event_client_id, const uint64_t timestamp, const ev_event type,
                              const uint32_t intkey, const uint32_t intkey2, const char *strkey, const char *strkey2,
                              const char *session, const ocs::tom::Element<T> element, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<T> objects;
   if (element) {
      // the list takes the descriptor of the object, which may be a reduced one
      objects = ocs::tom::ListPtr<T>::create("Events", element.descr(), ocs::tom::Hashing::Off);
      objects->push_back(ocs_event_payload_copy(type, element));
   }

   // the payload (ET_new_version) is typed by the event type only; the event takes it over
   const bool ret = add_list_event_for_client(event_client_id, timestamp, type, intkey, intkey2, strkey, strkey2,
                                              session, ocs::tom::RawListPtr(std::move(objects)), gdi_session);

   DRETURN(ret);
}

/**
 * @brief Add an event without an object for a given event client
 *
 * @param event_client_id event client id
 * @param timestamp event creation time, 0 -> use current time
 * @param type event id
 * @param intkey 1st numeric key
 * @param intkey2 2nd numeric key
 * @param strkey 1st alphanumeric key
 * @param strkey2 2nd alphanumeric key
 * @param session event session
 * @param element nullptr: the event carries no object
 * @param gdi_session the session the change belongs to, for read-after-write
 * @return true when the event was queued
 *
 * @note MT-NOTE: sge_add_event_for_client() is MT safe
 */
bool sge_add_event_for_client(const uint32_t event_client_id, const uint64_t timestamp, const ev_event type,
                              const uint32_t intkey, const uint32_t intkey2, const char *strkey, const char *strkey2,
                              const char *session, [[maybe_unused]] const std::nullptr_t element,
                              const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   const bool ret = add_list_event_for_client(event_client_id, timestamp, type, intkey, intkey2, strkey, strkey2,
                                              session, nullptr, gdi_session);

   DRETURN(ret);
}

/**
 * @brief Add a list as event
 *
 * Adds a list of objects to the list of events to deliver, e.g. the
 * sgeE*_LIST events. The event carries a copy of every object.
 *
 * @tparam T the object type
 * @param timestamp event creation time, 0 -> use current time
 * @param type the event id
 * @param intkey additional data
 * @param intkey2 additional data
 * @param strkey additional data
 * @param strkey2 additional data
 * @param session events session key
 * @param list the list to deliver as event, or an empty handle for an event without objects
 * @param gdi_session the session the change belongs to, for read-after-write
 *
 * @return true when the event was queued
 *
 * @note MT-NOTE: sge_add_list_event() is MT safe.
 */
template <ocs::tom::ObjectType T>
bool sge_add_list_event(const uint64_t timestamp, const ev_event type, const uint32_t intkey, const uint32_t intkey2,
                        const char *strkey, const char *strkey2, const char *session, const ocs::tom::List<T> list,
                        const uint64_t gdi_session) {
   ocs::tom::ListPtr<T> objects;

   if (list) {
      // the copy takes the descriptor of the list, which may be a reduced one
      objects = ocs::tom::ListPtr<T>::create("Events", list.descr(), ocs::tom::Hashing::Off);
      for (const auto element : list) {
         objects->push_back(ocs_event_payload_copy(type, element));
      }
   }

   // the payload (ET_new_version) is typed by the event type only; the event takes it over
   return add_list_event_for_client(EV_ID_ANY, timestamp, type, intkey, intkey2, strkey, strkey2, session,
                                    ocs::tom::RawListPtr(std::move(objects)), gdi_session);
}

/*
 * The object types events carry. sge_add_event() and sge_add_event_for_client() are instantiated for every
 * object type of ocs_object_types (sge_persistence_qmaster.cc dispatches over them), for the job report of
 * sgeE_JOB_FINISH and for the sub-objects of sgeE_JOB_URGENCY_MOD (JUR) and sgeE_JOB_TICKETS_MOD (JTIX);
 * sge_add_list_event() for the usage lists of sgeE_JOB_USAGE and sgeE_JOB_FINAL_USAGE.
 */

/// Instantiate sge_add_event_for_client() for the object type T
#define OCS_EVM_INSTANTIATE_ELEMENT_EVENT(T) \
   template bool sge_add_event_for_client<ocs::tom::T>(uint32_t, uint64_t, ev_event, uint32_t, uint32_t, \
                                                      const char *, const char *, const char *, \
                                                      ocs::tom::Element<ocs::tom::T>, uint64_t)

OCS_EVM_INSTANTIATE_ELEMENT_EVENT(AR);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(CAL);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(CE);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(CK);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(CONF);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(CQ);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(CT);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(EH);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(HGRP);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(JAT);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(JB);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(JR);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(JTIX);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(JUR);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(PE);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(PET);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(PR);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(QU);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(RL);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(RQS);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(SC);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(SME);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(STN);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(STU);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(SU);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(US);
OCS_EVM_INSTANTIATE_ELEMENT_EVENT(UU);

#undef OCS_EVM_INSTANTIATE_ELEMENT_EVENT

template bool sge_add_list_event<ocs::tom::UA>(uint64_t, ev_event, uint32_t, uint32_t, const char *, const char *,
                                               const char *, ocs::tom::List<ocs::tom::UA>, uint64_t);

/**
 * @brief Create an event
 *
 * Create ET element and fill in the specified parameters.
 *
 * @param number the event number
 * @param timestamp event creation time, 0 -> use current time
 * @param type the event id
 * @param int_key additional data
 * @param int_key2 additional data
 * @param str_key additional data
 * @param str_key2 additional data
 * @param list the list to deliver as event (runtime typed payload), taken over by the event
 * @return the event; the caller owns it
 *
 * @note MT-NOTE: sge_create_event() is MT safe.
 */
static ocs::tom::ElementPtr<ocs::tom::ET>
sge_create_event(const uint32_t number, uint64_t timestamp, const ev_event type, const uint32_t int_key,
                 const uint32_t int_key2, const char *str_key, const char *str_key2, ocs::tom::RawListPtr list) {
   DENTER(TOP_LAYER);

   /* an event needs a timestamp */
   if (timestamp == 0) {
      timestamp = sge_get_gmt64();
   }

   auto etp = ocs::tom::ElementPtr<ocs::tom::ET>::create();
   etp->set<ET_number>(number);
   etp->set<ET_type>(type);
   etp->set<ET_timestamp>(timestamp);
   etp->set<ET_intkey>(int_key);
   etp->set<ET_intkey2>(int_key2);
   etp->set<ET_strkey>(str_key);
   etp->set<ET_strkey2>(str_key2);
   // ET_new_version names no sub-type, so its setter takes the raw list over
   etp->set<ET_new_version>(list.release());

   // A unique ID is needed later, when we are sure that the event will be delivered.
   // Here we do not know that because the event might be part of an action or transaction
   // that is not commited later on.
   etp->set<ET_unique_id>(0);

   DRETURN(etp);
}

/** @brief Add a unique ID to all events part of the evr
 *
 * Hot path: no DENTER.
 *
 * @param evr the event request object (EVR)
 * @param unique_id the unique ID to add
 */
static void
add_unique_id_to_evr(const ocs::tom::Element<ocs::tom::EVR> evr, const uint64_t unique_id) {
   for (const auto ev : evr.get<EVR_event_list>()) {
      ev.set<ET_unique_id>(unique_id);
   }
}

/**
 * @brief Number committed event requests and queue them for the event master
 *
 * Either a single request or a list of requests is passed, not both.
 *
 * @param evr a single event request (EVR), consumed; or an empty handle
 * @param evr_list a list of event requests (EVR), whose elements are moved to the request queue; the
 *                 list itself stays with the caller; or an empty handle
 * @param gdi_session the session the change belongs to, for read-after-write
 */
static void
add_list_event_for_client_after_commit(ocs::tom::ElementPtr<ocs::tom::EVR> &&evr,
                                       const ocs::tom::List<ocs::tom::EVR> evr_list, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   // the request is consumed on every path
   auto own_evr = std::move(evr);

   // Either we get a single evr or a list but not both
   const bool single_evr = static_cast<bool>(own_evr);

   // Find the next unique ID for the event
   const uint64_t unique_id = oge_get_next_unique_event_id();

   // Add a unique ID to events part of the commited evr or evr_list.
   // Check also if the event is execd related (like the config events)
   if (single_evr) {
      add_unique_id_to_evr(*own_evr, unique_id);
   } else {
      for (const auto tmp_evr : evr_list) {
         add_unique_id_to_evr(tmp_evr, unique_id);
      }
   }

   // Process the unique ID for the event that was triggered. session is the same as for the initiator of the request.
   ocs::SessionManager::set_write_unique_id(gdi_session, unique_id);

   // Add the request to the event master request list
   {
      ocs::uti::ScopedMutex request_lock("event_master_request_mutex", &Event_Master_Control.request_mutex);
      // the request list is owned by the event master; the handle lives only while the mutex is held
      const ocs::tom::List<ocs::tom::EVR> requests(Event_Master_Control.requests);
      if (single_evr) {
         requests.push_back(std::move(own_evr));
      } else {
         requests.splice(evr_list);
      }
   }

   sge_event_master_flush_requests();
   DRETURN_VOID;
}

/**
 * @brief Add a list as event
 *
 * Adds a list of objects to the list of events to deliver, e.g. the
 * sgeE*_LIST events, to a specific client.  No checking is done to make
 * sure that the client id is valid.  That is the responsibility of the
 * calling function.
 *
 * The payload is the one place where an event's objects are handed over without their type: ET_new_version
 * holds lists of every object type, and which one is given by the event type. The typed callers
 * (sge_add_event_for_client(), sge_add_list_event(), total_update_event()) release their typed list into it.
 *
 * @param event_client_id the id of the recipient
 * @param timestamp time stamp in gmt for the even; if 0 is passed, sge_add_list_event will insert the actual time
 * @param type the event id
 * @param int_key additional data
 * @param int_key2 additional data
 * @param str_key additional data
 * @param str_key2 additional data
 * @param session events session key
 * @param list the objects to deliver as event (ET_new_version), of the event type's object type, taken over;
 *        an empty owner for an event without objects
 * @param gdi_session the session the change belongs to, for read-after-write
 *
 * @return Whether the event was added successfully.
 *
 * @note MT-NOTE: add_list_event_for_client() is MT safe.
 */
static bool
add_list_event_for_client(const uint32_t event_client_id, uint64_t timestamp, const ev_event type,
                          const uint32_t int_key, const uint32_t int_key2, const char *str_key, const char *str_key2,
                          const char *session, ocs::tom::RawListPtr list, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   /* an event needs a timestamp */
   if (timestamp == 0) {
      timestamp = sge_get_gmt64();
   }

   auto evr = ocs::tom::ElementPtr<ocs::tom::EVR>::create();
   evr->set<EVR_operation>(EVR_ADD_EVENT);
   evr->set<EVR_timestamp>(timestamp);
   evr->set<EVR_event_client_id>(event_client_id);
   evr->set<EVR_session>(session);

   auto etlp = ocs::tom::ListPtr<ocs::tom::ET>::create("Event_List", ocs::tom::Hashing::Off);

   /*
    * Create a new event elem (The event number is added when
    * qmaster adds the event to the event client data structure)
    */
   etlp->push_back(sge_create_event(0, timestamp, type, int_key, int_key2, str_key, str_key2, std::move(list)));
   evr->set<EVR_event_list>(std::move(etlp));

   /*
    * if we have a transaction open, add to the transaction
    * otherwise into the event master request list
    * need a new C block, as the GET_SPECIFIC macro declares new variables
    */
   GET_SPECIFIC(event_master_transaction_t, t_store, sge_event_master_init_transaction_store,
                Event_Master_Control.transaction_key);
   if (t_store->is_transaction) {
      // thread local storage of this thread's transaction
      ocs::tom::List<ocs::tom::EVR>(t_store->transaction_requests).push_back(std::move(evr));
   } else {
      add_list_event_for_client_after_commit(std::move(evr), nullptr, gdi_session);
   }

   DRETURN(true);
}

/**
 * @brief Add the events of a request to the event clients which subscribed them
 *
 * The events are dechained from the request's event list on the way, so the
 * request is not const.
 *
 * @param request the event master request (EVR) holding the events
 * @param monitor the monitoring of the calling thread
 */
static void
sge_event_master_process_send(const ocs::tom::Element<ocs::tom::EVR> request, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   ev_event type = sgeE_ALL_EVENTS;
   uint32_t ec_id = request.get<EVR_event_client_id>();
   const char *session = request.get<EVR_session>();
   ocs::tom::List<ocs::tom::ET> event_list = request.get<EVR_event_list>();

   MONITOR_EDT_NEW(monitor);

   if (ec_id == EV_ID_ANY) {
      DPRINTF("Processing event for all clients\n");

      while (const auto first = event_list.front()) {
         bool added = false;
         // taken over by one subscriber, or freed at the end of the iteration when nobody subscribed it
         auto event = event_list.extract(first);
         type = static_cast<ev_event>(event->get<ET_type>());

         // declared after the event, so it is released before the event dies at the end of the iteration
         ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);
         // One subscriber takes the original event instead of a copy (CS-3247). It is served last, because the
         // event is empty afterwards. A subscriber without a field selection is preferred: only for it the
         // copy would be a full clone of the payload. All other subscribers get a copy as before.
         ocs::tom::Element<ocs::tom::EV> taker;
         bool taker_selects_fields = true;

         // the client list is owned by the event master; the handle lives only while the mutex is held
         for (const auto event_client : ocs::tom::List<ocs::tom::EV>(Event_Master_Control.clients)) {
            ec_id = event_client.get<EV_id>();

            DPRINTF("Preparing event for client " sge_u32 "\n", ec_id);

            if (eventclient_subscribed(event_client, type, session)) {
               added = true;
               const bool selects_fields = eventclient_selects_fields(event_client, type);
               if (taker && !taker_selects_fields && selects_fields) {
                  // the current taker is the better one, this client gets a copy
                  add_list_event_direct(event_client, event, true);
               } else {
                  // this client becomes the taker, the previous one (if any) gets its copy now
                  if (taker) {
                     add_list_event_direct(taker, event, true);
                  }
                  taker = event_client;
                  taker_selects_fields = selects_fields;
               }
               MONITOR_EDT_ADDED(monitor);
            }
         }
         if (taker) {
            add_list_event_direct(taker, event, false);
         }
         ev_lock.unlock();

         if (!added) {
            MONITOR_EDT_SKIP(monitor);
         }
      }
   } else {
      DPRINTF("Processing event for client %d.\n", ec_id);

      ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

      const auto event_client = get_event_client(ec_id);

      /* Skip bad client ids.  Events with bad client ids will be freed
       * when send is freed since we don't dechain them. */
      if (event_client) {
         while (const auto first = event_list.front()) {
            auto event = event_list.extract(first);
            type = static_cast<ev_event>(event->get<ET_type>());

            if (eventclient_subscribed(event_client, type, session)) {
               /* We can't free the event when we're done because it now belongs
                * to send_events(). */
               add_list_event_direct(event_client, event, false);
               MONITOR_EDT_ADDED(monitor);
            } else {
               MONITOR_EDT_SKIP(monitor);
               // the handle frees the event at the end of the iteration
            }
         }
      }

      ev_lock.unlock();
   }
   DRETURN_VOID;
}

/**
 * @brief Store an acknowledgement of events for the event master thread
 *
 * @param operation EVR_ACK_EVENT, or EVR_ACK_EVENT_OF_USER to have the owner checked
 * @param event_client_id event client sending the acknowledgement
 * @param event_number serial number of the last event to acknowledge
 * @param uid user id of the sender, checked for EVR_ACK_EVENT_OF_USER
 */
static void
store_ack_request(uint32_t operation, uint32_t event_client_id, uint32_t event_number, uid_t uid) {
   DENTER(TOP_LAYER);

   auto evr = ocs::tom::ElementPtr<ocs::tom::EVR>::create();
   evr->set<EVR_operation>(operation);
   evr->set<EVR_timestamp>(sge_get_gmt64());
   evr->set<EVR_event_client_id>(event_client_id);
   evr->set<EVR_event_number>(event_number);
   evr->set<EVR_uid>(static_cast<uint32_t>(uid));

   {
      ocs::uti::ScopedMutex request_lock("event_master_request_mutex", &Event_Master_Control.request_mutex);
      // the request list is owned by the event master; the handle lives only while the mutex is held
      ocs::tom::List<ocs::tom::EVR>(Event_Master_Control.requests).push_back(std::move(evr));
   }

   sge_event_master_flush_requests();
   DRETURN_VOID;
}

/**
 * @brief Acknowledge event delivery
 *
 * After the server sent events to an event client, it has to acknowledge
 * their receipt.
 * Acknowledged events are deleted from the list of events to deliver,
 * otherwise they will be resent after the next event delivery interval.
 * If the handling of a busy state of the event client is enabled and set to
 * EV_BUSY_UNTIL_ACK, the event client will be set to "not busy".
 *
 * Used for the event clients inside sge_qmaster. An acknowledgement which arrived over the
 * network is passed to sge_handle_event_ack_of_user().
 *
 * @param event_client_id event client sending acknowledge
 * @param event_number serial number of the last event to acknowledge
 *
 * @return true, the request is stored for the event master thread
 *
 * @note MT-NOTE: sge_handle_event_ack() is MT safe.
 */
bool
sge_handle_event_ack(const uint32_t event_client_id, const uint32_t event_number) {
   DENTER(TOP_LAYER);
   store_ack_request(EVR_ACK_EVENT, event_client_id, event_number, 0);
   DRETURN(true);
}

/**
 * @brief Acknowledge events on behalf of the user who sent the acknowledgement
 *
 * Like sge_handle_event_ack(), but for an acknowledgement which arrived over the network: the
 * event master thread processes it only if the event client was registered by the sender
 * (CS-3135). Otherwise any user could acknowledge, and thereby drop, the events of the event
 * clients of other users.
 *
 * @param event_client_id event client sending the acknowledgement
 * @param event_number serial number of the last event to acknowledge
 * @param uid user id of the sender of the acknowledgement
 * @return true, the request is stored for the event master thread
 *
 * @note MT-NOTE: sge_handle_event_ack_of_user() is MT safe.
 */
bool
sge_handle_event_ack_of_user(const uint32_t event_client_id, const uint32_t event_number,
                             const uid_t uid) {
   DENTER(TOP_LAYER);
   store_ack_request(EVR_ACK_EVENT_OF_USER, event_client_id, event_number, uid);
   DRETURN(true);
}

/**
 * @brief Apply an acknowledgement request: purge the acknowledged events of the client
 *
 * @param request the event master request (EVR) holding client id and event number
 * @param check_owner if true, the request is only applied if the event client was
 *                    registered by the sender of the request (EVR_uid)
 * @param monitor the monitoring of the calling thread
 */
static void
sge_event_master_process_ack(const ocs::tom::ConstElement<ocs::tom::EVR> request,
                             const bool check_owner, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const uint32_t event_client_id = request.get<EVR_event_client_id>();

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   const auto client = get_event_client(event_client_id);

   if (!client) {
      ERROR(MSG_EVE_UNKNOWNEVCLIENT_US, event_client_id, "process acknowledgements");
   } else if (check_owner && client.get<EV_uid>() != request.get<EVR_uid>()) {
      ERROR(MSG_EVE_NOTOWNER_SUU, "acknowledgement", event_client_id,
            static_cast<uid_t>(request.get<EVR_uid>()));
   } else {
      uint32_t event_number = request.get<EVR_event_number>();
      uint64_t timestamp = request.get<EVR_timestamp>();
      ocs::tom::List<ocs::tom::ET> list = client.get<EV_events>();
      int res = purge_event_list(list, event_number);

      MONITOR_EDT_ACK(monitor);
      if (res > 0) {
         DPRINTF("%s: purged %d acknowledged events\n", __func__, res);
      }

      client.set<EV_last_heard_from>(timestamp); /* note time of ack */

      switch (client.get<EV_busy_handling>()) {
         case EV_BUSY_UNTIL_ACK:
            client.set<EV_busy>(0); /* clear busy state */
            break;
         default:
            break;
      }
   } /* else */

   ev_lock.unlock();
   DRETURN_VOID;
} /* sge_handle_event_ack() */

/**
 * @brief Deliver events immediately
 *
 * Deliver all events for the event client denoted by 'event_client_id'
 * immediately.
 *
 * @param event_client_id event client id
 *
 * @note MT-NOTE: sge_deliver_events_immediately() is NOT MT safe.
 */
void sge_deliver_events_immediately(uint32_t event_client_id) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   if (const auto client = get_event_client(event_client_id); !client) {
      ERROR(MSG_EVE_UNKNOWNEVCLIENT_US, event_client_id, "deliver events immediately");
   } else {
      flush_events(client, 0);
      sge_event_master_flush_requests(true);
   }

   ev_lock.unlock();
   DRETURN_VOID;
} /* sge_deliver_event_immediately() */

/**
 * @brief Resync schedd
 *
 * Does a total update (send all lists) to schedd and outputs an error
 * message.
 *
 * @param monitor monitoring handle
 * @param gdi_session the session the resync belongs to
 *
 * @return 0 on success, -1 if no scheduler event client is registered
 *
 * @note MT-NOTE: sge_resync_schedd() is NOT MT safe.
 */
int sge_resync_schedd(monitoring_t *monitor, uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   int ret = -1;

   // total_update() reads the master lists, so this thread has to be in the GLOBAL data store -
   // entered before the event master mutex, see EnterGlobalDataStore
   EnterGlobalDataStore global_ds;

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   if (const auto client = get_event_client(EV_ID_SCHEDD)) {
      ERROR(MSG_EVE_REINITEVENTCLIENT_S, client.get<EV_name>());

      total_update(client, gdi_session);

      ret = 0;
   } else {
      ERROR(MSG_EVE_UNKNOWNEVCLIENT_US, static_cast<uint32_t>(EV_ID_SCHEDD), "resynchronize");
      ret = -1;
   }

   ev_lock.unlock();
   global_ds.leave();
   DRETURN(ret);
} /* sge_resync_schedd() */

/**
 * @brief Event master initialization
 *
 * Initialize the event master control structure. Initialize permanent
 * event array.
 *
 * @note MT-NOTE: sge_event_master_init() is not MT safe
 */
void
sge_event_master_init() {
   DENTER(TOP_LAYER);

   // process-lifetime members of the event master, freed in sge_cleanup_event_master_control()
   Event_Master_Control.clients =
      ocs::tom::ListPtr<ocs::tom::EV>::create("EV_Clients", ocs::tom::Hashing::On).release();
   Event_Master_Control.requests =
      ocs::tom::ListPtr<ocs::tom::EVR>::create("Event Master Requests", ocs::tom::Hashing::Off).release();
   pthread_key_create(&(Event_Master_Control.transaction_key), sge_event_master_destroy_transaction_store);

   init_send_events();

   /* Initialize the range list for event client ids */
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      // the id range list is a raw member of the event master, taken over for the call and handed back
      ocs::tom::ListPtr<ocs::tom::RN> client_ids(Event_Master_Control.client_ids);
      Event_Master_Control.client_ids = nullptr;
      range_list_initialize(client_ids, &answer_list);
      Event_Master_Control.client_ids = client_ids.release();
      answer_list_output(&answer_list);
   }

   DRETURN_VOID;
}

/**
 * @brief Sets the events, that should allways be delivered
 *
 * sets the events, that should allways be delivered
 *
 * @note MT-NOTE: init_send_events() is not MT safe
 */
static void
init_send_events() {
   DENTER(TOP_LAYER);

   memset(SEND_EVENTS, false, sizeof(bool) * sgeE_EVENTSIZE);

   SEND_EVENTS[sgeE_CALENDAR_LIST] = true;
   SEND_EVENTS[sgeE_CKPT_LIST] = true;
   SEND_EVENTS[sgeE_CENTRY_LIST] = true;
   SEND_EVENTS[sgeE_CONFIG_LIST] = true;
   SEND_EVENTS[sgeE_EXECHOST_LIST] = true;
   SEND_EVENTS[sgeE_CATEGORY_LIST] = true;
   SEND_EVENTS[sgeE_JOB_LIST] = true;
   SEND_EVENTS[sgeE_JOB_SCHEDD_INFO_LIST] = true;
   SEND_EVENTS[sgeE_PE_LIST] = true;
   SEND_EVENTS[sgeE_PROJECT_LIST] = true;
   SEND_EVENTS[sgeE_QMASTER_GOES_DOWN] = true;
   SEND_EVENTS[sgeE_ACK_TIMEOUT] = true;
   SEND_EVENTS[sgeE_CQUEUE_LIST] = true;
   SEND_EVENTS[sgeE_USER_LIST] = true;
   SEND_EVENTS[sgeE_USERSET_LIST] = true;
   SEND_EVENTS[sgeE_HGROUP_LIST] = true;
   SEND_EVENTS[sgeE_RQS_LIST] = true;
   SEND_EVENTS[sgeE_AR_LIST] = true;

   DRETURN_VOID;
} /* init_send_events() */


/**
 * @brief Wait until the event master is woken up or the delivery interval has passed
 *
 * Returns at once if a wake-up was signalled since the last call, otherwise waits on the
 * condition variable for at most EVENT_DELIVERY_INTERVAL_S seconds. Resets the wake-up flag.
 *
 * @note MT-NOTE: is MT safe
 */
void sge_event_master_wait_next() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex cond_lock("event_master_cond_mutex", &Event_Master_Control.cond_mutex);

   if (!Event_Master_Control.delivery_signaled) {
      ocs::uti::cond_timedwait(&Event_Master_Control.cond_var, cond_lock, EVENT_DELIVERY_INTERVAL_S);
   }

   Event_Master_Control.delivery_signaled = false;

   cond_lock.unlock();

   DRETURN_VOID;
}

/**
 * @brief Removes an event client
 *
 * removes an event client, marks the index as dirty and frees the memory
 *
 * @param client event client to remove, an element of the event client list; it dangles afterwards
 * @param lock_event_master shall the function acquire the event_master mutex
 *
 * @note MT-NOTE: remove_event_client() is not MT safe
 *       - it locks the event master mutex to modify the event client list
 *       - it assumes that the event client is locked before this method is called
 */
static void
remove_event_client(const ocs::tom::Element<ocs::tom::EV> client, const bool lock_event_master) {
   DENTER(TOP_LAYER);

   uint32_t event_client_id = client.get<EV_id>();
   INFO(MSG_EVE_UNREG_SU, client.get<EV_name>(), event_client_id);

   if (auto *old_sub = static_cast<subscription_t *>(client.get<EV_sub_array>())) {
      /* now free event client subscription data */
      free_subscription_array(old_sub);
      client.set<EV_sub_array>(nullptr);
   }

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex, lock_event_master);

   // the client list is owned by the event master; the handle lives only while the mutex is held
   ocs::tom::List<ocs::tom::EV>(Event_Master_Control.clients).erase(client);
   if (event_client_id >= EV_ID_FIRST_DYNAMIC) {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      free_dynamic_id(&answer_list, event_client_id);
      answer_list_output(&answer_list);
   }

   if (ev_lock.owns_lock()) {
      ev_lock.unlock();
   }

   DRETURN_VOID;
}

/**
 * @brief Is an external event client shutting down without a connection to sge_qmaster?
 *
 * An event client in state EV_closing got the shutdown event. When it has no connection anymore, its process is
 * gone or cannot be reached: it will neither send its exit message nor acknowledge the events. The connection is
 * looked up in the connection list of the local commlib handle only, nothing goes over the network.
 * Internal event clients (with an update function) have no connection and are never reported.
 *
 * @param event_client the event client (EV), an element of the event client list
 * @return true if the event client is external, in state EV_closing and has no connection, false otherwise
 *
 * @note MT-NOTE: the caller holds the event master mutex; the commlib connection list mutex is taken inside,
 *       in the same order as report_list_send() takes it when delivering events
 */
static bool
ocs_event_client_closing_without_connection(const ocs::tom::ConstElement<ocs::tom::EV> event_client) {
   DENTER(TOP_LAYER);

   if (event_client.get<EV_state>() != EV_closing || event_client.get<EV_update_function>() != nullptr) {
      DRETURN(false);
   }

   const auto commid = event_client.get<EV_commid>();
   const char *commproc = event_client.get<EV_commproc>();
   const char *host = event_client.get<EV_host>().c_str();
   if (commid == 0 || commproc == nullptr || host == nullptr) {
      // no commlib address to look up
      DRETURN(false);
   }

   // only a successful lookup which found no working connection counts, a failed lookup (no handle, host
   // resolution) says nothing about the event client
   unsigned long connect_time = 0;
   const int ret = cl_commlib_get_connect_time(cl_com_get_handle(to_cstr(QMASTER), 0), host, commproc, commid,
                                               &connect_time);

   DRETURN(ret == CL_RETVAL_OK && connect_time == 0);
}

/**
 * @brief Has the shutdown grace period of an event client without connection expired?
 *
 * An event client which handles the shutdown event normally sends its exit message as a request on its
 * connection and then closes the connection. The commlib of sge_qmaster sees the close at once, while the
 * exit message may not have been handled by the listener thread yet. Within the grace period the exit message
 * is given the chance to be handled: the event client keeps its id, so it is neither reported as removed
 * without connection nor reported as unknown when the exit message is handled, and its id cannot be handed
 * to a new event client which the late exit message would remove.
 *
 * The grace period is measured from the later of the last delivery to the event client, which is the delivery
 * of the shutdown event for a client that was connected when it was asked to shut down, and the time the event
 * client was set to closing (CS-3366). It is twice the delivery interval of the event client, so that a client
 * which lost its connection can contact sge_qmaster again within one interval, and lies within [#EVENT_SHUTDOWN_GRACE_MIN, #EVENT_SHUTDOWN_GRACE_MAX], so that a
 * client with a short interval is not removed under load and one with a long interval is still removed far
 * ahead of the acknowledge timeout of at least #EVENT_ACK_MIN_TIMEOUT seconds.
 *
 * @param event_client the event client (EV), an element of the event client list
 * @param now the current time, in microseconds since the epoch
 * @return true if the grace period is over, false if the exit message of the event client may still arrive
 *
 * @note MT-NOTE: the caller holds the event master mutex
 */
static bool
ocs_event_client_shutdown_grace_expired(const ocs::tom::ConstElement<ocs::tom::EV> event_client, const uint64_t now) {
   DENTER(TOP_LAYER);

   // computed in 64 bit, twice a 32 bit interval cannot overflow; the result fits into 32 bit again
   const auto grace = static_cast<uint32_t>(std::clamp<uint64_t>(2ULL * event_client.get<EV_d_time>(),
                                                                 EVENT_SHUTDOWN_GRACE_MIN, EVENT_SHUTDOWN_GRACE_MAX));
   // a client that was idle for a long time, or never got an event, would otherwise have no grace period left
   // when it exits at the same moment as qconf -kec asks it to (CS-3366)
   const uint64_t since = std::max(event_client.get<EV_last_send_time>(), event_client.get<EV_closing_time>());

   // a time in the future (clock turned back) only makes the grace period longer; sge_event_master_send_events()
   // corrects last_send_time at the latest in the next round, a future closing time ends with the clock
   DRETURN(now >= since + sge_gmt32_to_gmt64(grace));
}

/**
 * @brief Send events to event clients
 *
 * Loop over all event clients and send events due. If an event client did
 * time out, it will be removed from the list of registered event clients.
 * An external event client which is shutting down and has no connection to
 * sge_qmaster anymore is removed after a short grace period, without waiting
 * for the timeout.
 * Events will be delivered only, if the so called 'busy handling' of a
 * client does allow it. Events will be delivered as a report (REP)
 * with a report list of type ET.
 *
 * @param report a report, has to be part of the report list. All fields have to be init, except for REP_list element.
 * @param report_list a pre-init report list
 * @param monitor monitoring handle
 *
 * @note MT-NOTE: send_events() is MT safe
 *       MT-NOTE:
 *       MT-NOTE: After all events for all clients have been sent. This function
 *       MT-NOTE: will wait on the condition variable 'Event_Master_Control.cond_var'
 */
void sge_event_master_send_events(const ocs::tom::Element<ocs::tom::REP> report,
                                  const ocs::tom::List<ocs::tom::REP> report_list, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   uint32_t timeout;
   uint32_t busy_handling;
   uint32_t scheduler_timeout = mconf_get_scheduler_timeout();
   int ret;
   int commid;
   int deliver_interval;
   uint32_t ec_id = 0;
   event_client_update_func_t update_func = nullptr;
   void *update_func_arg = nullptr;

   ocs::uti::ScopedMutex ev_lock("event_master_mutex", &Event_Master_Control.mutex);

   uint64_t now = sge_get_gmt64();
   // the client list is owned by the event master; the handles live only while the mutex is held
   auto event_client = ocs::tom::List<ocs::tom::EV>(Event_Master_Control.clients).front();
   while (event_client) {
      const char *host = nullptr;
      const char *commproc = nullptr;
      bool do_remove = false;

      const auto next_event_client = event_client.next();

      ec_id = event_client.get<EV_id>();

      /* is the event client in state terminated? remove it */
      if (event_client.get<EV_state>() == EV_terminated) {
         remove_event_client(event_client, false);
         /* we removed a client, continue with the next one */
         event_client = next_event_client;
         continue;
      }

      /* extract address of event client      */
      /* Important:                           */
      /*   host and commproc have to be freed */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
      update_func = (event_client_update_func_t) event_client.get<EV_update_function>();
      update_func_arg = event_client.get<EV_update_function_arg>();
#pragma GCC diagnostic pop

      host = event_client.get<EV_host>();
      commproc = event_client.get<EV_commproc>();
      commid = event_client.get<EV_commid>();

      deliver_interval = event_client.get<EV_d_time>();
      busy_handling = event_client.get<EV_busy_handling>();

      /* someone turned the clock back */
      if (event_client.get<EV_last_heard_from>() > now) {
         WARNING(MSG_SYSTEM_SYSTEMHASBEENMODIFIEDXSECONDS_I,
                 (int)sge_gmt64_to_gmt32(now - event_client.get<EV_last_heard_from>()));
         event_client.set<EV_last_heard_from>(now);
         event_client.set<EV_next_send_time>(now + sge_gmt32_to_gmt64(deliver_interval));
      } else if (event_client.get<EV_last_send_time>() > now) {
         event_client.set<EV_last_send_time>(now);
      }

      // an external event client which was asked to shut down and lost its connection will never acknowledge
      // the events (e.g. its process was killed), so do not wait for the acknowledge timeout; its exit message
      // may not have been handled yet, so it is given a short grace period only
      if (ocs_event_client_closing_without_connection(event_client)) {
         if (!ocs_event_client_shutdown_grace_expired(event_client, now)) {
            // nothing can be delivered without a connection
            event_client = next_event_client;
            continue;
         }
         ERROR(MSG_EVE_SHUTDOWNNOCONNECTION_SUSIS, event_client.get<EV_name>(), ec_id, commproc,
               static_cast<int>(commid), host);
         remove_event_client(event_client, false);
         event_client = next_event_client;
         continue;
      }

      /* if set, use qmaster_params SCHEDULER_TIMEOUT */
      if (ec_id == EV_ID_SCHEDD && scheduler_timeout > 0) {
         timeout = scheduler_timeout;
      } else {
         /* is the ack timeout expired ? */
         timeout = 10 * deliver_interval;

         if (timeout < EVENT_ACK_MIN_TIMEOUT) {
            timeout = EVENT_ACK_MIN_TIMEOUT;
         } else if (timeout > EVENT_ACK_MAX_TIMEOUT) {
            timeout = EVENT_ACK_MAX_TIMEOUT;
         }
      }

      /*
       * Remove timed-out clients after flushing events for the targeted client.
       * Flush event sgeE_ACK_TIMEOUT for out-timed clients. Clients might re-connect
       * when getting sgeE_ACK_TIMEOUT event.
       */
      if (now > (event_client.get<EV_last_heard_from>() + sge_gmt32_to_gmt64(timeout))) {
         ocs::tom::Element<ocs::tom::ET> new_event;
         uint32_t tmp_cur_event_nr = 0;

         DPRINTF("EVC timeout (%d s) (part 1/2)\n", timeout);
         WARNING(MSG_COM_ACKTIMEOUT4EV_ISUSIS, (int) timeout, event_client.get<EV_name>(),
            event_client.get<EV_id>(), commproc, (int) commid, host);

         /* yes, we have to remove this client after sending the sgeE_ACK_TIMEOUT event */
         do_remove = true;

         /* Create new ACK_TIMEOUT event and add it directly to the client event list */
         tmp_cur_event_nr = event_client.get<EV_next_number>();
         auto ack_timeout_event = sge_create_event(tmp_cur_event_nr, now, sgeE_ACK_TIMEOUT, 0, 0, nullptr, nullptr,
                                                   nullptr);
         ocs::tom::List<ocs::tom::ET> tmp_event_list_et = event_client.get<EV_events>();

         if (tmp_event_list_et) {
            new_event = tmp_event_list_et.push_back(std::move(ack_timeout_event));
            DPRINTF("Added sgeE_ACK_TIMEOUT to already existing event report list\n");
         } else {
            auto tmp_event_list = ocs::tom::ListPtr<ocs::tom::ET>::create("Events", ocs::tom::Hashing::Off);
            new_event = tmp_event_list->push_back(std::move(ack_timeout_event));
            event_client.set<EV_events>(std::move(tmp_event_list));
            DPRINTF("Created new Events list with sgeE_ACK_TIMEOUT event\n");
         }

         /* We have to set the correct next event number */
         event_client.set<EV_next_number>(tmp_cur_event_nr + 1);

         /* We log the new added sgeE_ACK_TIMEOUT event */
         DPRINTF("%d %s\n", ec_id, ocs_event_text(new_event).c_str());

         /* Set next send time to now, we want to deliver it */
         event_client.set<EV_next_send_time>(now);
      }

      /* do we have to deliver events ? */
      if (now >= event_client.get<EV_next_send_time>()) {
         if (!event_client.get<EV_busy>() || do_remove) {
            // REP_list carries lists of any type: the events (ET) go in as a typed list, what the report held
            // comes out raw
            /* put only pointer in report - dont copy */
            ocs::tom::RawListPtr report_held = report.exchange<REP_list>(event_client.exchange<EV_events>({}));

            if (update_func != nullptr) {
               update_func(ec_id, nullptr, report_list, update_func_arg);
               ret = CL_RETVAL_OK;
            } else {
               ret = ocs::gdi::ClientExecd::report_list_send(report_list, host, commproc, commid, 0);
               MONITOR_MESSAGES_OUT(monitor);
            }

            /* on failure retry is triggered automatically */
            if (ret == CL_RETVAL_OK) {
               now = sge_get_gmt64();

               switch (busy_handling) {
                  case EV_BUSY_UNTIL_RELEASED:
                  case EV_BUSY_UNTIL_ACK:
                     event_client.set<EV_busy>(1);
                     break;
                  default:
                     /* EV_BUSY_NO_HANDLING */
                     break;
               }

               event_client.set<EV_last_send_time>(now);
            }

            /* We reset this time even if the report list send failed because we
             * want to give failed clients a break before trying them again. */
            event_client.set<EV_next_send_time>(now + sge_gmt32_to_gmt64(deliver_interval));

            /* don't delete sent events - deletion is triggerd by ack's */
            event_client.exchange<EV_events>(
               ocs::tom::adopt<ocs::tom::ET>(report.exchange<REP_list>(std::move(report_held))));
         } else {
            MONITOR_EDT_BUSY(monitor);
         }
      } /*if */

      /*
       * if we have to remove the event client because of timeout we do it now, because
       * sgeE_ACK_TIMEOUT event was delivered.
       */
      if (do_remove) {
         DPRINTF("REMOVE EVC because of timeout (%d s) (part 2/2)\n", timeout);
         ERROR(MSG_COM_ACKTIMEOUT4EV_SUSIS, event_client.get<EV_name>(), event_client.get<EV_id>(),
            commproc, (int) commid, host);
         remove_event_client(event_client, false);
      }

      event_client = next_event_client;
   } /* while */

   ev_lock.unlock();
   DRETURN_VOID;
} /* send_events() */

/**
 * @brief Bring the next delivery to an event client forward
 *
 * The next delivery happens at the latest after @p interval seconds; if it is due now, the
 * event master is woken up.
 *
 * @param event_client the event client (EV), an element of the event client list
 * @param interval the longest delay of the next delivery, in seconds
 */
static void
flush_events(const ocs::tom::Element<ocs::tom::EV> event_client, const int interval) {
   DENTER(TOP_LAYER);

   uint64_t next_send = 0;
   uint64_t now = sge_get_gmt64();

   SGE_ASSERT(event_client);

   next_send = event_client.get<EV_next_send_time>();
   next_send = std::min(next_send, now + sge_gmt32_to_gmt64(interval));

   event_client.set<EV_next_send_time>(next_send);

   if (now >= next_send) {
      sge_event_master_flush_requests();
   }

   DPRINTF("%s: %s %d\tNOW: " sge_u64 " NEXT FLUSH: " sge_u64 " (%s,%s,%d)\n",
           __func__,
           ((event_client.get<EV_name>() != nullptr) ? event_client.get<EV_name>() : "<null>"),
           event_client.get<EV_id>(),
           now,
           next_send,
           ((event_client.get<EV_host>() != nullptr) ? event_client.get<EV_host>().c_str() : "<null>"),
           ((event_client.get<EV_commproc>() != nullptr) ? event_client.get<EV_commproc>() : "<null>"),
           event_client.get<EV_commid>());

   DRETURN_VOID;
} /* flush_events() */

/**
 * @brief Send all data to eventclient
 *
 * Sends all complete lists it subscribed to an eventclient.
 * If the event client receives a complete list instead of single events,
 * it should completely update it's database.
 *
 * @param event_client the event client to update
 * @param gdi_session the session the total update belongs to
 *
 * @note MT-NOTE: total_update() is MT safe, IF the function is invoked with
 *       MT-NOTE: 'LOCK_EVENT_CLIENT_LST' locked! This is in accordance with
 *       MT-NOTE: the acquire/release protocol as defined by the Cluster Scheduler
 *       MT-NOTE: Locking API.
 *       MT-NOTE: The lists are read from the data store which is active for the calling
 *       MT-NOTE: thread, and that must be GLOBAL - a thread reading its own snapshot
 *       MT-NOTE: would send the client the data the update is meant to deliver (CS-2624).
 *       MT-NOTE: Callers establish that with an EnterGlobalDataStore guard *before*
 *       MT-NOTE: taking the event client list lock, because LOCK_GLOBAL is always
 *       MT-NOTE: acquired before it - see send_events().
 */
static void
total_update(const ocs::tom::Element<ocs::tom::EV> event_client, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   // The lists read below are the ones of the data store this thread has active, and
   // that has to be GLOBAL - see the note above and EnterGlobalDataStore.
   blockEvents(event_client, sgeE_ALL_EVENTS, true);

   // the list events are queued as one unit, apart from a transaction of the caller, see OwnEventTransaction
   OwnEventTransaction transaction;

   total_update_event(event_client, sgeE_CALENDAR_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_CKPT_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_CENTRY_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_CONFIG_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_EXECHOST_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_CATEGORY_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_JOB_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_JOB_SCHEDD_INFO_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_PE_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_CQUEUE_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_SCHED_CONF, false, gdi_session);
   total_update_event(event_client, sgeE_USERSET_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_NEW_SHARETREE, false, gdi_session);
   total_update_event(event_client, sgeE_PROJECT_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_USER_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_HGROUP_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_RQS_LIST, false, gdi_session);
   total_update_event(event_client, sgeE_AR_LIST, false, gdi_session);

   transaction.commit(gdi_session);

   DRETURN_VOID;
} /* total_update() */


/** @brief Build the per-event-client subscription array from EV_subscribed.
 *
 * Transforms the EV_subscribed registration list into a fixed
 * sgeE_EVENTSIZE-element array, one entry per event type flagging whether it
 * is subscribed. Returns early when the EV_changed flag is not set.
 *
 * Each EVS_id is client-supplied and indexes the fixed-size array directly.
 * Entries whose id is outside (sgeE_ALL_EVENTS, sgeE_EVENTSIZE) are ignored so
 * the sink cannot perform an out-of-bounds write into sub_array (CWE-787,
 * CS-2340) — independent of any caller-side verification. Valid ids are
 * processed unchanged. An event whose filter or field selection cannot be
 * unpacked stays unsubscribed (CS-3361).
 *
 * @param event_el the event-client element (EV) whose subscription is (re)built
 */
static void build_subscription(const ocs::tom::Element<ocs::tom::EV> event_el) {
   DENTER(TOP_LAYER);

   ocs::tom::ConstList<ocs::tom::EVS> subscription = event_el.get<EV_subscribed>();

   if (!event_el.get<EV_changed>()) {
      DRETURN_VOID;
   }

   DPRINTF("rebuild event mask for client(id): %s(" sge_u32 ")\n", event_el.get<EV_name>(),
           event_el.get<EV_id>());

   // every entry starts unsubscribed, unblocked, without where, what and descriptor (the member initializers)
   auto *sub_array = new subscription_t[sgeE_EVENTSIZE];

   for (int i = 0; i < sgeE_EVENTSIZE; i++) {
      sub_array[i].subscription = EV_NOT_SUBSCRIBED;
      sub_array[i].blocked = false;
   }

   for (ocs::tom::ConstElement<ocs::tom::EVS> sub_el : subscription) {
      uint32_t event = sub_el.get<EVS_id>();

      // EVS_id is client-supplied; reject out-of-range ids so they cannot index
      // past the fixed sgeE_EVENTSIZE-element sub_array (CWE-787, CS-2340). Same
      // predicate as elem_select() and event_client_verify_subscription().
      if (event <= sgeE_ALL_EVENTS || event >= sgeE_EVENTSIZE) {
         DPRINTF("ignoring out-of-range EVS_id " sge_u32 " in subscription\n", event);
         continue;
      }

      sub_array[event].subscription = EV_SUBSCRIBED;
      sub_array[event].flush = sub_el.get<EVS_flush>() ? true : false;
      sub_array[event].flush_time = sub_el.get<EVS_interval>();

      // the where and what of the subscription arrive packed in a PACK element. An id given twice keeps the
      // filters of its last entry; the owners free those of the earlier one.
      // event_client_verify_subscription() rejects a registration whose filters cannot be unpacked. Should one
      // fail here all the same, the event is not delivered at all rather than unfiltered (CS-3361).
      ocs::tom::WhereData *where = nullptr;
      ocs::tom::WhatData *what = nullptr;
      const auto where_el = sub_el.get<EVS_where>();
      const auto what_el = sub_el.get<EVS_what>();
      const bool where_ok = !where_el || ocs_where_from_elem(where_el, &where);
      sub_array[event].where = ocs::tom::RawWherePtr(where);
      const bool what_ok = !what_el || ocs_what_from_elem(what_el, &what);
      sub_array[event].what = ocs::tom::RawWhatPtr(what);
      if (!where_ok || !what_ok) {
         ERROR(MSG_EVENT_INVALIDFILTER_U, event);
         sub_array[event].subscription = EV_NOT_SUBSCRIBED;
         sub_array[event].where.reset();
         sub_array[event].what.reset();
      }
   }

   free_subscription_array(static_cast<subscription_t *>(event_el.get<EV_sub_array>()));

   event_el.set<EV_sub_array>(sub_array);
   event_el.set<EV_changed>(false);

   DRETURN_VOID;
} /* build_subscription() */

/**
 * @brief Give up a subscription array that build_subscription() made
 *
 * The where and what of every entry free themselves with the array; the reduced descriptors that
 * getDescriptorL() cached are references and are released here.
 *
 * @param sub_array the array of #sgeE_EVENTSIZE entries, or nullptr for nothing to do; dangles afterwards
 */
static void free_subscription_array(subscription_t *sub_array) {
   if (sub_array == nullptr) {
      return;
   }
   for (int i = 0; i < sgeE_EVENTSIZE; i++) {
      if (sub_array[i].descr != nullptr) {
         ocs::tom::release_descr(sub_array[i].descr);
      }
   }
   delete[] sub_array;
}

/**
 * @brief Check suscription for new list events
 *
 * Checks, if sgeE*_LIST events have been added to the subscription of a
 * certain event client. If yes, send these lists to the event client.
 *
 * The events of a newly subscribed list are blocked in the new subscription until its list event went out, as
 * total_update() does for a registration (CS-3550): the list is copied now, and a change of it that is queued
 * before the list event - e.g. by a thread that changed the list before the copy - would reach the client before
 * the list it belongs to, an ADD for an object the list then holds again, a MOD or DEL for one it does not hold
 * yet. The copy holds these changes already.
 *
 * The caller queues the list events as one unit (OwnEventTransaction).
 *
 * @param old_subscription former subscription, may be nullptr
 * @param new_subscription new subscription; its blocked flags are set
 * @param event_client the event client object
 * @param event the event to check
 *
 * @see #total_update_event
 */
static void
check_send_new_subscribed_list(const subscription_t *old_subscription,
                               subscription_t *new_subscription,
                               const ocs::tom::Element<ocs::tom::EV> event_client, const ev_event event) {
   if ((new_subscription[event].subscription == EV_SUBSCRIBED) &&
      (old_subscription == nullptr || old_subscription[event].subscription == EV_NOT_SUBSCRIBED)) {
      block_events_of_list(new_subscription, event, true);
      total_update_event(event_client, event, true, ocs::SessionManager::GDI_SESSION_NONE);
   }
}

/**
 * @brief Does an event client reduce an event to a field selection?
 *
 * Hot path: no DENTER. A client without a subscription array counts as selecting fields, so it is never
 * preferred as the taker of the original event in sge_event_master_process_send().
 *
 * @param event_client event client to check
 * @param event event to check
 *
 * @return true if the client's subscription of @p event has a field selection (what), false if it takes
 *         the complete objects
 */
static bool eventclient_selects_fields(const ocs::tom::ConstElement<ocs::tom::EV> event_client,
                                       const ev_event event) {
   const auto *subscription = static_cast<const subscription_t *>(event_client.get<EV_sub_array>());
   return subscription == nullptr || subscription[event].what != nullptr;
}

/**
 * @brief Has event client subscribed an event?
 *
 * Checks if the given event client has a certain event subscribed.
 * For event clients that use session filtering additional conditions
 * must be fulfilled otherwise the event counts not as subscribed.
 *
 * @param event_client event client to check
 * @param event event to check
 * @param session session key of this event
 *
 * @return 0 = not subscribed, 1 = subscribed
 */
static int eventclient_subscribed(const ocs::tom::ConstElement<ocs::tom::EV> event_client, const ev_event event,
                                  const char *session) {
   DENTER(TOP_LAYER);

   const subscription_t *subscription = nullptr;
   const char *ec_session = nullptr;

   SGE_ASSERT(event_client);

   if (!event_client) {
      DRETURN(0);
   }

   subscription = (subscription_t *)event_client.get<EV_sub_array>();
   ec_session = event_client.get<EV_session>();

   if (subscription == nullptr) {
      DPRINTF("No subscription!\n");
      DRETURN(0);
   }

   if (ec_session) {
      if (session) {
         /* events that belong to a specific session are not subscribed
            in case the event client is not interested in that session */
         if (strcmp(session, ec_session)) {
            DPRINTF("Event session does not match client session\n");
            DRETURN(0);
         }
      } else {
         /* events that do not belong to a specific session are not
            subscribed if the event client is interested in events of a
            specific session.
            The only exception are list events, because list events do not
            belong to a specific session. These events require filtering on
            a more fine grained level */
         if (!IS_TOTAL_UPDATE_EVENT(event)) {
            DRETURN(0);
         }
      }
   }
   if (subscription[event].subscription == EV_SUBSCRIBED && !subscription[event].blocked) {
      DRETURN(1);
   }

   DRETURN(0);
}

/**
 * @brief Purge event list
 *
 * Remove all events from 'event_list' which do have an event id less than or
 * equal to 'event_number'.
 *
 * @param event_list event list (ET) of an event client, may be an empty handle
 * @param event_number event
 *
 * @return number of events purged.
 *
 * @note MT-NOTE: purge_event_list() is NOT MT safe.
 *       MT-NOTE:
 *       MT-NOTE: Do not call this function without having 'aList' locked!
 *
 * @bug BUGBUG-AD: If 'event_number' == 0, not events will be purged. However zero is
 *      BUGBUG-AD: also the id of 'sgeE_ALL_EVENTS'. Is this behaviour correct?
 */
static int purge_event_list(const ocs::tom::List<ocs::tom::ET> event_list, const uint32_t event_number) {
   DENTER(TOP_LAYER);

   int purged = 0;

   if (event_number == 0) {
      DRETURN(0);
   }

   auto ev = event_list.front();

   while (ev) {
      const auto tmp = ev;

      ev = ev.next();

      if (tmp.get<ET_number>() > event_number) {
         break;
      }

      event_list.erase(tmp);
      purged++;
   }

   DRETURN(purged);
} /* remove_events_from_client() */

/**
 * @brief Take the payload (ET_new_version) out of an event
 *
 * The typed exchange with the field's position fixed at compile time: no lookup per event. Hot path: no DENTER.
 *
 * @param event the event (ET)
 * @return the owner of the payload, empty if the event held none; the event holds none afterwards
 */
static ocs::tom::RawListPtr take_event_payload(const ocs::tom::Element<ocs::tom::ET> event) {
   return event.exchange<ET_new_version>({});
}

/**
 * @brief Put a payload (ET_new_version) into an event that holds none
 *
 * The counterpart of take_event_payload(). Hot path: no DENTER.
 *
 * @param event the event (ET), holding no payload
 * @param payload the owner of the payload, maybe empty; empty afterwards
 */
static void put_event_payload(const ocs::tom::Element<ocs::tom::ET> event, ocs::tom::RawListPtr payload) {
   // the event held no payload; should it have held one, the returned owner frees it instead of leaking
   event.exchange<ET_new_version>(std::move(payload));
}

/**
 * @brief Add one event to the event list of one client
 *
 * Reduces the payload to what the client subscribed and numbers the event. Hot path.
 *
 * The payload (ET_new_version) is typed only by the event type. It is reduced with the where and what of the
 * client's subscription, which work on a descriptor, so it is handled as a raw list here; list_select() runs
 * typed for the lists with a subscribable sub-list.
 *
 * @param event_client the event client (EV)
 * @param event the event (ET), an element of no list
 * @param copy_event true to add a copy and leave @p event to the caller; false to take @p event over, it is
 *        empty afterwards
 */
static void add_list_event_direct(const ocs::tom::Element<ocs::tom::EV> event_client,
                                  ocs::tom::ElementPtr<ocs::tom::ET> &event, const bool copy_event) {
   DENTER(TOP_LAYER);

   // the payload, runtime typed (see above)
   ocs::tom::RawListPtr lp;
   ocs::tom::RawListPtr clp;
   const auto type = static_cast<ev_event>(event->get<ET_type>());
   subscription_t *subscription = nullptr;
   const ocs::tom::WhereData *selection = nullptr;
   const ocs::tom::WhatData *fields = nullptr;
   const ocs::tom::FieldDescr *descr = nullptr;
   bool internal_client = false;

   SGE_ASSERT(event_client);

   if (event_client.get<EV_state>() != EV_connected) {
      /* the event client is not connected anymore, so we are not
         adding new events to it*/
      if (!copy_event) {
         event.reset();
      }
      DRETURN_VOID;
   }

   /* detect internal event clients */
   if (event_client.get<EV_update_function>() != nullptr) {
      internal_client = true;
   }

   /* if the total updates blocked the client, we have to unblock this list */
   blockEvents(event_client, type, false);

   /* Pull out payload for selecting */
   lp = take_event_payload(event.get());

   /* If the list is nullptr, no need to bother with any of this.  Plus, if we
    * did do this part with a nullptr list, the check for a clp with no
    * elements would kick us out. */
   if (lp) {
      subscription = static_cast<subscription_t *>(event_client.get<EV_sub_array>());
      selection = subscription[type].where.get();
      fields = subscription[type].what.get();

      if (fields) {
         descr = getDescriptorL(subscription, lp.get(), type);

         if (!list_select(subscription, type, &clp, lp.get(), selection, fields,
                          descr, internal_client)) {
            // the reduction with the cached descriptor, the list name sent to the client and, for an internal
            // client (hashed), no list for no match
            clp = ocs::tom::select_into_descr("updating list", lp.get(), selection, descr, fields,
                                              internal_client ? ocs::tom::Hashing::On : ocs::tom::Hashing::Off);
         }

         /* no elements in the event list, no need for an event */
         if (!SEND_EVENTS[type] && clp.get().size() == 0) {
            clp.reset();

            /* we are not making a copy, so we have to restore the old element */
            put_event_payload(event.get(), std::move(lp));

            if (!copy_event) {
               event.reset();
            }

            DPRINTF("Skipping event because it has no content for this client.\n");
            DRETURN_VOID;
         }

         /* If we're not making a copy, we have to free the original list.  If
          * we are making a copy, freeing the list is the responsibility of the
          * calling function. */
         if (!copy_event) {
            lp.reset();
         }
      } else if (copy_event) {
         /* If there's no what clause, and we want a copy, we copy the list */
         try {
            clp = lp.get().clone(internal_client ? ocs::tom::Hashing::On : ocs::tom::Hashing::Off);
         } catch (const ocs::tom::ListCoreError &) {
            // out of memory: the event goes out without objects, as the old lCopyListHash() returned none
         }
      } else {
         /* If there's no what clause, and we don't want to copy, we just reuse
          * the original list. */
         clp = std::move(lp);
         if (internal_client) {
            ocs::tom::make_hashable(clp.get());
         }
      }
   } /* if */

   /* If we're making a copy, copy the event and swap the orignial list
    * back into the original event. The event holds no payload at this point,
    * so the copy holds no list either. */
   ocs::tom::ElementPtr<ocs::tom::ET> ep;
   if (copy_event) {
      ep = event->clone();

      put_event_payload(event.get(), std::move(lp));
   } else {
      /* If we're not making a copy, reuse the original event. */
      ep = std::move(event);
   }

   /* Swap the new list into the working event. */
   put_event_payload(ep.get(), std::move(clp));

   /* fill in event number and increment
      EV_next_number of event recipient */
   const uint32_t number = event_client.get<EV_next_number>();
   event_client.set<EV_next_number>(number + 1);
   ep->set<ET_number>(number);

   /* build a new event list if not exists */
   ocs::tom::List<ocs::tom::ET> events = event_client.get<EV_events>();

   if (!events) {
      auto new_events = ocs::tom::ListPtr<ocs::tom::ET>::create("Events", ocs::tom::Hashing::Off);
      events = *new_events;
      event_client.set<EV_events>(std::move(new_events));
   }

   /* chain in new event */
   const auto added = events.push_back(std::move(ep));

   DPRINTF("%d %s\n", event_client.get<EV_id>(), ocs_event_text(added).c_str());

   /* check if event clients wants flushing */
   subscription = (subscription_t *)event_client.get<EV_sub_array>();

   if (type == sgeE_QMASTER_GOES_DOWN) {
      Event_Master_Control.is_prepare_shutdown = true;
      event_client.set<EV_busy>(0); /* can't be too busy for shutdown */
      flush_events(event_client, 0);
   } else if (type == sgeE_SHUTDOWN) {
      event_client.set<EV_busy>(0); /* can't be too busy for shutdown */
      flush_events(event_client, 0);
      /* the event client should be shutdown, so we do not add any events to it, after
         the shutdown event */
      event_client.set<EV_state>(EV_closing);
      // the shutdown grace period starts here, not at the last delivery (CS-3366)
      event_client.set<EV_closing_time>(sge_get_gmt64());
   } else if (subscription[type].flush) {
      DPRINTF("flushing event client\n");
      flush_events(event_client, subscription[type].flush_time);
   }

   DRETURN_VOID;
}

/**
 * @brief The object type whose master list a total update event delivers
 *
 * @param type the list event
 * @return the object type, or SGE_TYPE_ALL for an event that delivers no master list (sgeE_SCHED_CONF is built
 *         from the scheduler configuration, every other event is no list event)
 */
static sge_object_type
ocs_total_update_object_type(const ev_event type) {
   switch (type) {
      case sgeE_CALENDAR_LIST:
         return SGE_TYPE_CALENDAR;
      case sgeE_CKPT_LIST:
         return SGE_TYPE_CKPT;
      case sgeE_CENTRY_LIST:
         return SGE_TYPE_CENTRY;
      case sgeE_CONFIG_LIST:
         return SGE_TYPE_CONFIG;
      case sgeE_EXECHOST_LIST:
         return SGE_TYPE_EXECHOST;
      case sgeE_JOB_LIST:
         return SGE_TYPE_JOB;
      case sgeE_JOB_SCHEDD_INFO_LIST:
         return SGE_TYPE_JOB_SCHEDD_INFO;
      case sgeE_NEW_SHARETREE:
         return SGE_TYPE_SHARETREE;
      case sgeE_PE_LIST:
         return SGE_TYPE_PE;
      case sgeE_PROJECT_LIST:
         return SGE_TYPE_PROJECT;
      case sgeE_CQUEUE_LIST:
         return SGE_TYPE_CQUEUE;
      case sgeE_USER_LIST:
         return SGE_TYPE_USER;
      case sgeE_USERSET_LIST:
         return SGE_TYPE_USERSET;
      case sgeE_HGROUP_LIST:
         return SGE_TYPE_HGROUP;
      case sgeE_RQS_LIST:
         return SGE_TYPE_RQS;
      case sgeE_AR_LIST:
         return SGE_TYPE_AR;
      case sgeE_CATEGORY_LIST:
         return SGE_TYPE_CATEGORY;
      default:
         return SGE_TYPE_ALL;
   }
}

/**
 * @brief Create a total update event
 *
 * Creates an event delivering a certain list of objects for an event client.
 * For event clients that have subscribed a session list filtering can be done
 * here.
 *
 * The object type of the list is known only at run time: the function dispatches on it once
 * (ocs_with_object_type()) and copies the master list as a list of that type.
 *
 * @param event_client event client to receive the list
 * @param type event describing the list to update
 * @param new_subscription true if the client just subscribed the list; the subscription is not checked then
 * @param gdi_session the session the total update belongs to (not used, the event has none)
 */
static void total_update_event(const ocs::tom::Element<ocs::tom::EV> event_client, const ev_event type,
                               const bool new_subscription, [[maybe_unused]] const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   SGE_ASSERT(event_client);

   const uint32_t id = event_client.get<EV_id>();

   /* This test bothers me.  Technically, the GDI thread should just drop the
    * event in the send queue and forget about it.  However, doing this test
    * here could prevent the queuing of events that will later be determined
    * to be useless. */
   if (new_subscription || eventclient_subscribed(event_client, type, nullptr)) {
      // the payload (ET_new_version), typed by the event type only; the event takes it over
      ocs::tom::RawListPtr payload;

      if (type == sgeE_SCHED_CONF) {
         /* the only payload not built by the copy below, so a
          * MT_NO_TRANSFER field on SC would need handling here */
         payload = ocs::tom::RawListPtr(sconf_get_config_list());
      } else {
         const sge_object_type object_type = ocs_total_update_object_type(type);
         const bool dispatched = ocs_with_object_type(object_type, [&payload](const auto &entry) {
            using E = ocs_object_type_entry_t<decltype(entry)>;
            const auto master_list = ocs::DataStore::master_list<E::value>();
            if (master_list) {
               // the typed handles have no clone() without the MT_NO_TRANSFER fields, see
               // ocs_event_payload_clone(); the copy keeps the name of the master list
               payload = ocs::tom::RawListPtr(ocs::tom::copy_list(nullptr, master_list, false, SKIP_NO_TRANSFER));
            }
         });
         if (!dispatched) {
            WARNING(MSG_EVE_TOTALUPDATENOTHANDLINGEVENT_I, type);
            DRETURN_VOID;
         }
      }

      /* 'send_events()' will free the copy of the master list */
      add_list_event_for_client(id, 0, type, 0, 0, nullptr, nullptr, nullptr, std::move(payload),
                                ocs::SessionManager::GDI_SESSION_NONE);
   } /* if */

   DRETURN_VOID;
} /* total_update_event() */


/**
 * @brief The object type and the sub-type of the list fields holding a subscribable sub-list
 *
 * @tparam F the first list field
 * @tparam Rest the other list fields, of the same object type and sub-type
 */
template <auto F, auto... Rest>
struct OcsEventSubListFields {
   using Type = typename ocs::tom::FieldTraits<F>::Type;   ///< the object type holding the fields
   using Sub = typename ocs::tom::FieldTraits<F>::Sub;     ///< the type of the sub-list

   static_assert((std::is_same_v<typename ocs::tom::FieldTraits<Rest>::Type, Type> && ...),
                 "the sub-list fields are fields of one object type");
   static_assert((std::is_same_v<typename ocs::tom::FieldTraits<Rest>::Sub, Sub> && ...),
                 "the sub-list fields hold one sub-type");
};

/**
 * @brief Makes a reduced copy of an element with reducing sublists
 *
 * The function will apply the given filters for the element. Before the element
 * is reduced, the sub-lists of the fields @p F are removed from the element and
 * reduced. The reduced sub-lists are added to the reduced element and the original
 * element is restored. The sub-lists are only reduced, if the reduced element
 * still contains their fields.
 *
 * The selections are the where and what of the subscription, which work on a descriptor, so the
 * selection calls are the raw ops of ocs_Raw.h with the old contract; their results keep the types of the
 * element and of @p F.
 *
 * @tparam F the list fields holding the subscribable sub-list, of one object type and one sub-type
 * @param subscription subscription array
 * @param element the element to reduce
 * @param selection where filter
 * @param fields what filter
 * @param dp reduced descriptor
 * @param sub_type the event type of the sub-list, whose subscription holds the sub-list filters
 *
 * @return the reduced element, or an empty handle if the element does not match or something went wrong
 *
 * @note MT-NOTE: works only on the variables -> thread save
 */
template <auto... F>
static ocs::tom::ElementPtr<typename OcsEventSubListFields<F...>::Type>
ocs_event_select_elem(subscription_t *subscription,
                      const ocs::tom::Element<typename OcsEventSubListFields<F...>::Type> element,
                      const ocs::tom::WhereData *selection, const ocs::tom::WhatData *fields,
                      const ocs::tom::FieldDescr *dp, const int sub_type) {
   DENTER(TOP_LAYER);

   using T = typename OcsEventSubListFields<F...>::Type;
   using Sub = typename OcsEventSubListFields<F...>::Sub;

   if (!element) {
      DRETURN(nullptr);
   }

   if (sub_type <= sgeE_ALL_EVENTS || sub_type >= sgeE_EVENTSIZE) {
      /* TODO: SG: add error message */
      DPRINTF("wrong event sub type\n");
      DRETURN(nullptr);
   }

   /* get the filters for the sub lists */
   const ocs::tom::WhereData *sub_selection = subscription[sub_type].where.get();
   const ocs::tom::WhatData *sub_fields = subscription[sub_type].what.get();

   if (!sub_fields) {
      DPRINTF("no sub filter specified\n");
      // the selection keeps the type of the element
      DRETURN(ocs::tom::ElementPtr<T>::from_typed(
         ocs::tom::select_elem_into_descr(element.raw(), selection, dp, fields, ocs::tom::Hashing::Off).release()));
   }

   /* remove the sub-lists from the main element */
   std::array<ocs::tom::ListPtr<Sub>, sizeof...(F)> sub_lists;
   std::size_t i = 0;
   const auto take_out = [&]<auto G>() {
      sub_lists[i++] = element.template exchange<G>(ocs::tom::ListPtr<Sub>());
   };
   (take_out.template operator()<F>(), ...);

   /* get descriptor for reduced sub-lists */
   const ocs::tom::FieldDescr *sub_descr = nullptr;
   for (const auto &sub_list : sub_lists) {
      if (sub_list) {
         sub_descr = getDescriptorL(subscription, sub_list.get(), sub_type);
         break;
      }
   }

   /* copy the main element; the copy and the selections keep the type of the element */
   ocs::tom::ElementPtr<T> el;
   if (!fields) {
      /* there might be no filter for the main element, but for the sub-lists */
      el = ocs::tom::ElementPtr<T>::from_typed(ocs::tom::copy_elem(element.raw(), false, false));
   } else if (!dp) {
      /* for some reason, we did not get a descriptor for the target element */
      el = ocs::tom::ElementPtr<T>::from_typed(
         ocs::tom::select_elem_as(element.raw(), selection, fields, ocs::tom::Hashing::Off).release());
   } else {
      el = ocs::tom::ElementPtr<T>::from_typed(
         ocs::tom::select_elem_into_descr(element.raw(), selection, dp, fields, ocs::tom::Hashing::Off).release());
   }

   /* if we have a new reduced main element, copy the sub-lists, if they are still part of it */
   if (el) {
      i = 0;
      const auto put_reduced = [&]<auto G>() {
         if (sub_lists[i] && el->template has<G>()) {
            // the selection keeps the type of the sub-list
            el->template set<G>(ocs::tom::ListPtr<Sub>::from_typed(
               ocs::tom::select_into_descr("", sub_lists[i].get(), sub_selection, sub_descr, sub_fields,
                                           ocs::tom::Hashing::Off).release()));
         }
         i++;
      };
      (put_reduced.template operator()<F>(), ...);
   }

   /* restore the old sub-lists */
   i = 0;
   const auto put_back = [&]<auto G>() {
      static_cast<void>(element.template exchange<G>(std::move(sub_lists[i++])));
   };
   (put_back.template operator()<F>(), ...);

   DRETURN(el);
}

/**
 * @brief Reduce the objects of a list event whose objects hold a subscribable sub-list
 *
 * @tparam F the list fields holding the sub-list, see ocs_event_select_elem()
 * @param subscription subscription array
 * @param lp the event's objects, of the type of @p F (the event type says so)
 * @param selection where filter
 * @param fields what filter
 * @param descr reduced descriptor
 * @param do_hash create hash tables in the target list
 * @param sub_type the event type of the sub-list
 * @return the owner of the reduced list; empty without a reduced descriptor
 *
 * Part of list_select() on the delivery path: no DENTER of its own.
 */
template <auto... F>
static ocs::tom::RawListPtr
ocs_event_select_list(subscription_t *subscription, const ocs::tom::RawList lp, const ocs::tom::WhereData *selection,
                      const ocs::tom::WhatData *fields, const ocs::tom::FieldDescr *descr, const bool do_hash,
                      const int sub_type) {
   using T = typename OcsEventSubListFields<F...>::Type;

   if (descr == nullptr) {
      // a list without a descriptor cannot hold the reduced objects; the old code built none either
      return {};
   }

   auto reduced = ocs::tom::ListPtr<T>::create("update", descr,
                                               do_hash ? ocs::tom::Hashing::On : ocs::tom::Hashing::Off);
   // the events of the row carry objects of the type of the fields (EVENT_LIST); no check per event
   for (const auto element : ocs::tom::List<T>::from_typed(lp.raw())) {
      if (auto reduced_el = ocs_event_select_elem<F...>(subscription, element, selection, fields, descr,
                                                         sub_type)) {
         reduced->push_back(std::move(reduced_el));
      }
   }

   // the reduced list becomes the payload of the event (ET_new_version), typed by the event type only
   return ocs::tom::RawListPtr(std::move(reduced));
}

/**
 * @brief Makes a reduced job list duplication
 *
 * Only works on the events of lists with a subscribable sub-list (#EVENT_LIST).
 * All others are ignored. These events need some special handling and this is
 * done in this function. The JAT list e.g. can be subscribed by its self
 * and it is also part of the JB. If a JAT filter is set, this function
 * also filters the JAT lists in the JB lists.
 *
 * The row of #EVENT_LIST gives the object type of the event's objects, so each
 * row runs typed with its sub-list fields.
 *
 * @param subscription subscription array
 * @param type event type
 * @param[out] reduced_lp owner of the target list, set if the event was handled
 * @param lp source list (will be modified and restored)
 * @param selection where filter
 * @param fields what filter
 * @param descr reduced descriptor
 * @param do_hash create hash tables in the target list
 *
 * @return true, if the event was one of #EVENT_LIST with a sub-list filter
 */
static bool list_select(subscription_t *subscription, const int type, ocs::tom::RawListPtr *reduced_lp,
                        const ocs::tom::RawList lp, const ocs::tom::WhereData *selection,
                        const ocs::tom::WhatData *fields, const ocs::tom::FieldDescr *descr, const bool do_hash) {
   DENTER(TOP_LAYER);

   bool ret = false;
   int entry_counter;
   int event_counter;

   for (entry_counter = 0; entry_counter < LIST_MAX; entry_counter++) {
      event_counter = -1;
      while (EVENT_LIST[entry_counter][++event_counter] != -1) {
         if (type == EVENT_LIST[entry_counter][event_counter]) {
            int sub_type = -1;
            int i = -1;

            while (SOURCE_LIST[entry_counter][++i] != -1) {
               if (subscription[SOURCE_LIST[entry_counter][i]].what) {
                  sub_type = SOURCE_LIST[entry_counter][i];
                  break;
               }
            }

            if (sub_type != -1) {
               ret = true;
               switch (entry_counter) {
                  case 0:
                     *reduced_lp = ocs_event_select_list<JB_ja_tasks, JB_ja_template>(subscription, lp, selection,
                                                                                       fields, descr, do_hash,
                                                                                       sub_type);
                     break;
                  case 1:
                     *reduced_lp = ocs_event_select_list<CQ_qinstances>(subscription, lp, selection, fields, descr,
                                                                        do_hash, sub_type);
                     break;
                  default:
                     *reduced_lp = ocs_event_select_list<JAT_task_list>(subscription, lp, selection, fields, descr,
                                                                        do_hash, sub_type);
                     break;
               }
            } else {
               DPRINTF("no sub type filter specified\n");
            }
            DRETURN(ret);
         } /* end if */
      } /* end while */
   } /* end for */

   DRETURN(ret);
}

/**
 * @brief Search event client by adress
 *
 * Searches the event client list for an event client with the
 * specified commlib adress.
 * Returns a pointer to the event client object or
 * nullptr, if no such event client is registered.
 *
 * @param host hostname of the event client to search
 * @param commproc commproc of the event client to search
 * @param id id of the event client to search
 *
 * @return event client object or an empty handle.
 */
static ocs::tom::Element<ocs::tom::EV>
eventclient_list_locate_by_adress(const char *host, const char *commproc, const uint32_t id) {
   DENTER(TOP_LAYER);

   // the client list is owned by the event master; the caller holds the mutex
   for (const auto ep : ocs::tom::List<ocs::tom::EV>(Event_Master_Control.clients)) {
      if (ep.get<EV_commid>() == id && !sge_hostcmp(ep.get<EV_host>(), host) &&
          !strcmp(ep.get<EV_commproc>(), commproc)) {
         DRETURN(ep);
      }
   }

   DRETURN(nullptr);
}

/**
 * @brief Returns a reduced desciptor
 *
 * The descriptor is made once per subscription entry and cached there; free_subscription_array() releases it.
 * On the delivery path: no DENTER.
 *
 * @param subscription subscription array
 * @param list source list, of the type the event type names
 * @param type event type
 *
 * @return reduced descriptor or nullptr, if no what exists
 *
 * @note MT-NOTE: thread save, works only on the submitted variables.
 */
static const ocs::tom::FieldDescr *getDescriptorL(subscription_t *subscription,
                                    const ocs::tom::ConstRawList list, const int type) {
   const ocs::tom::FieldDescr *dp = nullptr;

   if (subscription[type].what) {
      if (!(dp = subscription[type].descr)) {
         // core of the old lGetReducedDescr()
         subscription[type].descr = ocs::tom::reduced_descr(list.descr(), subscription[type].what.get());
         dp = subscription[type].descr;
      }
   }

   return dp;
}

/**
 * @brief Gets the event client from the list
 *
 * Returns the event client with the given id, or an empty handle if no such
 * event client exists.
 *
 * @param id the client id
 *
 * Trivial lookup on the delivery path: no DENTER.
 *
 * @return The event client with the given id, or an empty handle if no such event client exists.
 *
 * @note MT-NOTE: NOT thread safe.  Requires caller to hold Event_Master_Control.mutex.
 */
static ocs::tom::Element<ocs::tom::EV> get_event_client(const uint32_t id) {
   // the client list is owned by the event master and holds EV elements
   return ocs::tom::List<ocs::tom::EV>(Event_Master_Control.clients).find_first<EV_id>(id);
}

/**
 * @brief Gets a new dynamic id
 *
 * Returns the next available dynamic event client id.  The id returned will
 * be between EV_ID_FIRST_DYNAMIC and Event_Master_Control.max_event_clients +
 * EV_ID_FIRST_DYNAMIC.
 *
 * @return The next available dynamic event client id.
 *
 * @note MT-NOTE: allocate_new_dynamic_id() is thread safe,
 *       when the caller holds Event_Master_Control.mutex.
 */
static uint32_t
allocate_new_dynamic_id(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   uint32_t id = 0;

   // the id range list is a raw member of the event master, taken over while the caller holds the mutex
   // and handed back below
   ocs::tom::ListPtr<ocs::tom::RN> client_ids(Event_Master_Control.client_ids);
   Event_Master_Control.client_ids = nullptr;
   if (range_list_is_empty(client_ids)) {
      ERROR(MSG_TO_MANY_DYNAMIC_EC_U, Event_Master_Control.max_event_clients);
      answer_list_add(answer_list, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
   } else {
      id = range_list_get_first_id(client_ids, answer_list);
      if (id != 0) {
         range_list_remove_id(client_ids, answer_list, id);
         /* compress the range list to reduce fragmentation
          * JG: TODO: do we need to compress here?
          */
         range_list_compress(client_ids);
      }
   }
   Event_Master_Control.client_ids = client_ids.release();

   DRETURN(id);
}

/**
 * @brief Gives a dynamic event client id back
 *
 * The id is inserted into the range list of free ids again, unless it lies
 * beyond the current maximum of dynamic event clients.
 *
 * @param answer_list AN list receiving errors
 * @param id the id to give back
 *
 * @note MT-NOTE: free_dynamic_id() is thread safe,
 *       when the caller holds Event_Master_Control.mutex.
 */
static void
free_dynamic_id(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t id) {
   if (id < Event_Master_Control.max_event_clients + EV_ID_FIRST_DYNAMIC) {
      // the id range list is a raw member of the event master, taken over while the caller holds the mutex
      ocs::tom::ListPtr<ocs::tom::RN> client_ids(Event_Master_Control.client_ids);
      Event_Master_Control.client_ids = nullptr;
      range_list_insert_id(client_ids, answer_list, id);

      /* compress the range list to reduce fragmentation */
      range_list_compress(client_ids);
      Event_Master_Control.client_ids = client_ids.release();
   }
}

/**
 * @brief Commit the queued events
 *
 * @param gdi_session the session the queued events belong to
 *
 * Sends any events that this thread currently has queued and clears the
 * queue.
 *
 * @return Whether the call succeeded.
 *
 * @note MT-NOTE: sge_commit is thread safe.
 */
bool
sge_commit(uint64_t gdi_session) {
   DENTER(TOP_LAYER);
   bool ret = true;

   GET_SPECIFIC(event_master_transaction_t, t_store, sge_event_master_init_transaction_store, Event_Master_Control.transaction_key);
   if (t_store->is_transaction) {
      t_store->is_transaction = false;

      // thread local storage of this thread's transaction
      const ocs::tom::List<ocs::tom::EVR> transaction_requests(t_store->transaction_requests);
      if (!transaction_requests.empty()) {
         add_list_event_for_client_after_commit(nullptr, transaction_requests, gdi_session);
      }
   } else {
      WARNING("attempting to commit an event master transaction, but no transaction is open");
      ret = false;
   }

   DRETURN(ret);
}

/**
 * @brief Blocks or unblocks events
 *
 * In case that global update events have to be send, this function
 * blocks all events for that list, or unblocks it.
 *
 * Called per event on the delivery path: no DENTER.
 *
 * @param event_client the event client (EV)
 * @param ev_type the list event whose events are (un)blocked, or sgeE_ALL_EVENTS for every subscribed list
 * @param isBlock true to block, false to unblock
 *
 * @note MT-NOTE: blockEvents() is thread safe, when the caller holds Event_Master_Control.mutex.
 */
static void blockEvents(const ocs::tom::Element<ocs::tom::EV> event_client, const ev_event ev_type,
                        const bool isBlock) {
   block_events_of_list(static_cast<subscription_t *>(event_client.get<EV_sub_array>()), ev_type, isBlock);
}

/**
 * @brief Blocks or unblocks the events of a list in a subscription array
 *
 * The work of blockEvents(), on a subscription array that need not be the one of the client yet: a changed
 * subscription is built aside and set at the client afterwards (CS-3550).
 *
 * Called per event on the delivery path: no DENTER.
 *
 * @param sub_array the subscription array, may be nullptr
 * @param ev_type the list event whose events are (un)blocked, or sgeE_ALL_EVENTS for every subscribed list
 * @param isBlock true to block, false to unblock
 */
static void block_events_of_list(subscription_t *sub_array, const ev_event ev_type, const bool isBlock) {
   if (sub_array != nullptr) {
      int i = -1;
      if (ev_type == sgeE_ALL_EVENTS) { /* block all subscribed events, for which are list events subscribed */
         while (total_update_events[++i] != -1) {
            if (sub_array[total_update_events[i]].subscription == EV_SUBSCRIBED) {
               int y = -1;
               while (block_events[i][++y] != -1) {
                  sub_array[block_events[i][y]].blocked = isBlock;
               }
            }
         }
      } else {
         while (total_update_events[++i] != -1) {
            if (total_update_events[i] == ev_type) {
               int y = -1;
               while (block_events[i][++y] != -1) {
                 sub_array[block_events[i][y]].blocked = isBlock;
               }
               break;
            }
         }
      }
   }
}

/**
 * @brief flush all requests
 *
 * Triggers immediate processing of all requests.
 * After processing requests the events are delivered to clients.
 *
 * @note The former name of the function (set_flush) suggested that events were immediately flushed.
 *       This is not the case! First all requests are processed, only then the events are delivered.
 *       Processing the events can take some time (e.g. when a total update of a client is requested.
 *       We might want to set a flag to signal that the existing events shall be delivered first.
 *
 * @param force if true, the delivery (the condition variable) is signalled again, even if it was
 *              already signalled
 */
void sge_event_master_flush_requests(bool force) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex cond_lock("event_master_cond_mutex", &Event_Master_Control.cond_mutex);
   if (!Event_Master_Control.delivery_signaled || force) {
      Event_Master_Control.delivery_signaled = true;
      pthread_cond_signal(&Event_Master_Control.cond_var);
   }
   cond_lock.unlock();

   DRETURN_VOID;
}

/**
 * @brief Require commits (make multipe object changes atomic)
 *
 * Enables transactions on events. So far a rollback is not supported. It allows to accumulate
 * events, while multiple objects are modified and events are issued and to submit them as
 * one event package. There can only be one event session open at a time. The transaction_mutex
 * will block multiple calles to this method.
 * The method cannot be called recursivly, and sge_commit has to be called to close the transaction.
 *
 * @note MT-NOTE: sge_set_commit_required is thread safe.  Transactional event
 *       processing is handled for each thread individually.
 */
void sge_set_commit_required() {
   DENTER(TOP_LAYER);

   /* need a new C block, as the GET_SPECIFIC macro declares new variables */
   {
      GET_SPECIFIC(event_master_transaction_t, t_store, sge_event_master_init_transaction_store, Event_Master_Control.transaction_key);
      if (t_store->is_transaction) {
         WARNING("attempting to open a new event master transaction, but we already have a transaction open");
      } else {
         t_store->is_transaction = true;
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Work through the queued event master requests
 *
 * The delivery thread's main step: registrations, subscription changes,
 * acknowledgements and newly added events are all queued as requests and
 * applied here under the event master lock.
 *
 * @param monitor monitoring handle
 */
void sge_event_master_process_requests(monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::EVR> requests;

   /*
    * get the request list
    * put a new empty list in place to allow new requests while we process the old ones
    */
   {
      ocs::uti::ScopedMutex request_lock("event_master_request_mutex", &Event_Master_Control.request_mutex);

      if (!ocs::tom::ConstList<ocs::tom::EVR>(Event_Master_Control.requests).empty()) {
         // the request list is owned by the event master and of EVR; this thread takes it over
         requests = ocs::tom::ListPtr<ocs::tom::EVR>(Event_Master_Control.requests);
         Event_Master_Control.requests =
            ocs::tom::ListPtr<ocs::tom::EVR>::create("Event Master Requests", ocs::tom::Hashing::Off).release();
      }
   }

   /* if there have been any requests - process them */
   if (requests) {
      while (const auto request = requests->front()) {
         switch (request.get<EVR_operation>()) {
            case EVR_ADD_EVC:
               sge_event_master_process_add_event_client(request, monitor);
               break;
            case EVR_MOD_EVC:
               sge_event_master_process_mod_event_client(request, false, monitor);
               break;
            case EVR_MOD_EVC_OF_USER:
               sge_event_master_process_mod_event_client(request, true, monitor);
               break;
            case EVR_DEL_EVC:
               break;
            case EVR_ADD_EVENT:
               sge_event_master_process_send(request, monitor);
               break;
            case EVR_ACK_EVENT:
               sge_event_master_process_ack(request, false, monitor);
               break;
            case EVR_ACK_EVENT_OF_USER:
               sge_event_master_process_ack(request, true, monitor);
               break;
         }

         requests->erase(request);
      }
   }

   DRETURN_VOID;
}
