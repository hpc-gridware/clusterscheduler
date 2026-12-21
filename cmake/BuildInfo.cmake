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

# Build information (CS-3664)
#
# Writes a JSON document describing how the binaries of one architecture were built and installs
# it as $SGE_ROOT/util/build-info/<arch>.json, one file per architecture (<arch> as in bin/<arch>).
# Test reports and support use it to tell which build a cluster runs: build type, link time
# optimization, the WITH_* and ENABLE_* options, compiler, build host and time, and the commits of
# the source repositories.
#
# Format "gcs-build-info/1":
#   format, arch, product_variant ("GCS" with extensions, else "OCS"), build_type,
#   lto {option, effective}, options {<every WITH_* and ENABLE_* option of the top level
#   CMakeLists.txt>: true|false}, compiler {id, version}, build_host, build_time (ISO 8601, UTC),
#   sources [{repo, commit, dirty}] (absent when git is not available)
#
# Two parts: what the configuration decides is collected here, at configure time, and written
# into a small CMake script. The commits, the build host and the time are determined at build
# time by BuildInfoWrite.cmake, run by the target build_info, which is part of every build and
# always out of date - so a rebuild after a new commit refreshes the file without a new configure
# run. git is called locally only; when it is missing or a directory is not a git checkout the
# repository is left out, and the build does not fail.
#
# The JSON is written as plain text, like the SBOM (see Sbom.cmake): string(JSON) needs CMake
# 3.19, more than some of the older build hosts have.

# @brief collect the build configuration, add the target build_info and install its output
#
# Called from the top level CMakeLists.txt after architecture_specific_settings(), so that
# SGE_ARCH and the effective link time optimization (CMAKE_INTERPROCEDURAL_OPTIMIZATION) are
# known. The file is installed with the binaries of the architecture.
#
# @return nothing; defines the target build_info
function(build_info_generate)
   set(dir "${CMAKE_BINARY_DIR}/build-info")
   set(out "${dir}/${SGE_ARCH}.json")
   set(config "${dir}/build-info-config.cmake")
   file(MAKE_DIRECTORY "${dir}")

   # every WITH_* and ENABLE_* option of the top level CMakeLists.txt, with the value in effect
   # here; an architecture may have overridden the cached value (e.g. WITH_MTMALLOC off on Linux)
   file(STRINGS "${PROJECT_SOURCE_DIR}/CMakeLists.txt" option_lines
        REGEX "^[ \t]*option[ \t]*\\([ \t]*(WITH|ENABLE)_[A-Za-z0-9_]+")
   set(options "")
   foreach (line IN LISTS option_lines)
      string(REGEX MATCH "(WITH|ENABLE)_[A-Za-z0-9_]+" name "${line}")
      if (options)
         string(APPEND options ", ")
      endif ()
      if (${name})
         string(APPEND options "\"${name}\": true")
      else ()
         string(APPEND options "\"${name}\": false")
      endif ()
   endforeach ()

   # link time optimization is applied when ArchitectureSpecificSettings.cmake switched on CMake's
   # IPO support: ENABLE_LTO, not a Debug build, and a tool chain that supports it
   if (ENABLE_LTO)
      set(lto_option "true")
   else ()
      set(lto_option "false")
   endif ()
   if (CMAKE_INTERPROCEDURAL_OPTIMIZATION)
      set(lto_effective "true")
   else ()
      set(lto_effective "false")
   endif ()

   if (PROJECT_FEATURES MATCHES "gcs-extensions")
      set(variant "GCS")
   else ()
      set(variant "OCS")
   endif ()

   # the repositories whose commits describe the sources: name and directory
   set(repos "clusterscheduler" "${PROJECT_SOURCE_DIR}")
   if (PROJECT_EXTENSIONS AND NOT PROJECT_EXTENSIONS STREQUAL "None"
       AND NOT PROJECT_EXTENSIONS STREQUAL "none")
      get_filename_component(ext_dir "${PROJECT_EXTENSIONS}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
      list(APPEND repos "gcs-extensions" "${ext_dir}")
   endif ()

   find_package(Git QUIET)
   if (NOT GIT_FOUND)
      set(GIT_EXECUTABLE "")
   endif ()

   set(static "\"format\": \"gcs-build-info/1\",\n")
   string(APPEND static " \"arch\": \"${SGE_ARCH}\",\n")
   string(APPEND static " \"product_variant\": \"${variant}\",\n")
   string(APPEND static " \"build_type\": \"${CMAKE_BUILD_TYPE}\",\n")
   string(APPEND static " \"lto\": {\"option\": ${lto_option}, \"effective\": ${lto_effective}},\n")
   string(APPEND static " \"options\": {${options}},\n")
   string(APPEND static " \"compiler\": {\"id\": \"${CMAKE_CXX_COMPILER_ID}\",")
   string(APPEND static " \"version\": \"${CMAKE_CXX_COMPILER_VERSION}\"}")

   # bracket arguments keep the quotes of the JSON fragment as they are
   file(WRITE "${config}"
        "# generated by BuildInfo.cmake, read by BuildInfoWrite.cmake\n"
        "set(BI_OUT [==[${out}]==])\n"
        "set(BI_STATIC [==[${static}]==])\n"
        "set(BI_REPOS [==[${repos}]==])\n"
        "set(BI_GIT [==[${GIT_EXECUTABLE}]==])\n")

   add_custom_target(build_info ALL
                     COMMAND ${CMAKE_COMMAND} -DBI_CONFIG=${config}
                             -P ${PROJECT_SOURCE_DIR}/cmake/BuildInfoWrite.cmake
                     BYPRODUCTS "${out}"
                     COMMENT "Writing build information ${out}"
                     VERBATIM)

   if (INSTALL_SGE_BIN_CLIENT OR INSTALL_SGE_BIN_EXEC OR INSTALL_SGE_BIN_MASTER)
      # OPTIONAL: an install without a preceding build (only the install target) must not fail
      install(FILES "${out}" DESTINATION util/build-info OPTIONAL)
   endif ()
endfunction()
