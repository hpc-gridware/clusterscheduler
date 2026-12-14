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

# test/utilbin: the output of utilbin binaries, compared with the expected text (CS-3543). Each test is a POSIX sh
# script that gets the path of the binary it runs.

add_test(NAME test_utilbin_infotext COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/test_utilbin_infotext.sh"
         $<TARGET_FILE:infotext>)
add_test(NAME test_utilbin_echo_raw COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/test_utilbin_echo_raw.sh"
         $<TARGET_FILE:echo_raw>)
