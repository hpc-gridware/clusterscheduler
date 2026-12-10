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

# test/libs/sgeobj

add_executable(test_sgeobj_eval_expression test_sgeobj_eval_expression.cc)
target_include_directories(test_sgeobj_eval_expression PRIVATE "./")
target_link_libraries(test_sgeobj_eval_expression PRIVATE sgeobj gdi cull commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_eval_expression COMMAND test_sgeobj_eval_expression)

add_executable(test_sgeobj_performance test_sgeobj_performance.cc)
target_include_directories(test_sgeobj_performance PRIVATE "./")
target_link_libraries(test_sgeobj_performance PRIVATE sgeobj gdi cull commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_performance COMMAND test_sgeobj_performance)

add_executable(test_sgeobj_auto_add_hosts test_sgeobj_auto_add_hosts.cc)
target_include_directories(test_sgeobj_auto_add_hosts PRIVATE "./")
target_link_libraries(test_sgeobj_auto_add_hosts PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_auto_add_hosts_plain COMMAND test_sgeobj_auto_add_hosts plain)
add_test(NAME test_sgeobj_auto_add_hosts_ignore_fqdn COMMAND test_sgeobj_auto_add_hosts ignore_fqdn)
add_test(NAME test_sgeobj_auto_add_hosts_default_domain
         COMMAND test_sgeobj_auto_add_hosts default_domain)

add_executable(test_sgeobj_attr test_sgeobj_attr.cc)
target_include_directories(test_sgeobj_attr PRIVATE "./")
target_link_libraries(test_sgeobj_attr PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_attr COMMAND test_sgeobj_attr)

add_executable(test_sgeobj_fgl test_sgeobj_fgl.cc)
target_include_directories(test_sgeobj_fgl PRIVATE "./")
target_link_libraries(test_sgeobj_fgl PRIVATE sgeobj cull commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_fgl COMMAND test_sgeobj_fgl)

add_executable(test_sgeobj_object test_sgeobj_object.cc)
target_include_directories(test_sgeobj_object PRIVATE "./")
target_link_libraries(test_sgeobj_object PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_object COMMAND test_sgeobj_object)

add_executable(test_sgeobj_range test_sgeobj_range.cc)
target_include_directories(test_sgeobj_range PRIVATE "./")
target_link_libraries(test_sgeobj_range PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_range COMMAND test_sgeobj_range)

# CS-3134: only the script file name qmaster gives a job is accepted
add_executable(test_sgeobj_job test_sgeobj_job.cc)
target_include_directories(test_sgeobj_job PRIVATE "./")
target_link_libraries(test_sgeobj_job PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_job COMMAND test_sgeobj_job)

add_executable(test_sgeobj_resource_quota test_sgeobj_resource_quota.cc)
target_include_directories(test_sgeobj_resource_quota PRIVATE "./")
target_link_libraries(test_sgeobj_resource_quota PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_resource_quota COMMAND test_sgeobj_resource_quota)

add_executable(test_sgeobj_conf test_sgeobj_conf.cc)
target_include_directories(test_sgeobj_conf PRIVATE "./")
target_link_libraries(test_sgeobj_conf PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_conf COMMAND test_sgeobj_conf)

add_executable(test_sgeobj_usage test_sgeobj_usage.cc)
target_include_directories(test_sgeobj_usage PRIVATE "./")
target_link_libraries(test_sgeobj_usage PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_usage COMMAND test_sgeobj_usage)

add_executable(test_sgeobj_schedd_conf test_sgeobj_schedd_conf.cc)
target_include_directories(test_sgeobj_schedd_conf PRIVATE "./")
target_link_libraries(test_sgeobj_schedd_conf PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_schedd_conf COMMAND test_sgeobj_schedd_conf)

add_executable(test_sgeobj_utility test_sgeobj_utility.cc)
target_include_directories(test_sgeobj_utility PRIVATE "./")
target_link_libraries(test_sgeobj_utility PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_utility COMMAND test_sgeobj_utility)

add_executable(test_sgeobj_request_parse test_sgeobj_request_parse.cc)
target_include_directories(test_sgeobj_request_parse PRIVATE "./")
target_link_libraries(test_sgeobj_request_parse PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_request_parse COMMAND test_sgeobj_request_parse)

add_executable(test_sgeobj_rsmap test_sgeobj_rsmap.cc)
target_include_directories(test_sgeobj_rsmap PRIVATE "./")
target_link_libraries(test_sgeobj_rsmap PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_rsmap COMMAND test_sgeobj_rsmap)

add_executable(test_sgeobj_ulong test_sgeobj_ulong.cc)
target_include_directories(test_sgeobj_ulong PRIVATE "./")
target_link_libraries(test_sgeobj_ulong PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_ulong COMMAND test_sgeobj_ulong)

add_executable(test_sgeobj_var test_sgeobj_var.cc)
target_include_directories(test_sgeobj_var PRIVATE "./")
target_link_libraries(test_sgeobj_var PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_var COMMAND test_sgeobj_var)

add_executable(test_sgeobj_xml_escape test_sgeobj_xml_escape.cc)
target_include_directories(test_sgeobj_xml_escape PRIVATE "./")
target_link_libraries(test_sgeobj_xml_escape PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_xml_escape COMMAND test_sgeobj_xml_escape)

add_executable(test_sgeobj_jsv test_sgeobj_jsv.cc)
target_include_directories(test_sgeobj_jsv PRIVATE "./")
target_link_libraries(test_sgeobj_jsv PRIVATE sgeobj cull comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_jsv COMMAND test_sgeobj_jsv)

if (INSTALL_SGE_TEST)
   install(TARGETS test_sgeobj_eval_expression DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_performance DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_auto_add_hosts DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_attr DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_fgl DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_object DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_range DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_job DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_resource_quota DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_conf DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_usage DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_schedd_conf DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_utility DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_rsmap DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_request_parse DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_ulong DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_var DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_xml_escape DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_jsv DESTINATION testbin/${SGE_ARCH})
endif ()
