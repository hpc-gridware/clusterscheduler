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

# test/common

add_executable(test_common_execution_states test_common_execution_states.cc)
target_include_directories(test_common_execution_states PRIVATE "./")
target_link_libraries(test_common_execution_states PRIVATE common uti commlists ${SGE_LIBS})
add_test(NAME test_common_execution_states COMMAND test_common_execution_states)

if (INSTALL_SGE_TEST)
   install(TARGETS test_common_execution_states DESTINATION testbin/${SGE_ARCH})
endif ()

# the channel header of the X11 messages of the interactive job support (CS-3406); header-only, no sources linked
add_executable(test_common_ijs_x11_channel test_common_ijs_x11_channel.cc)
target_include_directories(test_common_ijs_x11_channel PRIVATE "./" ${SGE_INCLUDES})
target_link_libraries(test_common_ijs_x11_channel PRIVATE ${SGE_LIBS})
add_test(NAME test_common_ijs_x11_channel COMMAND test_common_ijs_x11_channel)

if (INSTALL_SGE_TEST)
   install(TARGETS test_common_ijs_x11_channel DESTINATION testbin/${SGE_ARCH})
endif ()
