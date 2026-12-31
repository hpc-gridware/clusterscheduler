#___INFO__MARK_BEGIN_NEW__
###########################################################################
#  
#  Copyright 2024-2026 HPC-Gridware GmbH
#  
#  Licensed under the Apache License, Version 2.0 (the "License");
#  you may not use this file except in compliance with the License.
#  You may obtain a copy of the License at
#  
#      http://www.apache.org/licenses/LICENSE-2.0
#  
#  Unless required by applicable law or agreed to in writing, software
#  distributed under the License is distributed on an "AS IS" BASIS,
#  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#  See the License for the specific language governing permissions and
#  limitations under the License.
#  
###########################################################################
#___INFO__MARK_END_NEW__

# test/daemons/qmaster

add_executable(test_qmaster_timed_event
      test_qmaster_timed_event.cc
      ../../../source/daemons/qmaster/sge_qmaster_timed_event.cc)
target_include_directories(test_qmaster_timed_event PRIVATE "./")
target_link_libraries(test_qmaster_timed_event PRIVATE sched mir evc sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_timed_event COMMAND test_qmaster_timed_event)

# The tests that need a running qmaster and run in the testsuite check module_test_cluster carry the label
# needs_cell; check_needs_cell (test/code_checks) keeps the label and that list equal (CS-3493).

# CS-2438: the reserved host group guards live in the qmaster (hgroup_del(),
# hgroup_mod()) and need a data store, a GDI packet and spooling -- so unlike
# test_sgeobj_hgroup this one talks to a RUNNING qmaster over GDI.
# Registered but DISABLED, like test_mir_basic and test_spool: a plain ctest run
# has no cluster. Installed into testbin/ so a testsuite check can drive it.
add_executable(test_qmaster_hgroup_reserved test_qmaster_hgroup_reserved.cc)
target_include_directories(test_qmaster_hgroup_reserved PRIVATE "./")
target_link_libraries(test_qmaster_hgroup_reserved PRIVATE gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_hgroup_reserved COMMAND test_qmaster_hgroup_reserved)
set_tests_properties(test_qmaster_hgroup_reserved PROPERTIES DISABLED TRUE LABELS needs_cell)

# CS-2451: stage 2 only maintains the resolved host list cache, nothing reads it
# yet -- so no existing test can notice it going wrong. This one checks the cache
# directly against a fresh tree walk. Needs a RUNNING qmaster; same DISABLED +
# installed treatment as test_qmaster_hgroup_reserved above.
add_executable(test_qmaster_hgroup_cache test_qmaster_hgroup_cache.cc)
target_include_directories(test_qmaster_hgroup_cache PRIVATE "./")
target_link_libraries(test_qmaster_hgroup_cache PRIVATE gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_hgroup_cache COMMAND test_qmaster_hgroup_cache)
set_tests_properties(test_qmaster_hgroup_cache PROPERTIES DISABLED TRUE LABELS needs_cell)

# CS-2822: which command and target a modifying stored procedure may arrive
# under is enforced where the request is dispatched, and the permission checks
# behind it need a data store and a live GDI packet -- so this one talks to a
# RUNNING qmaster over GDI, the way a client would. Same DISABLED + installed
# treatment as test_qmaster_hgroup_reserved above: a plain ctest run has no
# cluster, and a testsuite check drives it.
add_executable(test_qmaster_procedure_mod test_qmaster_procedure_mod.cc)
target_include_directories(test_qmaster_procedure_mod PRIVATE "./")
target_link_libraries(test_qmaster_procedure_mod PRIVATE procedure gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_procedure_mod COMMAND test_qmaster_procedure_mod)
set_tests_properties(test_qmaster_procedure_mod PROPERTIES DISABLED TRUE LABELS needs_cell)

# CS-3134: qmaster must set the script file name of a submitted job itself and
# never keep one a client sent. Checked through real GDI submissions with a
# forged JB_exec_file, built the way qsub builds a job -- so it needs a RUNNING
# qmaster. Same DISABLED + installed treatment as test_qmaster_hgroup_reserved.
add_executable(test_qmaster_job_exec_file
      test_qmaster_job_exec_file.cc
      ../../../source/common/ocs_parse_job.cc
      ../../../source/common/parse_qsub.cc
      ../../../source/common/sig_handlers.cc
      ../../../source/common/sge_options.cc
      ../../../source/common/usage.cc)
target_include_directories(test_qmaster_job_exec_file PRIVATE "./" ${SGE_INCLUDES})
target_link_libraries(test_qmaster_job_exec_file PRIVATE clientscommon procedure gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_job_exec_file COMMAND test_qmaster_job_exec_file)
set_tests_properties(test_qmaster_job_exec_file PROPERTIES DISABLED TRUE LABELS needs_cell)

# CS-3387/CS-3388: qmaster never takes a job number from the client and reads back the scripts it wrote; needs a
# running qmaster
add_executable(test_qmaster_job_number
      test_qmaster_job_number.cc
      ../../../source/common/ocs_parse_job.cc
      ../../../source/common/parse_qsub.cc
      ../../../source/common/sig_handlers.cc
      ../../../source/common/sge_options.cc
      ../../../source/common/usage.cc)
target_include_directories(test_qmaster_job_number PRIVATE "./" ${SGE_INCLUDES})
target_link_libraries(test_qmaster_job_number PRIVATE clientscommon procedure gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_job_number COMMAND test_qmaster_job_number)
set_tests_properties(test_qmaster_job_number PROPERTIES DISABLED TRUE LABELS needs_cell)

# CS-3125: the structure check of GDI request data in the listener thread; needs a running qmaster
add_executable(test_qmaster_request_structure test_qmaster_request_structure.cc)
target_include_directories(test_qmaster_request_structure PRIVATE "./")
target_link_libraries(test_qmaster_request_structure PRIVATE gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_request_structure COMMAND test_qmaster_request_structure)
set_tests_properties(test_qmaster_request_structure PROPERTIES DISABLED TRUE LABELS needs_cell)

add_executable(test_qmaster_rusage
      test_qmaster_rusage.cc
      ../../../source/daemons/qmaster/sge_rusage.cc)
target_include_directories(test_qmaster_rusage PRIVATE "./" "../../../source/daemons/qmaster")
target_link_libraries(test_qmaster_rusage PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_rusage COMMAND test_qmaster_rusage)

# CS-3103: replace_sublist<F>() of the attribute modification helpers, which took over the run-time
# attr_mod_sub_list() of the advance reservation and resource quota set modifiers
add_executable(test_qmaster_utility
      test_qmaster_utility.cc
      ../../../source/daemons/qmaster/sge_utility_qmaster.cc)
target_include_directories(test_qmaster_utility PRIVATE "./" "../../../source/daemons/qmaster")
target_link_libraries(test_qmaster_utility PRIVATE sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_utility COMMAND test_qmaster_utility)

# CS-3368: the phase timing of job submissions, without a qmaster
add_executable(test_qmaster_job_add_timing
      test_qmaster_job_add_timing.cc
      ../../../source/daemons/qmaster/ocs_JobAddTiming.cc)
target_include_directories(test_qmaster_job_add_timing PRIVATE "./" "../../../source/daemons/qmaster")
target_link_libraries(test_qmaster_job_add_timing PRIVATE uti ${SGE_LIBS})
add_test(NAME test_qmaster_job_add_timing COMMAND test_qmaster_job_add_timing)

# The qmaster sources which several tests link, compiled once for all of them
add_library(test_qmaster_objects OBJECT
        ../../../source/daemons/qmaster/ocs_CategoryQmaster.cc
        ../../../source/daemons/qmaster/ocs_FinishedJob.cc
        ../../../source/daemons/qmaster/ocs_SharetreeUsage.cc
        ../../../source/daemons/qmaster/ocs_ReportingFileWriter.cc
        ../../../source/daemons/qmaster/ocs_BaseAccountingFileWriter.cc
        ../../../source/daemons/qmaster/ocs_BaseReportingFileWriter.cc
        ../../../source/daemons/qmaster/ocs_JsonAccountingFileWriter.cc
        ../../../source/daemons/qmaster/ocs_JsonReportingFileWriter.cc
        ../../../source/daemons/qmaster/ocs_MonitoringFileWriter.cc
      ../../../source/daemons/qmaster/sge_calendar_qmaster.cc
      ../../../source/daemons/qmaster/sge_utility_qmaster.cc
      ../../../source/daemons/qmaster/sge_advance_reservation_qmaster.cc
      ../../../source/daemons/qmaster/sge_qmaster_timed_event.cc
      ../../../source/daemons/qmaster/sge_reporting_qmaster.cc
      ../../../source/daemons/qmaster/sge_rusage.cc
      ../../../source/daemons/qmaster/sge_qinstance_qmaster.cc
      ../../../source/daemons/qmaster/sge_qmod_qmaster.cc
      ../../../source/daemons/qmaster/sge_reconnect_qmaster.cc
      ../../../source/daemons/qmaster/sge_job_qmaster.cc
      ../../../source/daemons/qmaster/sge_give_jobs.cc
      ../../../source/daemons/qmaster/sge_subordinate_qmaster.cc
      ../../../source/daemons/qmaster/reschedule.cc
      ../../../source/daemons/qmaster/sge_persistence_qmaster.cc
      ../../../source/daemons/qmaster/job_exit.cc
      ../../../source/daemons/qmaster/sge_task_depend.cc
      ../../../source/daemons/qmaster/sge_host_qmaster.cc
      ../../../source/daemons/qmaster/sge_job_enforce_limit.cc
      ../../../source/daemons/qmaster/qmaster_to_execd.cc
      ../../../source/daemons/qmaster/sge_cqueue_qmaster.cc
      ../../../source/daemons/qmaster/sge_userprj_qmaster.cc
      ../../../source/daemons/qmaster/configuration_qmaster.cc
      ../../../source/daemons/qmaster/sge_userset_qmaster.cc
      ../../../source/daemons/qmaster/sge_resource_quota_qmaster.cc
      ../../../source/daemons/qmaster/sge_sharetree_qmaster.cc
      ../../../source/daemons/qmaster/sge_c_gdi.cc
      ../../../source/daemons/qmaster/sge_c_gdi_procedure.cc
      ../../../source/daemons/qmaster/ocs_JobAddTiming.cc
      ../../../source/daemons/qmaster/ocs_JobScriptPrewrite.cc
      ../../../source/daemons/qmaster/ocs_ProcedureTiming.cc
      ../../../source/daemons/qmaster/sge_pe_qmaster.cc
      ../../../source/daemons/qmaster/sge_role_qmaster.cc
      ../../../source/daemons/qmaster/sge_ckpt_qmaster.cc
      ../../../source/daemons/qmaster/sge_hgroup_qmaster.cc
      ../../../source/daemons/qmaster/sge_thread_scheduler.cc
      ../../../source/daemons/qmaster/sge_qmaster_threads.cc
      ../../../source/daemons/qmaster/sge_sched_process_events.cc
      ../../../source/daemons/qmaster/sge_sched_prepare_data.cc
      ../../../source/daemons/qmaster/sge_sched_thread.cc
      ../../../source/daemons/qmaster/sge_sched_thread_rsmap.cc
      ../../../source/daemons/qmaster/sge_sched_order.cc
      ../../../source/daemons/qmaster/sge_thread_main.cc
      ../../../source/daemons/qmaster/sched_conf_qmaster.cc
      ../../../source/daemons/qmaster/sge_centry_qmaster.cc
      ../../../source/daemons/qmaster/sge_follow.cc
      ../../../source/daemons/qmaster/sge_job_verify.cc
      ../../../source/daemons/qmaster/setup_qmaster.cc
      ../../../source/daemons/qmaster/sge_thread_signaler.cc
      ../../../source/daemons/qmaster/sge_thread_utility.cc
      ../../../source/common/execution_states.cc
      ../../../source/common/sge_options.cc
      ../../../source/common/sig_handlers.cc
      ../../../source/common/usage.cc)
target_include_directories(test_qmaster_objects PRIVATE "./")
target_link_libraries(
        test_qmaster_objects
        PRIVATE daemonscommon ${SPOOLING_LIBS} procedure spoolc_static spool sched mir evc evm sgeobj gdi tom comm commlists uti
        ${SGE_LIBS} ${GPERFTOOLS_PROFILER})

add_executable(test_qmaster_calendar
      test_qmaster_calendar.cc
      $<TARGET_OBJECTS:test_qmaster_objects>)
target_include_directories(test_qmaster_calendar PRIVATE "./")
target_link_libraries(
        test_qmaster_calendar
        # This test compiles sge_c_gdi_procedure.cc, so it references QConfTraits
        # and pulls the qconf read path out of the procedure library, which
        # renders through the flatfile writer (CS-2799). With static libraries a
        # library has to follow whatever references it, and ${SPOOLING_LIBS}
        # sits ahead of "procedure" here - so the spooling libraries are named a
        # second time behind it. sge_qmaster needs no such repetition because
        # its ${SPOOLING_LIBS} is in the PRIVATE section, after everything else.
        PRIVATE daemonscommon ${SPOOLING_LIBS} procedure spoolc_static spool sched mir evc evm sgeobj gdi tom comm commlists uti
        ${SGE_LIBS} ${GPERFTOOLS_PROFILER})
add_test(NAME test_qmaster_calendar COMMAND test_qmaster_calendar)

# CS-3473: long same= and id= values of a resource map request reach matching and the selection whole
add_executable(test_qmaster_rsmap_request_params
      test_qmaster_rsmap_request_params.cc
      ../../../source/daemons/qmaster/sge_sched_thread_rsmap.cc)
target_include_directories(test_qmaster_rsmap_request_params PRIVATE "./" "../../../source/daemons/qmaster")
target_link_libraries(test_qmaster_rsmap_request_params PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_qmaster_rsmap_request_params COMMAND test_qmaster_rsmap_request_params)

# CS-3474: the queue records of the JSON reporting file carry the full queue state
add_executable(test_qmaster_json_reporting
      test_qmaster_json_reporting.cc
      $<TARGET_OBJECTS:test_qmaster_objects>)
target_include_directories(test_qmaster_json_reporting PRIVATE "./" "../../../source/daemons/qmaster")
# the same libraries in the same order as test_qmaster_calendar, see there
target_link_libraries(
        test_qmaster_json_reporting
        PRIVATE daemonscommon ${SPOOLING_LIBS} procedure spoolc_static spool sched mir evc evm sgeobj gdi tom comm commlists uti
        ${SGE_LIBS} ${GPERFTOOLS_PROFILER})
add_test(NAME test_qmaster_json_reporting COMMAND test_qmaster_json_reporting)

# CS-3765: which queue instances and tasks suspend on subordinate and calendars suspend
add_executable(test_qmaster_subordinate
      test_qmaster_subordinate.cc
      $<TARGET_OBJECTS:test_qmaster_objects>)
target_include_directories(test_qmaster_subordinate PRIVATE "./" "../../../source/daemons/qmaster")
# the same libraries in the same order as test_qmaster_calendar, see there
target_link_libraries(
        test_qmaster_subordinate
        PRIVATE daemonscommon ${SPOOLING_LIBS} procedure spoolc_static spool sched mir evc evm sgeobj gdi tom comm commlists uti
        ${SGE_LIBS} ${GPERFTOOLS_PROFILER})
add_test(NAME test_qmaster_subordinate COMMAND test_qmaster_subordinate)

# CS-3789: an advance reservation whose requested complex does not exist any more
add_executable(test_qmaster_ar_missing_complex
      test_qmaster_ar_missing_complex.cc
      $<TARGET_OBJECTS:test_qmaster_objects>)
target_include_directories(test_qmaster_ar_missing_complex PRIVATE "./" "../../../source/daemons/qmaster")
# the same libraries in the same order as test_qmaster_calendar, see there
target_link_libraries(
        test_qmaster_ar_missing_complex
        PRIVATE daemonscommon ${SPOOLING_LIBS} procedure spoolc_static spool sched mir evc evm sgeobj gdi tom comm commlists uti
        ${SGE_LIBS} ${GPERFTOOLS_PROFILER})
add_test(NAME test_qmaster_ar_missing_complex COMMAND test_qmaster_ar_missing_complex)

# test client of the testsuite check bugs/jira_cs/3135, needs a running cluster, no ctest
add_executable(test_qmaster_foreign_requests test_qmaster_foreign_requests.cc)
target_include_directories(test_qmaster_foreign_requests PRIVATE "./")
target_link_libraries(test_qmaster_foreign_requests PRIVATE evc gdi sgeobj tom comm commlists uti
        ${SGE_LIBS})

if (INSTALL_SGE_TEST)
   install(TARGETS test_qmaster_hgroup_reserved DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_hgroup_cache DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_procedure_mod DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_job_exec_file DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_job_number DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_request_structure DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_timed_event DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_foreign_requests DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_rusage DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_utility DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_calendar DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_job_add_timing DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_rsmap_request_params DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_json_reporting DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_subordinate DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_qmaster_ar_missing_complex DESTINATION testbin/${SGE_ARCH})
endif ()

