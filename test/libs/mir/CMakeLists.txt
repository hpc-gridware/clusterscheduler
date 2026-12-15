#___INFO__MARK_BEGIN_NEW__
###########################################################################
#  
#  Copyright 2024 HPC-Gridware GmbH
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

# test/libs/mir

add_executable(test_mir_basic test_mir_basic.cc  ../../../source/common/sig_handlers.cc)
target_include_directories(test_mir_basic PRIVATE "./")
target_link_libraries(test_mir_basic PRIVATE mir evc gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_mir_basic COMMAND test_mir_basic)

# test_mir_basic is an event-mirror (qevent-style) client: it enrolls with a
# running qmaster, subscribes to all events and loops forever in
# sge_mirror_process_events() until it receives a shutdown signal. It needs a
# live cluster and, unlike the DRMAA tests, has no termination condition - it
# would hang a non-interactive ctest even when opted in - so it is always
# disabled (it is kept registered only for discoverability).
set_tests_properties(test_mir_basic PROPERTIES DISABLED TRUE)

# test_mir_cleanup_lock cancels a mirror thread while a reader holds the store's own lock (CS-3246); it needs
# no cluster
add_executable(test_mir_cleanup_lock test_mir_cleanup_lock.cc ../../../source/common/sig_handlers.cc)
target_include_directories(test_mir_cleanup_lock PRIVATE "./")
target_link_libraries(test_mir_cleanup_lock PRIVATE mir evc gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_mir_cleanup_lock COMMAND test_mir_cleanup_lock)

# CS-913: the priority data events sgeE_JOB_URGENCY_MOD and sgeE_JOB_TICKETS_MOD applied by the job mirror;
# it needs no cluster
add_executable(test_mir_priority_events test_mir_priority_events.cc ../../../source/common/sig_handlers.cc)
target_include_directories(test_mir_priority_events PRIVATE "./")
target_link_libraries(test_mir_priority_events PRIVATE mir evc gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_mir_priority_events COMMAND test_mir_priority_events)

# CS-3380: a subscription that cannot be made is reported, a mirror data store whose subscription fails does not
# get ready; it needs no cluster
add_executable(test_mir_subscribe_error test_mir_subscribe_error.cc ../../../source/common/sig_handlers.cc)
target_include_directories(test_mir_subscribe_error PRIVATE "./")
target_link_libraries(test_mir_subscribe_error PRIVATE mir evc gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_mir_subscribe_error COMMAND test_mir_subscribe_error)

# CS-3550: a failed initial batch of a mirror leads to a new registration, the wait for the initial lists is
# bounded; it needs no cluster
add_executable(test_mir_initial_events test_mir_initial_events.cc ../../../source/common/sig_handlers.cc)
target_include_directories(test_mir_initial_events PRIVATE "./")
target_link_libraries(test_mir_initial_events PRIVATE mir evc gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_mir_initial_events COMMAND test_mir_initial_events)

if (INSTALL_SGE_TEST)
   install(TARGETS test_mir_basic DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_mir_cleanup_lock DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_mir_priority_events DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_mir_subscribe_error DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_mir_initial_events DESTINATION testbin/${SGE_ARCH})
endif ()
