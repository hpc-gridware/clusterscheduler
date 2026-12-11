#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2023-2026 HPC-Gridware GmbH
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

# source/libs/uti
set(LIBRARY_NAME uti)
set(LIBRARY_SOURCES
        config_file.cc
        ocs_Bootstrap.cc
        ocs_ByteBuffer.cc
        ocs_DebugParam.cc
        ocs_Encoder.cc
        ocs_Exception.cc
        ocs_FaultPoint.cc
        ocs_Munge.cc
        ocs_OpenSSL.cc
        ocs_OutputBuffer.cc
        ocs_parse_number.cc
        ocs_ScopedLock.cc
        ocs_strerror.cc
        ocs_string_format.cc
        ocs_Systemd.cc
        ocs_TerminationManager.cc
        ocs_Ternary.cc
        ocs_Topo.cc
        ocs_cond.cc
        sge_arch.cc
        sge_bitfield.cc
        sge_bootstrap_env.cc
        sge_bootstrap_files.cc
        sge_component.cc
        sge_dstring.cc
        sge_edit.cc
        sge_getloadavg.cc
        ocs_gperf.cc
        sge_hostname.cc
        sge_htable.cc
        sge_io.cc
        sge_language.cc
        sge_loadmem.cc
        sge_lock.cc
        sge_lock_fifo.cc
        sge_log.cc
        sge_monitor.cc
        sge_mtutil.cc
        sge_nprocs.cc
        sge_os.cc
        sge_parse_args.cc
        sge_parse_num_par.cc
        sge_profiling.cc
        sge_pty.cc
        sge_rmon_macros.cc
        sge_rmon_monitoring_level.cc
        sge_security.cc
        sge_signal.cc
        sge_sl.cc
        sge_smf.cc
        sge_spool.cc
        sge_stdio.cc
        sge_stdlib.cc
        sge_string.cc
        sge_thread_ctrl.cc
        sge_time.cc
        sge_tmpnam.cc
        sge_tq.cc
        sge_uidgid.cc
        sge_unistd.cc)

set(LIBRARY_INCLUDES "./" ${SGE_INCLUDES})

#set_source_files_properties(ocs_TerminationManager.cc PROPERTIES COMPILE_FLAGS -Wno-infinite-recursion)

add_library(${LIBRARY_NAME} STATIC ${LIBRARY_SOURCES})
target_include_directories(${LIBRARY_NAME} PUBLIC ${LIBRARY_INCLUDES})

# ankerl::unordered_dense, used inside sge_language.cc only (CS-3491); as system headers, so that warnings in them
# do not fail the build
target_include_directories(${LIBRARY_NAME} SYSTEM PRIVATE ${PROJECT_3RDPARTY_UNORDERED_DENSE_INCLUDE_DIR})
