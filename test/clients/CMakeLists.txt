#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2026 HPC-Gridware GmbH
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

# test/clients

# the number fields of a classic accounting record as qacct reads them (CS-3464); header-only, uti for parse_number()
add_executable(test_clients_qacct_fields test_clients_qacct_fields.cc)
target_include_directories(test_clients_qacct_fields PRIVATE "./" ${SGE_INCLUDES}
                           "${CMAKE_SOURCE_DIR}/source/clients/qacct")
target_link_libraries(test_clients_qacct_fields PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_clients_qacct_fields COMMAND test_clients_qacct_fields)

if (INSTALL_SGE_TEST)
   install(TARGETS test_clients_qacct_fields DESTINATION testbin/${SGE_ARCH})
endif ()
