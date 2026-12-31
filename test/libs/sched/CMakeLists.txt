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

# test/libs/sched

add_executable(test_sched_eval_performance test_sched_eval_performance.cc)
target_include_directories(test_sched_eval_performance PRIVATE "./")
target_link_libraries(test_sched_eval_performance PRIVATE sched gdi sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_eval_performance COMMAND test_sched_eval_performance)

# test_sched_eval_performance is correct but long-running, so it is kept out of
# the default ctest run. Opt in by reconfiguring with -DENABLE_LONG_TESTS=ON
# (same switch as the uti lock/deadlock and tom perf tests).
if (NOT ENABLE_LONG_TESTS)
   set_tests_properties(test_sched_eval_performance PROPERTIES DISABLED TRUE)
endif ()

add_executable(test_sched_resource_utilization test_sched_resource_utilization.cc)
target_include_directories(test_sched_resource_utilization PRIVATE "./")
target_link_libraries(test_sched_resource_utilization PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_resource_utilization COMMAND test_sched_resource_utilization)

add_executable(test_sched_request_amount test_sched_request_amount.cc)
target_include_directories(test_sched_request_amount PRIVATE "./")
target_link_libraries(test_sched_request_amount PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_request_amount COMMAND test_sched_request_amount)

add_executable(test_sched_load_formula test_sched_load_formula.cc)
target_include_directories(test_sched_load_formula PRIVATE "./")
target_link_libraries(test_sched_load_formula PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_load_formula COMMAND test_sched_load_formula)

add_executable(test_sched_default_request test_sched_default_request.cc)
target_include_directories(test_sched_default_request PRIVATE "./")
target_link_libraries(test_sched_default_request PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_default_request COMMAND test_sched_default_request)

add_executable(test_sched_complex_schedd test_sched_complex_schedd.cc)
target_include_directories(test_sched_complex_schedd PRIVATE "./")
target_link_libraries(test_sched_complex_schedd PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_complex_schedd COMMAND test_sched_complex_schedd)

# CS-3463: the texts of the scheduler messages and their MAXMSGLEN bound
add_executable(test_sched_messages test_sched_messages.cc)
target_include_directories(test_sched_messages PRIVATE "./")
target_link_libraries(test_sched_messages PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_messages COMMAND test_sched_messages)

# CS-3785: a missing access list of an advance reservation; needs no cluster
add_executable(test_sched_ar_access test_sched_ar_access.cc)
target_include_directories(test_sched_ar_access PRIVATE "./")
target_link_libraries(test_sched_ar_access PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_ar_access COMMAND test_sched_ar_access)

# CS-3790: the resources of an advance reservation are taken out of the hosts on every way out; needs no cluster
add_executable(test_sched_ar_swap test_sched_ar_swap.cc)
target_include_directories(test_sched_ar_swap PRIVATE "./")
target_link_libraries(test_sched_ar_swap PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_ar_swap COMMAND test_sched_ar_swap)

# CS-913: the format of the ticket orders (sub-objects instead of a reduced job); needs no cluster
add_executable(test_sched_ticket_orders test_sched_ticket_orders.cc)
target_include_directories(test_sched_ticket_orders PRIVATE "./")
target_link_libraries(test_sched_ticket_orders PRIVATE sched sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sched_ticket_orders COMMAND test_sched_ticket_orders)

if (INSTALL_SGE_TEST)
   install(TARGETS test_sched_eval_performance DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_resource_utilization DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_load_formula DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_request_amount DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_default_request DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_complex_schedd DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_ticket_orders DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_messages DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_ar_access DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sched_ar_swap DESTINATION testbin/${SGE_ARCH})
endif ()
