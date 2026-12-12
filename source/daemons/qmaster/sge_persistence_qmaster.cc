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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Spooling an object and announcing the change as one operation
 */

#include <cstring>
#include <string>

#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_component.h"
#include "uti/sge_time.h"

#include "tom/ocs_Types.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_SPC.h"

#include "sgeobj/ocs_object_type.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_host.h"

#include "spool/sge_spooling.h"
#include "spool/loader/sge_spooling_loader.h"

#include <cinttypes>
#include "evm/sge_event_master.h"
#include "sge_persistence_qmaster.h"
#include "msg_qmaster.h"
#include "ocs_Bootstrap.h"
#include "ocs_JobAddTiming.h"

static unsigned long spooling_wait_time = 0;

/** @brief Open the spooling backend at startup
 *
 * @param answer_list receives messages for the caller
 * @return true on success
 */
bool
sge_initialize_persistence(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   bool ret = true;

   const char *spooling_method = ocs::Bootstrap::get_spooling_method();
   const char *spooling_lib = ocs::Bootstrap::get_spooling_lib();
   const char *spooling_params = ocs::Bootstrap::get_spooling_params();


   // test hook; strict (CS-3438): a value that is no number is ignored with a warning, atoi() made it 0
   if (const char *wait_time = getenv("SGE_TEST_SPOOLING_WAIT_TIME"); wait_time != nullptr) {
      if (!ocs::uti::parse_number(wait_time, spooling_wait_time)) {
         WARNING("SGE_TEST_SPOOLING_WAIT_TIME \"%s\" is no number, it is ignored", wait_time);
         spooling_wait_time = 0;
      }
   }

   /* create spooling context; the spooling loader creates it as SPC */
   const auto spooling_context = ocs::tom::Element<ocs::tom::SPC>::from_typed(
           spool_create_dynamic_context(answer_list, spooling_method, spooling_lib, spooling_params));
   if (!spooling_context) {
      /* error message created in spool_create_dynamic_context */
      ret = false;
   } else {
      /* set options: enable recovery at startup (bdb) */
      spool_set_option(answer_list, spooling_context, "recover=true");

      /* startup spooling context */
      if (!spool_startup_context(answer_list, spooling_context, true)) {
         /* error message created in spool_startup_context */
         ret = false;
      } else {
         /* set this context as default */
         spool_set_default_context(spooling_context);
      }
   }

   DRETURN(ret);
}

/** @brief Arm the timer that flushes deferred spool writes
 */
void
sge_initialize_persistance_timer() {
   DENTER(TOP_LAYER);

   te_event_t ev = nullptr;

   te_register_event_handler(spooling_trigger_handler, TYPE_SPOOLING_TRIGGER);

   ev = te_new_event(sge_get_gmt64(), TYPE_SPOOLING_TRIGGER, ONE_TIME_EVENT, 0, 0, nullptr);
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/** @brief Flush and close the spooling backend
 *
 * @param answer_list receives messages for the caller
 * @return true on success
 */
bool
sge_shutdown_persistence(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   bool ret = true;
   uint64_t time = 0;
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   /* trigger spooling actions (flush data) */
   if (!spool_trigger_context(&alp, spool_get_default_context(), 0, &time)) {
      answer_list_output(&alp);
   }

   // shutdown spooling: take the default context (set in sge_initialize_persistence()) out of the default list,
   // so that spool_get_default_context() gives nothing afterwards, and free it here (CS-3191)
   auto context = ocs_spool_clear_default_context();
   if (context) {
      if (answer_list != nullptr) {
         spool_shutdown_context(answer_list, context.get());
      } else {
         ocs::tom::ListPtr<ocs::tom::AN> local_answer;
         spool_shutdown_context(&local_answer, context.get());
         answer_list_output(&local_answer);
      }

      context.reset();
   }

   DRETURN(ret);
}

/** @brief Flush whatever is waiting to be spooled
 *
 * @param anEvent the timed event that fired
 * @param monitor for monitoring qmaster threads
 */
void
spooling_trigger_handler(te_event_t anEvent, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   uint64_t next_trigger = 0;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   te_event_t ev = nullptr;

   /* trigger spooling regular actions */
   if (!spool_trigger_context(&answer_list, spool_get_default_context(),
                              te_get_when(anEvent), &next_trigger)) {
      answer_list_output(&answer_list);
   }

   /* validate next_trigger. If it is invalid, set it to one minute after now */
   uint64_t now = sge_get_gmt64();
   if (next_trigger <= now) {
      next_trigger = now + sge_gmt32_to_gmt64(60);
   }

   /* set timerevent for next trigger */
   ev = te_new_event(next_trigger, te_get_type(anEvent), ONE_TIME_EVENT, 0, 0, nullptr);
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/**
 * @brief Send event and spool
 *
 * Spools (writes or deletes) an object.
 * If spooling was successful, send the given event.
 * Finally, the changed bits (information, which fields of the object
 * and it's subobjects were changed) is cleared.
 *
 * @param answer_list to return error messages
 * @param timestamp timestamp of object change, if 0 is passed, use current date/time
 * @param event the event to send
 * @param intkey1 an integer key (job_id)
 * @param intkey2 a second integer key (ja_task_id)
 * @param strkey a string key (all other keys)
 * @param strkey2 a string key (all other keys)
 * @param session events session key
 * @param object the object to spool and send
 * @param sub_object1 optionally a sub object (ja_task)
 * @param sub_object2 optionally a sub sub object (pe_task)
 * @param send_event shall we send an event, or only spool?
 * @param spool shall we spool or only send an event?
 *
 * @return true on success, false on error. answer_list will contain an error description
 *
 * @param gdi_session the session the change belongs to
 *
 * @note From an academic standpoint, the parameter spool shouldn't be needed.
 *       Whenever an object changes and a change event is created, the data
 *       basis should also be updated (spooled).
 */
bool
sge_event_spool(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, uint64_t timestamp, ev_event event, uint32_t intkey1,
                uint32_t intkey2, const char *strkey, const char *strkey2, const char *session,
                ocs::tom::ElementData *object, ocs::tom::ElementData *sub_object1, ocs::tom::ElementData *sub_object2,
                bool send_event, bool spool, uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   bool ret = true;
   const char *key = nullptr;
   sge_object_type object_type;
   ocs::tom::ElementData *element = nullptr;
   bool do_delete = false;
   // holds the key when it is built; written at most once, so key stays valid
   std::string buffer;

   /*for testing a fixed gid_error, this has been introduced. We need it to slowdown*/
   /*the spooling mechanism, to simulate the situation where this error appears*/
   if (spooling_wait_time != 0) {
      unsigned long sleep_time = spooling_wait_time;
      bool do_sleep = false;
      do {
         /*
          * find out if there is a qping -dump client connected to qmaster
          */
         cl_com_handle_t *handle = cl_com_get_handle("qmaster", 1);
         if (handle != nullptr) {
            if (handle->debug_client_setup != nullptr) {
               if (handle->debug_client_setup->dc_mode != CL_DEBUG_CLIENT_OFF) {
                  do_sleep = true;
               } else {
                  do_sleep = false;
               }
            }
         }

         if (do_sleep) {
            usleep(1000000);
            sleep_time--;
         }
      } while (sleep_time > 0 && do_sleep);
   }

   switch (event) {
      case sgeE_CALENDAR_LIST:
      case sgeE_CALENDAR_ADD:
      case sgeE_CALENDAR_DEL:
      case sgeE_CALENDAR_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_CALENDAR;
         break;
      case sgeE_CKPT_LIST:
      case sgeE_CKPT_ADD:
      case sgeE_CKPT_DEL:
      case sgeE_CKPT_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_CKPT;
         break;
      case sgeE_CENTRY_LIST:
      case sgeE_CENTRY_ADD:
      case sgeE_CENTRY_DEL:
      case sgeE_CENTRY_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_CENTRY;
         break;
      case sgeE_CONFIG_LIST:
      case sgeE_CONFIG_ADD:
      case sgeE_CONFIG_DEL:
      case sgeE_CONFIG_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_CONFIG;
         break;
      case sgeE_EXECHOST_LIST:
      case sgeE_EXECHOST_ADD:
      case sgeE_EXECHOST_DEL:
      case sgeE_EXECHOST_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_EXECHOST;
         break;
      case sgeE_JATASK_ADD:
      case sgeE_JATASK_DEL:
      case sgeE_JATASK_MOD:
         key = ocs_job_key_append(buffer, intkey1, intkey2, strkey).c_str();
         element = sub_object1;
         object_type = SGE_TYPE_JATASK;
         break;
      case sgeE_PETASK_ADD:
      case sgeE_PETASK_DEL:
         key = ocs_job_key_append(buffer, intkey1, intkey2, strkey).c_str();
         element = sub_object2;
         object_type = SGE_TYPE_PETASK;
         break;
      case sgeE_JOB_LIST:
      case sgeE_JOB_ADD:
      case sgeE_JOB_DEL:
      case sgeE_JOB_MOD:
      case sgeE_JOB_USAGE:
      case sgeE_JOB_FINAL_USAGE:
      case sgeE_JOB_FINISH:
         key = ocs_job_key_append(buffer, intkey1, intkey2, strkey).c_str();
         element = object;
         object_type = SGE_TYPE_JOB;
         break;
      case sgeE_JOB_SCHEDD_INFO_LIST:
      case sgeE_JOB_SCHEDD_INFO_ADD:
      case sgeE_JOB_SCHEDD_INFO_DEL:
      case sgeE_JOB_SCHEDD_INFO_MOD:
         key = ocs_job_key_append(buffer, intkey1, intkey2, strkey).c_str();
         element = object;
         object_type = SGE_TYPE_JOB_SCHEDD_INFO;
         break;
      case sgeE_NEW_SHARETREE:
         /* we have only one sharetree - there is no key */
         key = "sharetree";
         element = object;
         object_type = SGE_TYPE_SHARETREE;
         break;
      case sgeE_PE_LIST:
      case sgeE_PE_ADD:
      case sgeE_PE_DEL:
      case sgeE_PE_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_PE;
         break;
      case sgeE_PROJECT_LIST:
      case sgeE_PROJECT_ADD:
      case sgeE_PROJECT_DEL:
      case sgeE_PROJECT_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_PROJECT;
         break;
      case sgeE_ACK_TIMEOUT:
      case sgeE_QMASTER_GOES_DOWN:
         key = strkey;
         element = object;
         /* nothing to spool for this event */
         object_type = SGE_TYPE_ALL;
         break;
      case sgeE_CQUEUE_LIST:
      case sgeE_CQUEUE_ADD:
      case sgeE_CQUEUE_DEL:
      case sgeE_CQUEUE_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_CQUEUE;
         break;
      case sgeE_QINSTANCE_ADD:
      case sgeE_QINSTANCE_DEL:
      case sgeE_QINSTANCE_MOD:
      case sgeE_QINSTANCE_SOS:
      case sgeE_QINSTANCE_USOS:
         // printed with SFN before: each part is cut at 100 characters, and a missing key keeps the text glibc
         // printed for a nullptr; the cut is kept, although other writers build this key uncut (CS-3463)
         {
            const char *cqueue_part = strkey != nullptr ? strkey : "(null)";
            const char *host_part = strkey2 != nullptr ? strkey2 : "(null)";
            buffer.append(cqueue_part, strnlen(cqueue_part, 100));
            buffer.push_back('/');
            buffer.append(host_part, strnlen(host_part, 100));
         }
         key = buffer.c_str();
         element = object;
         object_type = SGE_TYPE_QINSTANCE;
         break;
      case sgeE_SCHED_CONF:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_SCHEDD_CONF;
         break;
      case sgeE_SCHEDDMONITOR:
      case sgeE_SHUTDOWN:
         key = strkey;
         element = object;
         /* nothing to spool for this event */
         object_type = SGE_TYPE_ALL;
         break;
      case sgeE_USER_LIST:
      case sgeE_USER_ADD:
      case sgeE_USER_DEL:
      case sgeE_USER_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_USER;
         break;
      case sgeE_USERSET_LIST:
      case sgeE_USERSET_ADD:
      case sgeE_USERSET_DEL:
      case sgeE_USERSET_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_USERSET;
         break;
      case sgeE_RQS_LIST:
      case sgeE_RQS_ADD:
      case sgeE_RQS_DEL:
      case sgeE_RQS_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_RQS;
         break;
      case sgeE_HGROUP_LIST:
      case sgeE_HGROUP_ADD:
      case sgeE_HGROUP_DEL:
      case sgeE_HGROUP_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_HGROUP;
         break;
      case sgeE_AR_LIST:
      case sgeE_AR_ADD:
      case sgeE_AR_DEL:
      case sgeE_AR_MOD:
         key = ocs::uti::append_number(buffer, intkey1).c_str();
         element = object;
         object_type = SGE_TYPE_AR;
         break;
      case sgeE_RL_LIST:
      case sgeE_RL_ADD:
      case sgeE_RL_DEL:
      case sgeE_RL_MOD:
         key = strkey;
         element = object;
         object_type = SGE_TYPE_RL;
         break;
      default:
         /* nothing to spool */
         object_type = SGE_TYPE_ALL;
         ret = false;
         break;
   }

   /* only continue in case of valid event */
   if (ret) {
      switch (event) {
         case sgeE_CALENDAR_DEL:
         case sgeE_CKPT_DEL:
         case sgeE_CENTRY_DEL:
         case sgeE_CONFIG_DEL:
         case sgeE_EXECHOST_DEL:
         case sgeE_JATASK_DEL:
         case sgeE_PETASK_DEL:
         case sgeE_JOB_DEL:
         case sgeE_JOB_SCHEDD_INFO_DEL:
         case sgeE_PE_DEL:
         case sgeE_PROJECT_DEL:
         case sgeE_CQUEUE_DEL:
         case sgeE_QINSTANCE_DEL:
         case sgeE_USER_DEL:
         case sgeE_USERSET_DEL:
         case sgeE_RQS_DEL:
         case sgeE_HGROUP_DEL:
         case sgeE_AR_DEL:
         case sgeE_RL_DEL:
            do_delete = true;
            break;
         case sgeE_NEW_SHARETREE:
            if (object == nullptr) {
               do_delete = true;
            }
            break;
         default:
            do_delete = false;
            break;
      }

      /* if spooling was requested and we have an object type to spool */
      if (spool && object_type != SGE_TYPE_ALL) {
         /* use an own answer list for the low level spooling operation.
          * in case of error, generate a high level error message.
          */
         ocs::tom::ListPtr<ocs::tom::AN> spool_answer_list;
         if (do_delete) {
            ret = spool_delete_object(&spool_answer_list, spool_get_default_context(),
                                      object_type, key);
         } else {
            /*
             * CS-1597: for exec hosts only static load values shall be spooled.
             * The stripping of dynamic load values is done by the spooling
             * write functions, so that it applies to every spooling path and
             * not only to the ones going through sge_event_spool().
             */
            // CS-3368: the write alone, apart from the event; times nothing outside a timed job add
            const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::SPOOL_WRITE);
            ret = spool_write_object(&spool_answer_list, spool_get_default_context(),
                                     element, key, object_type);
         }
         /* output low level error messages */
         answer_list_output(&spool_answer_list);

         /* in case of error: generate error message for caller */
         if (!ret) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                    ANSWER_QUALITY_ERROR,
                                    do_delete ?
                                    MSG_PERSISTENCE_DELETE_FAILED_S :
                                    MSG_PERSISTENCE_WRITE_FAILED_S,
                                    key);

         }
      }
   }

   /* send event only, if spooling succeeded */
   if (ret) {
      if (send_event) {
         // the object type is chosen per event above: dispatch on it once and send the element typed
         const bool sent = ocs_with_object_type(object_type, [&](const auto &entry) {
            using T = typename ocs_object_type_entry_t<decltype(entry)>::type;
            // the element was picked by the event above (object, array task or parallel task) and is of the
            // event's object type; no check, the event was sent unchecked before
            sge_add_event(timestamp, event, intkey1, intkey2, strkey, strkey2, session,
                          ocs::tom::Element<T>::from_typed(element), gdi_session);
         });
         if (!sent) {
            // the events without an object type (acknowledge timeout, qmaster going down, scheduler
            // monitoring, shutdown) carry no object
            sge_add_event(timestamp, event, intkey1, intkey2, strkey, strkey2, session, nullptr, gdi_session);
         }
      }
   }

   DRETURN(ret);
}

