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

# Build time part of the build information (CS-3664), see BuildInfo.cmake.
#
# Run as script by the target build_info:
#   cmake -DBI_CONFIG=<build dir>/build-info/build-info-config.cmake -P BuildInfoWrite.cmake
#
# Reads the configuration collected at configure time, adds the build host, the build time and
# per source repository its commit and whether its tracked files have local changes, and writes
# the JSON document. A repository whose commit cannot be determined (no git, not a checkout) is
# left out; without any, the document has no "sources". Nothing here may fail the build.

cmake_minimum_required(VERSION 3.0...3.27.0)

include("${BI_CONFIG}")

# @brief determine commit and local changes of a repository and append its JSON entry
#
# @param out_var name of the variable holding the list of JSON entries; extended in the caller
# @param repo    name of the repository as written into the document
# @param dir     directory of the checkout
# @return nothing; appends to out_var when the commit could be determined
function(bi_add_source out_var repo dir)
   if (NOT BI_GIT OR NOT IS_DIRECTORY "${dir}")
      return()
   endif ()
   execute_process(COMMAND "${BI_GIT}" rev-parse HEAD
                   WORKING_DIRECTORY "${dir}"
                   RESULT_VARIABLE rc OUTPUT_VARIABLE commit ERROR_QUIET
                   OUTPUT_STRIP_TRAILING_WHITESPACE)
   if (NOT rc EQUAL 0 OR NOT commit MATCHES "^[0-9a-f]+$")
      return()
   endif ()
   set(entry "{\"repo\": \"${repo}\", \"commit\": \"${commit}\"")
   # tracked files only: untracked files (editor backups, build logs) do not change the build;
   # --no-optional-locks keeps a concurrent git command in the checkout from failing
   execute_process(COMMAND "${BI_GIT}" --no-optional-locks status --porcelain --untracked-files=no
                   WORKING_DIRECTORY "${dir}"
                   RESULT_VARIABLE rc OUTPUT_VARIABLE changes ERROR_QUIET
                   OUTPUT_STRIP_TRAILING_WHITESPACE)
   if (rc EQUAL 0)
      if (changes STREQUAL "")
         string(APPEND entry ", \"dirty\": false")
      else ()
         string(APPEND entry ", \"dirty\": true")
      endif ()
   endif ()
   string(APPEND entry "}")
   set(list "${${out_var}}")
   list(APPEND list "${entry}")
   set(${out_var} "${list}" PARENT_SCOPE)
endfunction()

set(sources "")
set(repos ${BI_REPOS})
list(LENGTH repos n)
set(i 0)
while (i LESS n)
   list(GET repos ${i} repo)
   math(EXPR j "${i} + 1")
   list(GET repos ${j} dir)
   bi_add_source(sources "${repo}" "${dir}")
   math(EXPR i "${i} + 2")
endwhile ()

cmake_host_system_information(RESULT host QUERY HOSTNAME)
# the short name, as the testsuite and the cluster configuration name the hosts
string(REGEX REPLACE "\\..*$" "" host "${host}")
string(REGEX REPLACE "[\\\\\"]" "" host "${host}")
# honours SOURCE_DATE_EPOCH, like the SBOM
string(TIMESTAMP time "%Y-%m-%dT%H:%M:%SZ" UTC)

set(json "{${BI_STATIC},\n")
string(APPEND json " \"build_host\": \"${host}\",\n")
string(APPEND json " \"build_time\": \"${time}\"")
if (sources)
   string(REPLACE ";" ",\n             " sources_text "${sources}")
   string(APPEND json ",\n \"sources\": [${sources_text}]")
endif ()
string(APPEND json "}\n")

file(WRITE "${BI_OUT}" "${json}")
