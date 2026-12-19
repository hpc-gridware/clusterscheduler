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

# test/libs/comm

add_executable(test_comm_xml_parse test_comm_xml_parse.cc)
target_include_directories(test_comm_xml_parse PRIVATE "./")
target_link_libraries(test_comm_xml_parse PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_xml_parse COMMAND test_comm_xml_parse)

add_executable(test_comm_crm_rdata test_comm_crm_rdata.cc)
target_include_directories(test_comm_crm_rdata PRIVATE "./")
target_link_libraries(test_comm_crm_rdata PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_crm_rdata COMMAND test_comm_crm_rdata)
set_tests_properties(test_comm_crm_rdata PROPERTIES TIMEOUT 60)

add_executable(test_comm_host_list test_comm_host_list.cc)
target_include_directories(test_comm_host_list PRIVATE "./")
target_link_libraries(test_comm_host_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_host_list COMMAND test_comm_host_list)

add_executable(test_comm_compare_hosts test_comm_compare_hosts.cc)
target_include_directories(test_comm_compare_hosts PRIVATE "./")
target_link_libraries(test_comm_compare_hosts PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_compare_hosts COMMAND test_comm_compare_hosts)

add_executable(test_comm_open_connection test_comm_open_connection.cc)
target_include_directories(test_comm_open_connection PRIVATE "./")
target_link_libraries(test_comm_open_connection PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_open_connection COMMAND test_comm_open_connection)

add_executable(test_comm_endpoint_list test_comm_endpoint_list.cc)
target_include_directories(test_comm_endpoint_list PRIVATE "./")
target_link_libraries(test_comm_endpoint_list PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_endpoint_list COMMAND test_comm_endpoint_list)

# CS-3425: closing a connection while another thread receives on the same handle must not deadlock
add_executable(test_comm_close_receive test_comm_close_receive.cc)
target_include_directories(test_comm_close_receive PRIVATE "./")
target_link_libraries(test_comm_close_receive PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_close_receive COMMAND test_comm_close_receive)
set_tests_properties(test_comm_close_receive PROPERTIES TIMEOUT 300)

# CS-3158: the last message of a client survives its shutdown with ignored timeouts, the wait for it is bounded
add_executable(test_comm_shutdown_ccrm test_comm_shutdown_ccrm.cc)
target_include_directories(test_comm_shutdown_ccrm PRIVATE "./")
target_link_libraries(test_comm_shutdown_ccrm PRIVATE comm commlists uti ${SGE_LIBS})
add_test(NAME test_comm_shutdown_ccrm COMMAND test_comm_shutdown_ccrm)
set_tests_properties(test_comm_shutdown_ccrm PROPERTIES TIMEOUT 120)

if (INSTALL_SGE_TEST)
   install(TARGETS test_comm_xml_parse test_comm_crm_rdata test_comm_host_list test_comm_compare_hosts
           test_comm_open_connection test_comm_endpoint_list test_comm_close_receive test_comm_shutdown_ccrm
           DESTINATION testbin/${SGE_ARCH})
endif ()
