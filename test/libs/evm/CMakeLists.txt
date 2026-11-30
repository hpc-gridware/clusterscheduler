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

# test/libs/evm

# CS-913: the event payload copies of the event master (fields a modify event leaves out); needs no cluster
add_executable(test_evm_event_payload test_evm_event_payload.cc)
target_include_directories(test_evm_event_payload PRIVATE "./")
target_link_libraries(test_evm_event_payload PRIVATE sgeobj gdi tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_evm_event_payload COMMAND test_evm_event_payload)

if (INSTALL_SGE_TEST)
   install(TARGETS test_evm_event_payload DESTINATION testbin/${SGE_ARCH})
endif ()
