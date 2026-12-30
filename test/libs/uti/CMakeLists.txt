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

# test/libs/uti

# CS-3531: the C allocation functions of uti/ocs_Alloc.h
add_executable(test_uti_alloc test_uti_alloc.cc)
target_include_directories(test_uti_alloc PRIVATE "./")
target_link_libraries(test_uti_alloc PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_alloc COMMAND test_uti_alloc)

# CS-3525: the flag functions of uti/ocs_Bits.h
add_executable(test_uti_bits test_uti_bits.cc)
target_include_directories(test_uti_bits PRIVATE "./")
target_link_libraries(test_uti_bits PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_bits COMMAND test_uti_bits)

# CS-3497: a mandatory entry of the bootstrap file that occurs more than once
add_executable(test_uti_bootstrap_entries test_uti_bootstrap_entries.cc)
target_include_directories(test_uti_bootstrap_entries PRIVATE "./")
target_link_libraries(test_uti_bootstrap_entries PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_bootstrap_entries COMMAND test_uti_bootstrap_entries)

# No add_test() for test_uti_bootstrap: it reads the bootstrap file of the installation
# SGE_ROOT and SGE_CELL point at, so it needs a caller that prepares one. The testsuite
# check drives it with a directory it built itself.
add_executable(test_uti_bootstrap test_uti_bootstrap.cc)
target_include_directories(test_uti_bootstrap PRIVATE "./")
target_link_libraries(test_uti_bootstrap PRIVATE uti commlists ${SGE_LIBS})

add_executable(test_uti_deadlock test_uti_lock_main.cc test_uti_deadlock.cc)
target_include_directories(test_uti_deadlock PRIVATE "./")
target_link_libraries(test_uti_deadlock PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_deadlock COMMAND test_uti_deadlock)

add_executable(test_uti_lock_simple test_uti_lock_main.cc test_uti_lock_simple.cc)
target_include_directories(test_uti_lock_simple PRIVATE "./")
target_link_libraries(test_uti_lock_simple PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_lock_simple COMMAND test_uti_lock_simple)

add_executable(test_uti_lock_multiple test_uti_lock_main.cc test_uti_lock_multiple.cc)
target_include_directories(test_uti_lock_multiple PRIVATE "./")
target_link_libraries(test_uti_lock_multiple PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_lock_multiple COMMAND test_uti_lock_multiple)

add_executable(test_uti_lock_fifo test_uti_lock_main.cc test_uti_lock_fifo.cc)
target_include_directories(test_uti_lock_fifo PRIVATE "./")
target_link_libraries(test_uti_lock_fifo PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_lock_fifo COMMAND test_uti_lock_fifo)

add_executable(test_uti_lock_fifo_batch test_uti_lock_fifo_batch.cc)
target_include_directories(test_uti_lock_fifo_batch PRIVATE "./")
target_link_libraries(test_uti_lock_fifo_batch PRIVATE uti ${SGE_LIBS})
add_test(NAME test_uti_lock_fifo_batch COMMAND test_uti_lock_fifo_batch)
# a regression of the lock tends to hang a scenario rather than fail it
set_tests_properties(test_uti_lock_fifo_batch PROPERTIES TIMEOUT 120)

add_executable(test_uti_lock_held test_uti_lock_held.cc)
target_include_directories(test_uti_lock_held PRIVATE "./")
target_link_libraries(test_uti_lock_held PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_lock_held COMMAND test_uti_lock_held)

add_executable(test_uti_scoped_lock test_uti_scoped_lock.cc)
target_include_directories(test_uti_scoped_lock PRIVATE "./")
target_link_libraries(test_uti_scoped_lock PRIVATE uti ${SGE_LIBS})
add_test(NAME test_uti_scoped_lock COMMAND test_uti_scoped_lock)

add_executable(test_uti_cpus test_uti_cpus.cc)
target_include_directories(test_uti_cpus PRIVATE "./")
target_link_libraries(test_uti_cpus PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_cpus COMMAND test_uti_cpus)

add_executable(test_uti_format_text test_uti_format_text.cc)
target_include_directories(test_uti_format_text PRIVATE "./")
target_link_libraries(test_uti_format_text PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_format_text COMMAND test_uti_format_text)

# CS-3623: the startup progress of sge_qmaster
add_executable(test_uti_startup_progress test_uti_startup_progress.cc)
target_include_directories(test_uti_startup_progress PRIVATE "./")
target_link_libraries(test_uti_startup_progress PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_startup_progress COMMAND test_uti_startup_progress)

add_executable(test_uti_output_buffer test_uti_output_buffer.cc)
target_include_directories(test_uti_output_buffer PRIVATE "./")
target_link_libraries(test_uti_output_buffer PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_output_buffer COMMAND test_uti_output_buffer)

add_executable(test_uti_byte_buffer test_uti_byte_buffer.cc)
target_include_directories(test_uti_byte_buffer PRIVATE "./")
target_link_libraries(test_uti_byte_buffer PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_byte_buffer COMMAND test_uti_byte_buffer)

add_executable(test_uti_exception test_uti_exception.cc)
target_include_directories(test_uti_exception PRIVATE "./")
target_link_libraries(test_uti_exception PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_exception COMMAND test_uti_exception)

add_executable(test_uti_lock_trylock test_uti_lock_main.cc test_uti_lock_trylock.cc)
target_include_directories(test_uti_lock_trylock PRIVATE "./")
target_link_libraries(test_uti_lock_trylock PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_lock_trylock COMMAND test_uti_lock_trylock)

if (WITH_MUNGE)
   add_executable(test_uti_munge test_uti_munge.cc)
   target_include_directories(test_uti_munge PRIVATE "./")
   target_link_libraries(test_uti_munge PRIVATE uti commlists ${SGE_LIBS})
   add_test(NAME test_uti_munge COMMAND test_uti_munge)
endif()

add_executable(test_uti_os_fds test_uti_os_fds.cc)
target_include_directories(test_uti_os_fds PRIVATE "./")
target_link_libraries(test_uti_os_fds PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_os_fds COMMAND test_uti_os_fds)

add_executable(test_uti_os_pids test_uti_os_pids.cc)
target_include_directories(test_uti_os_pids PRIVATE "./")
target_link_libraries(test_uti_os_pids PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_os_pids COMMAND test_uti_os_pids)

add_executable(test_uti_io test_uti_io.cc)
target_include_directories(test_uti_io PRIVATE "./")
target_link_libraries(test_uti_io PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_io COMMAND test_uti_io)

add_executable(test_uti_language test_uti_language.cc)
target_include_directories(test_uti_language PRIVATE "./")
target_link_libraries(test_uti_language PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_language COMMAND test_uti_language)

add_executable(test_uti_peopen test_uti_peopen.cc)
target_include_directories(test_uti_peopen PRIVATE "./")
target_link_libraries(test_uti_peopen PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_peopen COMMAND test_uti_peopen)

add_executable(test_uti_profiling test_uti_profiling.cc)
target_include_directories(test_uti_profiling PRIVATE "./")
target_link_libraries(test_uti_profiling PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_profiling COMMAND test_uti_profiling)


add_executable(test_uti_string test_uti_string.cc)
target_include_directories(test_uti_string PRIVATE "./")
target_compile_options(test_uti_string PRIVATE -Wno-array-bounds)
target_link_libraries(test_uti_string PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_string COMMAND test_uti_string)

add_executable(test_uti_tq test_uti_tq.cc)
target_include_directories(test_uti_tq PRIVATE "./")
target_link_libraries(test_uti_tq PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_tq COMMAND test_uti_tq)

add_executable(test_uti_rmon test_uti_rmon.cc)
target_include_directories(test_uti_rmon PRIVATE "./")
target_link_libraries(test_uti_rmon PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_rmon COMMAND test_uti_rmon)

add_executable(test_uti_stdlib test_uti_stdlib.cc)
target_include_directories(test_uti_stdlib PRIVATE "./")
target_link_libraries(test_uti_stdlib PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_stdlib COMMAND test_uti_stdlib)

add_executable(test_uti_strerror test_uti_strerror.cc)
target_include_directories(test_uti_strerror PRIVATE "./")
target_link_libraries(test_uti_strerror PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_strerror COMMAND test_uti_strerror)

# CS-3348, CS-3531: ocs::uti::c_free() accepts only a named pointer. Each source of compile_fail/ is compiled with
# the flags of test_uti_alloc as part of the build, which fails if one compiles or fails with another error than the
# one it names; test_uti_alloc holds the correct uses.
string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type_upper)
foreach (name c_free_of_rvalue c_free_of_non_pointer)
   set(stamp ${CMAKE_CURRENT_BINARY_DIR}/compile_fail_${name}.stamp)
   add_custom_command(OUTPUT ${stamp}
           COMMAND ${CMAKE_COMMAND}
                   -DCOMPILER=${CMAKE_CXX_COMPILER}
                   "-DFLAGS=${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${build_type_upper}}"
                   -DSTANDARD=${CMAKE_CXX_STANDARD}
                   "-DINCLUDES=$<TARGET_PROPERTY:test_uti_alloc,INCLUDE_DIRECTORIES>"
                   "-DDEFINES=$<TARGET_PROPERTY:test_uti_alloc,COMPILE_DEFINITIONS>"
                   -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/compile_fail/${name}.cc
                   -DSTAMP=${stamp}
                   -P ${CMAKE_SOURCE_DIR}/test/libs/tom/expect_compile_failure.cmake
           DEPENDS compile_fail/${name}.cc ${CMAKE_SOURCE_DIR}/test/libs/tom/expect_compile_failure.cmake
                   test_uti_alloc
           COMMENT "Checking that compile_fail/${name}.cc does not compile"
           VERBATIM)
   add_custom_target(test_uti_compile_fail_${name} ALL DEPENDS ${stamp})
endforeach ()

# CS-3282: replace_params() expands without a length limit
add_executable(test_uti_config_file test_uti_config_file.cc)
target_include_directories(test_uti_config_file PRIVATE "./")
target_link_libraries(test_uti_config_file PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_config_file COMMAND test_uti_config_file)

# CS-3278: the TLS certificate carries host names longer than 64 characters
if (WITH_OPENSSL)
   add_executable(test_uti_openssl_hostname test_uti_openssl_hostname.cc)
   target_include_directories(test_uti_openssl_hostname PRIVATE "./")
   target_link_libraries(test_uti_openssl_hostname PRIVATE uti commlists ${SGE_LIBS})
   add_test(NAME test_uti_openssl_hostname COMMAND test_uti_openssl_hostname)

   # CS-3467: the deferred deletion of TLS contexts from several threads at once
   add_executable(test_uti_openssl_contexts test_uti_openssl_contexts.cc)
   target_include_directories(test_uti_openssl_contexts PRIVATE "./")
   target_link_libraries(test_uti_openssl_contexts PRIVATE uti commlists ${SGE_LIBS})
   add_test(NAME test_uti_openssl_contexts COMMAND test_uti_openssl_contexts)
   set_tests_properties(test_uti_openssl_contexts PROPERTIES TIMEOUT 120)
endif ()

add_executable(test_uti_unique_fifo test_uti_unique_fifo.cc)
target_include_directories(test_uti_unique_fifo PRIVATE "./")
target_link_libraries(test_uti_unique_fifo PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_unique_fifo COMMAND test_uti_unique_fifo)

add_executable(test_uti_tokenizer test_uti_tokenizer.cc)
target_include_directories(test_uti_tokenizer PRIVATE "./")
target_link_libraries(test_uti_tokenizer PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_tokenizer COMMAND test_uti_tokenizer)

add_executable(test_uti_parse_number test_uti_parse_number.cc)
target_include_directories(test_uti_parse_number PRIVATE "./")
target_link_libraries(test_uti_parse_number PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_parse_number COMMAND test_uti_parse_number)

# CS-3787: hex conversion of uti/ocs_hex.h and parse_ulong_prefix(), moved out of the commlib
add_executable(test_uti_hex test_uti_hex.cc)
target_include_directories(test_uti_hex PRIVATE "./")
target_link_libraries(test_uti_hex PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_hex COMMAND test_uti_hex)

add_executable(test_uti_string_format test_uti_string_format.cc)
target_include_directories(test_uti_string_format PRIVATE "./")
target_link_libraries(test_uti_string_format PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_string_format COMMAND test_uti_string_format)

# a measurement, not a test: no add_test(), run by module_test_performance
add_executable(test_uti_string_format_perf test_uti_string_format_perf.cc)
target_include_directories(test_uti_string_format_perf PRIVATE "./")
target_link_libraries(test_uti_string_format_perf PRIVATE uti commlists ${SGE_LIBS})

# a measurement, not a test: no add_test(), run by module_test_performance
add_executable(test_uti_rmon_perf test_uti_rmon_perf.cc)
target_include_directories(test_uti_rmon_perf PRIVATE "./")
target_link_libraries(test_uti_rmon_perf PRIVATE uti commlists ${SGE_LIBS})

add_executable(test_uti_time test_uti_time.cc)
target_include_directories(test_uti_time PRIVATE "./")
target_link_libraries(test_uti_time PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_time COMMAND test_uti_time)

add_executable(test_uti_uidgid test_uti_uidgid.cc)
target_include_directories(test_uti_uidgid PRIVATE "./")
target_link_libraries(test_uti_uidgid PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_uidgid COMMAND test_uti_uidgid)

add_executable(test_uti_authinfo test_uti_authinfo.cc)
target_include_directories(test_uti_authinfo PRIVATE "./")
target_link_libraries(test_uti_authinfo PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_authinfo COMMAND test_uti_authinfo)

add_executable(test_uti_parse_num test_uti_parse_num.cc)
target_include_directories(test_uti_parse_num PRIVATE "./")
target_link_libraries(test_uti_parse_num PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_parse_num COMMAND test_uti_parse_num)

# CS-3202, CS-3203: ocs_rmdir() and ocs_mkdir_for_owner() never follow a symbolic link
add_executable(test_uti_dir_symlink test_uti_dir_symlink.cc)
target_include_directories(test_uti_dir_symlink PRIVATE "./")
target_link_libraries(test_uti_dir_symlink PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_dir_symlink COMMAND test_uti_dir_symlink)

add_executable(test_uti_thread_local test_uti_thread_local.cc)
target_include_directories(test_uti_thread_local PRIVATE "./")
target_link_libraries(test_uti_thread_local PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_thread_local COMMAND test_uti_thread_local)

add_executable(test_uti_threads test_uti_threads.cc)
target_include_directories(test_uti_threads PRIVATE "./")
target_link_libraries(test_uti_threads PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_threads COMMAND test_uti_threads)

add_executable(test_uti_Encoder test_uti_Encoder.cc)
target_include_directories(test_uti_Encoder PRIVATE "./")
target_link_libraries(test_uti_Encoder PRIVATE uti commlists ${SGE_LIBS})
add_test(NAME test_uti_Encoder COMMAND test_uti_Encoder)

# CS-3039: the C++ features of the typed element classes, and exceptions across a module
# loaded like a spooling plugin
add_library(test_uti_cpp_features_module MODULE test_uti_cpp_features_module.cc)
target_include_directories(test_uti_cpp_features_module PRIVATE "./")
target_link_libraries(test_uti_cpp_features_module PRIVATE ${SGE_LIBS_SHARED})
set_target_properties(test_uti_cpp_features_module PROPERTIES PREFIX "")

add_executable(test_uti_cpp_features test_uti_cpp_features.cc)
target_include_directories(test_uti_cpp_features PRIVATE "./")
target_compile_definitions(test_uti_cpp_features PRIVATE
   "TEST_UTI_CPP_FEATURES_MODULE=\"$<TARGET_FILE_NAME:test_uti_cpp_features_module>\"")
# uti for ocs_strerror() of the module test frame
target_link_libraries(test_uti_cpp_features PRIVATE uti ${SGE_LIBS})
# export the symbols of the executable like the daemons on Linux (-rdynamic), so the module
# binds to the type information of the executable; libc++ compares it by address
set_target_properties(test_uti_cpp_features PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(test_uti_cpp_features test_uti_cpp_features_module)
add_test(NAME test_uti_cpp_features COMMAND test_uti_cpp_features)

# These tests are correct but long-running, so they are kept out of the default
# ctest run. Opt in by reconfiguring with -DENABLE_LONG_TESTS=ON. (Defined here,
# after all listed tests are registered, so set_tests_properties can see them.)
set(LONG_TESTS
   test_uti_deadlock
   test_uti_lock_simple
   test_uti_lock_multiple
   test_uti_lock_fifo
   test_uti_lock_trylock
   test_uti_profiling
   test_uti_threads
)
if (NOT ENABLE_LONG_TESTS)
   set_tests_properties(${LONG_TESTS} PROPERTIES DISABLED TRUE)
endif ()

if (INSTALL_SGE_TEST)
   install(TARGETS test_uti_bits DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_bootstrap DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_bootstrap_entries DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_cpus DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_cpp_features test_uti_cpp_features_module DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_format_text DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_output_buffer DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_startup_progress DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_exception DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_deadlock DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_Encoder DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_lock_simple DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_lock_multiple DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_lock_fifo DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_lock_fifo_batch DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_lock_held DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_scoped_lock DESTINATION testbin/${SGE_ARCH})
   if (WITH_MUNGE)
      install(TARGETS test_uti_munge DESTINATION testbin/${SGE_ARCH})
   endif()
   install(TARGETS test_uti_os_fds DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_os_pids DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_io DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_language DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_peopen DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_profiling DESTINATION testbin/${SGE_ARCH})

   install(TARGETS test_uti_string DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_string_format DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_string_format_perf DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_rmon DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_rmon_perf DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_alloc DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_stdlib DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_strerror DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_config_file DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_unique_fifo DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_tokenizer DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_hex DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_parse_number DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_time DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_tq DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_uidgid DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_authinfo DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_parse_num DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_dir_symlink DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_thread_local DESTINATION testbin/${SGE_ARCH})
   install(TARGETS test_uti_threads DESTINATION testbin/${SGE_ARCH})
   if (WITH_OPENSSL)
      install(TARGETS test_uti_openssl_hostname test_uti_openssl_contexts DESTINATION testbin/${SGE_ARCH})
   endif ()
endif ()

