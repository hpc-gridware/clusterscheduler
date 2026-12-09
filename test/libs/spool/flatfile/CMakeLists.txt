#___INFO__MARK_BEGIN_NEW__
###########################################################################
#  
#  Copyright 2024,2026 HPC-Gridware GmbH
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

# test/libs/spool/flatfile
# The tests link the classic spooling library statically: libspoolc.so already contains the spool library,
# linking both would define its globals twice (AddressSanitizer odr-violation).

add_executable(test_spool_flatfile test_spool_flatfile.cc)
target_include_directories(test_spool_flatfile PRIVATE "./")
target_link_libraries(test_spool_flatfile PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile COMMAND test_spool_flatfile)

add_executable(test_spool_flatfile2 test_spool_flatfile2.cc)
target_include_directories(test_spool_flatfile2 PRIVATE "./")
target_link_libraries(test_spool_flatfile2 PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile2 COMMAND test_spool_flatfile2)

add_executable(test_spool_flatfile_usage test_spool_flatfile_usage.cc)
target_include_directories(test_spool_flatfile_usage PRIVATE "./")
target_link_libraries(test_spool_flatfile_usage PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile_usage COMMAND test_spool_flatfile_usage)

add_executable(test_spool_flatfile_rsmap test_spool_flatfile_rsmap.cc)
target_include_directories(test_spool_flatfile_rsmap PRIVATE "./")
target_link_libraries(test_spool_flatfile_rsmap PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile_rsmap COMMAND test_spool_flatfile_rsmap)

add_executable(test_spool_flatfile_read_error test_spool_flatfile_read_error.cc)
target_include_directories(test_spool_flatfile_read_error PRIVATE "./")
target_link_libraries(test_spool_flatfile_read_error PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile_read_error COMMAND test_spool_flatfile_read_error)

add_executable(test_spool_json_numbers test_spool_json_numbers.cc)
target_include_directories(test_spool_json_numbers PRIVATE "./")
target_link_libraries(test_spool_json_numbers PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_json_numbers COMMAND test_spool_json_numbers)

add_executable(test_spool_flatfile_fields test_spool_flatfile_fields.cc)
target_include_directories(test_spool_flatfile_fields PRIVATE "./")
target_link_libraries(test_spool_flatfile_fields PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile_fields COMMAND test_spool_flatfile_fields)

add_executable(test_spool_flatfile_write_error test_spool_flatfile_write_error.cc)
target_include_directories(test_spool_flatfile_write_error PRIVATE "./")
target_link_libraries(test_spool_flatfile_write_error PRIVATE spoolc_static spool gdi sched sgeobj tom comm commlists uti ${SGE_LIBS})
add_test(NAME test_spool_flatfile_write_error COMMAND test_spool_flatfile_write_error)

if (INSTALL_SGE_TEST)
   install(TARGETS test_spool_flatfile DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_flatfile2 DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_flatfile_usage DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_flatfile_rsmap DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_flatfile_read_error DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_json_numbers DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_flatfile_fields DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_spool_flatfile_write_error DESTINATION testbin/${SGE_ARCH})
endif ()
