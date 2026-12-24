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
target_link_libraries(test_sgeobj_eval_expression PRIVATE sgeobj gdi tom commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_eval_expression COMMAND test_sgeobj_eval_expression)

add_executable(test_sgeobj_performance test_sgeobj_performance.cc)
target_include_directories(test_sgeobj_performance PRIVATE "./")
target_link_libraries(test_sgeobj_performance PRIVATE sgeobj gdi tom commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_performance COMMAND test_sgeobj_performance)

add_executable(test_sgeobj_auto_add_hosts test_sgeobj_auto_add_hosts.cc)
target_include_directories(test_sgeobj_auto_add_hosts PRIVATE "./")
target_link_libraries(test_sgeobj_auto_add_hosts PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_auto_add_hosts_plain COMMAND test_sgeobj_auto_add_hosts plain)
add_test(NAME test_sgeobj_auto_add_hosts_ignore_fqdn COMMAND test_sgeobj_auto_add_hosts ignore_fqdn)
add_test(NAME test_sgeobj_auto_add_hosts_default_domain
         COMMAND test_sgeobj_auto_add_hosts default_domain)

add_executable(test_sgeobj_attr test_sgeobj_attr.cc)
target_include_directories(test_sgeobj_attr PRIVATE "./")
target_link_libraries(test_sgeobj_attr PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_attr COMMAND test_sgeobj_attr)

add_executable(test_sgeobj_object test_sgeobj_object.cc)
target_include_directories(test_sgeobj_object PRIVATE "./")
target_link_libraries(test_sgeobj_object PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_object COMMAND test_sgeobj_object)

add_executable(test_sgeobj_range test_sgeobj_range.cc)
target_include_directories(test_sgeobj_range PRIVATE "./")
target_link_libraries(test_sgeobj_range PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_range COMMAND test_sgeobj_range)

add_executable(test_sgeobj_resource_quota test_sgeobj_resource_quota.cc)
target_include_directories(test_sgeobj_resource_quota PRIVATE "./")
target_link_libraries(test_sgeobj_resource_quota PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_resource_quota COMMAND test_sgeobj_resource_quota)

add_executable(test_sgeobj_conf test_sgeobj_conf.cc)
target_include_directories(test_sgeobj_conf PRIVATE "./")
target_link_libraries(test_sgeobj_conf PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_conf COMMAND test_sgeobj_conf)

add_executable(test_sgeobj_schedd_conf test_sgeobj_schedd_conf.cc)
target_include_directories(test_sgeobj_schedd_conf PRIVATE "./")
target_link_libraries(test_sgeobj_schedd_conf PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_schedd_conf COMMAND test_sgeobj_schedd_conf)

add_executable(test_sgeobj_utility test_sgeobj_utility.cc)
target_include_directories(test_sgeobj_utility PRIVATE "./")
target_link_libraries(test_sgeobj_utility PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_utility COMMAND test_sgeobj_utility)

add_executable(test_sgeobj_qref test_sgeobj_qref.cc)
target_include_directories(test_sgeobj_qref PRIVATE "./")
target_link_libraries(test_sgeobj_qref PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_qref COMMAND test_sgeobj_qref)

add_executable(test_sgeobj_role test_sgeobj_role.cc)
target_include_directories(test_sgeobj_role PRIVATE "./")
target_link_libraries(test_sgeobj_role PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_role COMMAND test_sgeobj_role)

# manop_is_manager()/manop_is_operator() take a gdi::Packet, so libgdi is needed.
# It must be listed before sgeobj: ocs_gdi_Packet.cc references jsv_do_verify() and
# ocs::Version::get_version(), which live in sgeobj.
add_executable(test_sgeobj_manop test_sgeobj_manop.cc)
target_include_directories(test_sgeobj_manop PRIVATE "./")
target_link_libraries(test_sgeobj_manop PRIVATE gdi sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_manop COMMAND test_sgeobj_manop)

# hgroup_is_reserved()/hgroup_is_system_maintained() are plain predicates in
# sgeobj -- no gdi needed, unlike test_sgeobj_manop above.
add_executable(test_sgeobj_hgroup test_sgeobj_hgroup.cc)
target_include_directories(test_sgeobj_hgroup PRIVATE "./")
target_link_libraries(test_sgeobj_hgroup PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_hgroup COMMAND test_sgeobj_hgroup)

# CS-3117: cqueue_purge_host() must not leave an attribute field pointing at a freed list
add_executable(test_sgeobj_cqueue test_sgeobj_cqueue.cc)
target_include_directories(test_sgeobj_cqueue PRIVATE "./")
target_link_libraries(test_sgeobj_cqueue PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_cqueue COMMAND test_sgeobj_cqueue)

# CS-3123: the smallest/biggest unenrolled task id over all five hold lists, a_h included
add_executable(test_sgeobj_job test_sgeobj_job.cc)
target_include_directories(test_sgeobj_job PRIVATE "./")
target_link_libraries(test_sgeobj_job PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_job COMMAND test_sgeobj_job)

# CS-3125: the type check of request data in qmaster's listener thread
add_executable(test_sgeobj_verify_type test_sgeobj_verify_type.cc)
target_include_directories(test_sgeobj_verify_type PRIVATE "./")
target_link_libraries(test_sgeobj_verify_type PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_verify_type COMMAND test_sgeobj_verify_type)

# CS-3103: run-time typed sgeobj helpers on the checked raw API
add_executable(test_sgeobj_obj_misc test_sgeobj_obj_misc.cc)
target_include_directories(test_sgeobj_obj_misc PRIVATE "./")
target_link_libraries(test_sgeobj_obj_misc PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_obj_misc COMMAND test_sgeobj_obj_misc)

add_executable(test_sgeobj_usage test_sgeobj_usage.cc)
target_include_directories(test_sgeobj_usage PRIVATE "./")
target_link_libraries(test_sgeobj_usage PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_usage COMMAND test_sgeobj_usage)

add_executable(test_sgeobj_usage_parse test_sgeobj_usage_parse.cc)
target_include_directories(test_sgeobj_usage_parse PRIVATE "./")
target_link_libraries(test_sgeobj_usage_parse PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_usage_parse COMMAND test_sgeobj_usage_parse)

add_executable(test_sgeobj_request_parse test_sgeobj_request_parse.cc)
target_include_directories(test_sgeobj_request_parse PRIVATE "./")
target_link_libraries(test_sgeobj_request_parse PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_request_parse COMMAND test_sgeobj_request_parse)

add_executable(test_sgeobj_rsmap test_sgeobj_rsmap.cc)
target_include_directories(test_sgeobj_rsmap PRIVATE "./")
target_link_libraries(test_sgeobj_rsmap PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_rsmap COMMAND test_sgeobj_rsmap)

add_executable(test_sgeobj_ulong test_sgeobj_ulong.cc)
target_include_directories(test_sgeobj_ulong PRIVATE "./")
target_link_libraries(test_sgeobj_ulong PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_ulong COMMAND test_sgeobj_ulong)

add_executable(test_sgeobj_var test_sgeobj_var.cc)
target_include_directories(test_sgeobj_var PRIVATE "./")
target_link_libraries(test_sgeobj_var PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_var COMMAND test_sgeobj_var)

add_executable(test_sgeobj_xml_escape test_sgeobj_xml_escape.cc)
target_include_directories(test_sgeobj_xml_escape PRIVATE "./")
target_link_libraries(test_sgeobj_xml_escape PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_xml_escape COMMAND test_sgeobj_xml_escape)

add_executable(test_sgeobj_parse_util test_sgeobj_parse_util.cc)
target_include_directories(test_sgeobj_parse_util PRIVATE "./")
target_link_libraries(test_sgeobj_parse_util PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_parse_util COMMAND test_sgeobj_parse_util)

add_executable(test_sgeobj_AnswerException test_sgeobj_AnswerException.cc)
target_include_directories(test_sgeobj_AnswerException PRIVATE "./")
target_link_libraries(test_sgeobj_AnswerException PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_AnswerException COMMAND test_sgeobj_AnswerException)

add_executable(test_sgeobj_unique_keys test_sgeobj_unique_keys.cc)
target_include_directories(test_sgeobj_unique_keys PRIVATE "./")
target_link_libraries(test_sgeobj_unique_keys PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_unique_keys COMMAND test_sgeobj_unique_keys)

# CS-3138: text that a JSV script sends is never used as a printf format
add_executable(test_sgeobj_jsv test_sgeobj_jsv.cc)
target_include_directories(test_sgeobj_jsv PRIVATE "./")
target_link_libraries(test_sgeobj_jsv PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_jsv COMMAND test_sgeobj_jsv)

add_executable(test_sgeobj_path_alias test_sgeobj_path_alias.cc)
target_include_directories(test_sgeobj_path_alias PRIVATE "./")
target_link_libraries(test_sgeobj_path_alias PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_path_alias COMMAND test_sgeobj_path_alias)

# CS-913: the visible value of the priority, urgency and ticket values
add_executable(test_sgeobj_priority_key test_sgeobj_priority_key.cc)
target_include_directories(test_sgeobj_priority_key PRIVATE "./")
target_link_libraries(test_sgeobj_priority_key PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_priority_key COMMAND test_sgeobj_priority_key)

# CS-913: the job urgency and task tickets sub-objects and their accessors
add_executable(test_sgeobj_priority_data test_sgeobj_priority_data.cc)
target_include_directories(test_sgeobj_priority_data PRIVATE "./")
target_link_libraries(test_sgeobj_priority_data PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_priority_data COMMAND test_sgeobj_priority_data)

add_executable(test_sgeobj_sharetree_index test_sgeobj_sharetree_index.cc)
target_include_directories(test_sgeobj_sharetree_index PRIVATE "./")
target_link_libraries(test_sgeobj_sharetree_index PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_sharetree_index COMMAND test_sgeobj_sharetree_index)

# CS-3504: the temporary user nodes for the default nodes of the share tree (sge_share_mon, sharelog)
add_executable(test_sgeobj_sharetree_auto_users test_sgeobj_sharetree_auto_users.cc)
target_include_directories(test_sgeobj_sharetree_auto_users PRIVATE "./")
target_link_libraries(test_sgeobj_sharetree_auto_users PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_sharetree_auto_users COMMAND test_sgeobj_sharetree_auto_users)

add_executable(test_sgeobj_sharetree_path test_sgeobj_sharetree_path.cc)
target_include_directories(test_sgeobj_sharetree_path PRIVATE "./")
target_link_libraries(test_sgeobj_sharetree_path PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_sharetree_path COMMAND test_sgeobj_sharetree_path)

add_executable(test_sgeobj_dependency_order test_sgeobj_dependency_order.cc)
target_include_directories(test_sgeobj_dependency_order PRIVATE "./")
target_link_libraries(test_sgeobj_dependency_order PRIVATE sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_sgeobj_dependency_order COMMAND test_sgeobj_dependency_order)

if (INSTALL_SGE_TEST)
   install(TARGETS test_sgeobj_eval_expression DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_performance DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_auto_add_hosts DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_attr DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_object DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_range DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_resource_quota DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_conf DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_schedd_conf DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_utility DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_qref DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_role DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_manop DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_hgroup DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_cqueue DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_job DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_verify_type DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_obj_misc DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_usage DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_usage_parse DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_rsmap DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_request_parse DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_ulong DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_var DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_xml_escape DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_parse_util DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_AnswerException DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_unique_keys DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_jsv DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_path_alias DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_priority_key DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_priority_data DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_sharetree_index DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_sharetree_auto_users DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_sharetree_path DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_sgeobj_dependency_order DESTINATION testbin/${SGE_ARCH})
endif ()
